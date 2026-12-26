/* core/session.c - see core/session.h.
 *
 * Moved out of the app layer by ADR-0098 Phase 1: it used to take the whole
 * `PlayerUI` so it could call ui_select_index()/playlist_view_refresh(); it now
 * takes the headless `PlayerCore` and reports the result through the same
 * dirty-bitmask notification the rest of core/ uses.
 *
 * Two files:
 *   session.conf   - the persist_playback switch (small, user setting)
 *   session.state  - track path, elapsed, mode, order position and the
 *                    generation of the queue snapshot (small, written on every
 *                    event and at most every 5 s while playing)
 *   session.queue  - queue source (origin/label), base order for a temporary
 *                    playlist, and the shuffle pass (seed/swap/anchor) needed to
 *                    replay order[] exactly (ADR-0081).  Written only when the
 *                    queue really moved, so a 900-row playlist never lands on
 *                    the 5 s tick.
 */
#define _GNU_SOURCE
#include "daemon/core/session.h"
#include "shared/fsutil.h"
#include "shared/log.h"

#include "daemon/core/playback.h"
#include "daemon/core/queue.h"
#include "daemon/audio/audio.h"
#include "daemon/library/library.h"
#include "shared/pathcfg.h"
#include "daemon/storage/storage.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define SESSION_VERSION 2
#define SESSION_QUEUE_VERSION 1

static void notify(PlayerCore *core, unsigned dirty) {
    if (core && core->hooks.changed) core->hooks.changed(core->hooks.ctx, dirty);
}

static int g_restoring;

/* A saved session whose track is not in the snapshot yet (SD mount or the
 * first scan still running) stays pending instead of being thrown away.  While
 * pending, the state file is left untouched so the fallback first track cannot
 * overwrite it; the 1 s poll applies it as soon as the track is usable. */
static int g_pending;
/* 0: waiting for the saved track (state + queue applied together).
 * 1: the track is already on screen; only the queue snapshot waits for the
 *    first scan to settle (library indices are not stable before that). */
static int g_pending_phase;
static char g_pending_path[512];
static int g_pending_elapsed;
static int g_pending_mode;
static unsigned g_pending_gen;   /* 0: no queue snapshot to replay */

/* Queue snapshot bookkeeping.  g_saved_epoch mirrors PlayQueue.queue_epoch at
 * the last successful write; g_queue_written distinguishes "never written in
 * this process" from "written and unchanged". */
static unsigned g_queue_gen;
static unsigned g_saved_epoch;
static int g_queue_written;

static void session_conf_path(char *out, size_t cap) {
    snprintf(out, cap, "%s/session.conf", music_config_dir());
}

static void session_state_path(char *out, size_t cap) {
    snprintf(out, cap, "%s/session.state", music_config_dir());
}

static void session_queue_path(char *out, size_t cap) {
    snprintf(out, cap, "%s/session.queue", music_config_dir());
}

static void trim_nl(char *s) {
    size_t n = strlen(s);
    while (n && (s[n - 1] == '\n' || s[n - 1] == '\r')) s[--n] = 0;
}

/* Paths in session.queue may start or end with a space (album/track names do
 * on real libraries).  fsutil_split_kv() trims whitespace around the value, so
 * a raw path lost its trailing spaces on reload and the row no longer matched
 * the library (2026-11-24 review MNT-03).  Values that need it are written
 * quoted with backslash escapes; unquoted values keep parsing as before, so an
 * existing snapshot still loads. */
static int path_needs_quotes(const char *p) {
    if (!p || !p[0]) return 0;
    if (p[0] == ' ' || p[0] == '\t') return 1;
    size_t n = strlen(p);
    if (n && (p[n - 1] == ' ' || p[n - 1] == '\t')) return 1;
    return strpbrk(p, "\"\\") != NULL;
}

static void queue_path_write(char *out, size_t cap, const char *path) {
    if (!out || cap == 0) return;
    if (!path_needs_quotes(path)) {
        snprintf(out, cap, "%s", path ? path : "");
        return;
    }
    size_t k = 0;
    if (k + 1 < cap) out[k++] = '"';
    for (const char *q = path; q && *q && k + 2 < cap; q++) {
        if (*q == '"' || *q == '\\') out[k++] = '\\';
        out[k++] = *q;
    }
    if (k + 1 < cap) out[k++] = '"';
    out[k] = 0;
}

static void queue_path_read(char *out, size_t cap, const char *value) {
    if (!out || cap == 0) return;
    size_t n = value ? strlen(value) : 0;
    if (n >= 2 && value[0] == '"' && value[n - 1] == '"') {
        size_t k = 0;
        for (size_t i = 1; i + 1 < n && k + 1 < cap; i++) {
            if (value[i] == '\\' && i + 2 < n) i++;
            out[k++] = value[i];
        }
        out[k] = 0;
        return;
    }
    snprintf(out, cap, "%s", value ? value : "");
}

static void pending_clear(void) {
    g_pending = 0;
    g_pending_phase = 0;
    g_pending_path[0] = 0;
    g_pending_elapsed = 0;
    g_pending_mode = 1;
    g_pending_gen = 0;
}

/* On the device an SD track is "not ready" while /contents_ext is unmounted;
 * the host has no mount layer, so a plain directory is always readable. */
static int session_storage_waiting(const char *path) {
#ifdef MUSICOS_HOST
    (void)path;
    return 0;
#else
    return music_path_is_sd(path) && !storage_sd_mounted();
#endif
}

/* session_tick() asks this once per second, but the file only changes from the
 * settings page.  Read it once and keep it; the writer updates the cache.
 * Reopening the file on every tick was pure /data churn (2026-11-24 review
 * MNT-03). */
static int g_enabled_cached = -1;   /* -1 = not loaded yet */

int session_enabled_get(void) {
    if (g_enabled_cached >= 0) return g_enabled_cached;
    char path[320];
    session_conf_path(path, sizeof(path));
    FILE *f = fopen(path, "re");
    if (!f) {
        g_enabled_cached = 0;
        return 0;
    }
    char line[128];
    int enabled = 0;
    while (fgets(line, sizeof(line), f)) {
        char *key = NULL, *value = NULL;
        if (fsutil_split_kv(line, &key, &value) != 0) continue;
        if (!strcmp(key, "persist_playback")) {
            enabled = atoi(value) != 0;
            break;
        }
    }
    fclose(f);
    g_enabled_cached = enabled;
    return enabled;
}

int session_enabled_set(int enabled) {
    char path[320];
    session_conf_path(path, sizeof(path));
    (void)mkdir(music_config_dir(), 0755);
    if (fsutil_write_atomic_fmt(path, "persist_playback=%d\n", enabled ? 1 : 0) != 0)
        return -1;
    g_enabled_cached = enabled ? 1 : 0;
    if (!enabled) {
        char state[320];
        session_state_path(state, sizeof(state));
        unlink(state);
        session_queue_path(state, sizeof(state));
        unlink(state);
        pending_clear();
        g_queue_written = 0;
        g_saved_epoch = 0;
        g_queue_gen = 0;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* queue snapshot                                                      */
/* ------------------------------------------------------------------ */

typedef struct {
    unsigned gen;
    int custom;
    int shuffled;
    int count;
    int total;
    unsigned seed;      /* 0 = not shuffled */
    int swap;
    char anchor[512];
    char label[128];
    QueueOrigin origin;
    char (*base)[512];  /* count entries, malloc'd; NULL when count == 0 */
} SessionQueue;

/* A newline in a path would break the line-based format (the state file has
 * the same limitation for `current=`).  Refuse the snapshot instead of writing
 * a file that silently restores a different queue. */
static int path_ok(const char *p) {
    if (!p || !p[0]) return 0;
    return !strchr(p, '\n') && !strchr(p, '\r');
}

static void buf_add(char **p, size_t *left, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));

/* Append to the growable snapshot buffer.  Truncation only happens if the
 * allocation was too small (it is sized from the row count), and then the file
 * simply stops early - the loader keeps the rows that made it. */
static void buf_add(char **p, size_t *left, const char *fmt, ...) {
    if (!*left) return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(*p, *left, fmt, ap);
    va_end(ap);
    if (n < 0) { **p = 0; return; }
    size_t used = (size_t)n < *left ? (size_t)n : *left - 1;
    *p += used;
    *left -= used;
}

/* Return codes: 0 written, 1 nothing worth saving (the whole library in
 * library order is rebuilt from scratch at boot), -1 failed. */
#define QUEUE_WRITE_OK     0
#define QUEUE_WRITE_NONE   1
#define QUEUE_WRITE_FAIL  (-1)

static int session_queue_write(PlayerCore *core) {
    int n = core->queue.order_count;
    int custom = core->queue.order_custom ? 1 : 0;
    int count = 0;
    int base_n = 0;
    const int *base = NULL;

    /* A plain whole-library sequential queue needs no snapshot: the restore
     * rebuilds it from the library and the track/position come from the state
     * file.  Keeping qgen=0 also lets that (common) session restore before the
     * first scan settles (ADR-0081). */
    if (!custom && !core->queue.shuffled)
        return QUEUE_WRITE_NONE;

    if (custom) {
        base_n = core->queue.shuffled ? core->queue.saved_count : n;
        base = core->queue.shuffled ? core->queue.saved_order : core->queue.order;
        if (base_n <= 0 || !base) return QUEUE_WRITE_FAIL;
        /* Rows whose library entry vanished (a rescan shrank the snapshot) or
         * whose path cannot be a line are dropped: the base order is a path
         * list, so a gap is the same as a deleted track at restore time. */
        int kept = 0;
        for (int i = 0; i < base_n; i++) {
            const LibraryTrack *t = library_get(base[i]);
            if (t && path_ok(t->path)) kept++;
        }
        if (kept <= 0) return QUEUE_WRITE_FAIL;
        count = kept;
    }
    char anchor[512] = "";
    if (core->queue.shuffled && core->queue.shuffle_swap) {
        const LibraryTrack *t = library_get(core->queue.shuffle_anchor);
        if (t && path_ok(t->path)) snprintf(anchor, sizeof(anchor), "%s", t->path);
    }

    size_t cap = 1024 + (size_t)count * 600;
    char *buf = malloc(cap);
    if (!buf) return QUEUE_WRITE_FAIL;
    char *p = buf;
    size_t left = cap;
    buf[0] = 0;

    unsigned gen = g_queue_gen;
    if (!gen) gen = (unsigned)time(NULL);
    gen++;
    if (!gen) gen = 1;

    buf_add(&p, &left, "version=%d\n", SESSION_QUEUE_VERSION);
    buf_add(&p, &left, "gen=%u\n", gen);
    buf_add(&p, &left, "custom=%d\n", custom);
    buf_add(&p, &left, "shuffled=%d\n", core->queue.shuffled ? 1 : 0);
    buf_add(&p, &left, "count=%d\n", count);
    buf_add(&p, &left, "total=%d\n", n);
    buf_add(&p, &left, "seed=%u\n", (unsigned)core->queue.shuffle_seed);
    buf_add(&p, &left, "swap=%d\n", core->queue.shuffle_swap);
    char qanchor[1100];
    queue_path_write(qanchor, sizeof(qanchor), anchor);
    buf_add(&p, &left, "anchor=%s\n", qanchor);
    char qlabel[640], qarg[640], qarg2[640];
    queue_path_write(qlabel, sizeof(qlabel), core->queue.order_label);
    queue_path_write(qarg, sizeof(qarg), core->queue.origin.arg);
    queue_path_write(qarg2, sizeof(qarg2), core->queue.origin.arg2);
    buf_add(&p, &left, "label=%s\n", qlabel);
    buf_add(&p, &left, "okind=%d\n", core->queue.origin.kind);
    buf_add(&p, &left, "oarg=%s\n", qarg);
    buf_add(&p, &left, "oarg2=%s\n", qarg2);
    for (int i = 0, written = 0; i < base_n && written < count; i++) {
        const LibraryTrack *t = library_get(base[i]);
        if (!t || !path_ok(t->path)) continue;
        char qpath[1100];
        queue_path_write(qpath, sizeof(qpath), t->path);
        buf_add(&p, &left, "base=%s\n", qpath);
        written++;
    }

    char path[320];
    session_queue_path(path, sizeof(path));
    (void)mkdir(music_config_dir(), 0755);
    int rc = fsutil_write_atomic(path, buf, (size_t)(p - buf));
    free(buf);
    if (rc != 0) {
        LOG_I("session", "cannot write queue snapshot (%d)\n", errno);
        return QUEUE_WRITE_FAIL;
    }
    g_queue_gen = gen;
    LOG_I("session", "queue snapshot gen=%u custom=%d rows=%d shuffled=%d\n",
            gen, custom, count, core->queue.shuffled ? 1 : 0);
    return QUEUE_WRITE_OK;
}

static int session_queue_load(SessionQueue *q) {
    memset(q, 0, sizeof(*q));
    char path[320];
    session_queue_path(path, sizeof(path));
    FILE *f = fopen(path, "re");
    if (!f) return -1;

    char line[2048];
    int rows = 0;
    while (fgets(line, sizeof(line), f)) {
        trim_nl(line);
        char *key = NULL, *value = NULL;
        if (fsutil_split_kv(line, &key, &value) != 0) continue;
        if (!strcmp(key, "version")) {
            if (atoi(value) != SESSION_QUEUE_VERSION) goto bad;
        } else if (!strcmp(key, "gen")) {
            q->gen = (unsigned)strtoul(value, NULL, 10);
        } else if (!strcmp(key, "custom")) {
            q->custom = atoi(value) != 0;
        } else if (!strcmp(key, "shuffled")) {
            q->shuffled = atoi(value) != 0;
        } else if (!strcmp(key, "count")) {
            int n = atoi(value);
            if (n < 0) n = 0;
            if (n > LIBRARY_MAX_TRACKS) n = LIBRARY_MAX_TRACKS;
            free(q->base);
            q->base = n ? calloc((size_t)n, sizeof(*q->base)) : NULL;
            if (n && !q->base) goto bad;
            q->count = n;
            rows = 0;
        } else if (!strcmp(key, "total")) {
            q->total = atoi(value);
        } else if (!strcmp(key, "seed")) {
            q->seed = (unsigned)strtoul(value, NULL, 10);
        } else if (!strcmp(key, "swap")) {
            q->swap = atoi(value);
        } else if (!strcmp(key, "anchor")) {
            queue_path_read(q->anchor, sizeof(q->anchor), value);
        } else if (!strcmp(key, "label")) {
            queue_path_read(q->label, sizeof(q->label), value);
        } else if (!strcmp(key, "okind")) {
            q->origin.kind = atoi(value);
        } else if (!strcmp(key, "oarg")) {
            queue_path_read(q->origin.arg, sizeof(q->origin.arg), value);
        } else if (!strcmp(key, "oarg2")) {
            queue_path_read(q->origin.arg2, sizeof(q->origin.arg2), value);
        } else if (!strcmp(key, "base")) {
            if (!q->base || rows >= q->count) continue;
            queue_path_read(q->base[rows], sizeof(q->base[rows]), value);
            rows++;
        }
    }
    fclose(f);
    /* A truncated snapshot restores only the rows that made it to disk. */
    q->count = rows;
    if (q->swap < 0 || q->swap > 2) q->swap = 0;
    return 0;
bad:
    fclose(f);
    free(q->base);
    q->base = NULL;
    q->count = 0;
    return -1;
}

/* Map a snapshot back onto the current library: temporary playlists resolve
 * their saved base order by path (indices are not stable across a rescan), the
 * whole-library queue uses the library index order it was shuffled from. */
static int session_queue_apply(PlayerCore *core, const SessionQueue *q) {
    int *base = NULL;
    int n = 0;

    if (q->custom) {
        if (q->count <= 0) return 0;
        base = malloc((size_t)q->count * sizeof(*base));
        if (!base) return 0;
        for (int i = 0; i < q->count; i++) {
            int idx = library_find_path(q->base[i]);
            if (idx >= 0) base[n++] = idx;
        }
        if (n <= 0) {
            LOG_I("session", "queue snapshot: none of the %d rows are in the library\n",
                    q->count);
            free(base);
            return 0;
        }
        if (n != q->count)
            LOG_I("session", "queue snapshot: %d/%d rows resolved\n", n, q->count);
    } else {
        n = library_count();
        if (n <= 0) return 0;
    }

    /* A snapshot that says "not shuffled" must ignore leftover seed/swap. */
    unsigned seed = q->shuffled ? q->seed : 0;
    int swap = seed ? q->swap : 0;
    int anchor = seed && q->anchor[0] ? library_find_path(q->anchor) : -1;
    int restored = core_queue_restore(core, base, n, q->custom, q->label, &q->origin,
                                    seed, swap, anchor, core->playback.song);
    free(base);
    if (restored)
        LOG_I("session", "queue restored custom=%d rows=%d shuffled=%d seed=%u swap=%d\n",
                q->custom, n, seed ? 1 : 0, seed, swap);
    return restored;
}

/* ------------------------------------------------------------------ */
/* save                                                                */
/* ------------------------------------------------------------------ */

void session_save(PlayerCore *core) {
    if (!core || g_restoring || !session_enabled_get()) return;
    if (core->playback.song < 0) return;
    const LibraryTrack *t = library_get(core->playback.song);
    if (!t) return;

    /* Keep the deferred state intact until it is applied.  If the user moves
     * to another track first, that explicit choice wins and the old state is
     * dropped. */
    if (g_pending) {
        if (!strcmp(t->path, g_pending_path)) return;
        LOG_I("session", "deferred state dropped: now %s\n", t->path);
        pending_clear();
    }

    if (!g_queue_written || core->queue.queue_epoch != g_saved_epoch) {
        int rc = session_queue_write(core);
        if (rc == QUEUE_WRITE_OK) {
            g_queue_written = 1;
            g_saved_epoch = core->queue.queue_epoch;
        } else if (rc == QUEUE_WRITE_NONE) {
            /* Nothing to replay: the state says qgen=0, so an old file is
             * ignored.  Drop it so it cannot be mistaken for a fresh one. */
            char qpath[320];
            session_queue_path(qpath, sizeof(qpath));
            unlink(qpath);
            g_queue_written = 1;
            g_saved_epoch = core->queue.queue_epoch;
            g_queue_gen = 0;
        } else {
            g_queue_written = 0;
        }
    }

    char path[320];
    session_state_path(path, sizeof(path));
    (void)mkdir(music_config_dir(), 0755);
    (void)fsutil_write_atomic_fmt(path,
                                  "version=%d\n"
                                  "current=%s\n"
                                  "elapsed=%d\n"
                                  "mode=%d\n"
                                  "pos=%d\n"
                                  "qgen=%u\n",
                                  SESSION_VERSION, t->path,
                                  core->playback.elapsed,
                                  core->playback.play_mode,
                                  core->queue.order_pos,
                                  g_queue_written ? g_queue_gen : 0u);
}

void session_tick(PlayerCore *core) {
    if (!core || g_pending || !session_enabled_get()) return;
    static uint32_t last_ms;
    static int last_song = -1, last_elapsed = -1, last_mode = -1;
    /* A paused, unchanged player does not need a write every 5 s; pause/seek
     * already save immediately through their own hooks. */
    if (!core->playback.playing &&
        core->playback.song == last_song &&
        core->playback.elapsed == last_elapsed &&
        core->playback.play_mode == last_mode)
        return;
    uint32_t now = core_now_ms();
    if (last_ms && now - last_ms < 5000) return;
    last_ms = now;
    last_song = core->playback.song;
    last_elapsed = core->playback.elapsed;
    last_mode = core->playback.play_mode;
    session_save(core);
}

/* ------------------------------------------------------------------ */
/* restore                                                             */
/* ------------------------------------------------------------------ */

/* A saved track that no longer exists must not leave the UI with no track at
 * all: keep the saved queue (same album/folder/mix, first row) and the mode,
 * then persist that choice. */
static void session_fallback(PlayerCore *core, int mode, unsigned gen) {
    if (!core || library_count() <= 0) return;

    SessionQueue q;
    memset(&q, 0, sizeof(q));
    int applied = 0;
    if (gen && session_queue_load(&q) == 0 && q.gen == gen) {
        core->playback.song = -1;   /* no current row: order_pos stays 0 */
        applied = session_queue_apply(core, &q);
    }
    free(q.base);

    int idx = core->playback.song;
    if (applied && core->queue.order_count > 0) idx = core->queue.order[0];
    if (idx < 0 || idx >= library_count()) idx = 0;
    if (mode >= 0 && mode <= 3)
        core->playback.play_mode = mode;
    LOG_I("session", "fallback to idx=%d queue=%d\n", idx, applied);
    core_select_index(core, idx, 0);
}

/* Apply the pending state once its track is present and readable.  Returns 1
 * when applied, 0 while still waiting or when the saved track is gone. */
static int session_try_apply(PlayerCore *core) {
    if (!core || !g_pending || g_pending_phase != 0) return 0;

    int idx = library_find_path(g_pending_path);
    const LibraryTrack *t = idx >= 0 ? library_get(idx) : NULL;

    if (!t) {
        if (library_scanning()) return 0;
        if (session_storage_waiting(g_pending_path)) return 0;
        LOG_I("session", "saved track is gone: %s\n", g_pending_path);
        int mode = g_pending_mode;
        unsigned gen = g_pending_gen;
        pending_clear();
        session_fallback(core, mode, gen);
        return 0;
    }
    if (access(t->path, R_OK) != 0) {
        if (session_storage_waiting(t->path)) return 0;
        if (library_scanning()) return 0;
        LOG_I("session", "saved track is unreadable: %s\n", t->path);
        int mode = g_pending_mode;
        unsigned gen = g_pending_gen;
        pending_clear();
        session_fallback(core, mode, gen);
        return 0;
    }

    int elapsed = g_pending_elapsed;
    int mode = g_pending_mode;
    char path[512];
    snprintf(path, sizeof(path), "%s", t->path);
    if (mode < 0 || mode > 3) mode = 1;

    /* Track first: the path resolves against any snapshot, so the player can
     * show the saved track immediately instead of waiting out the boot scan.
     * Only the queue snapshot needs the settled library indices. */
    int queue_wait = g_pending_gen != 0 &&
                     (core_scanning_since_boot(core) || library_scanning());

    g_restoring = 1;
    /* Set the mode and the track before rebuilding the queue: the reset
     * re-shuffles when the mode is random, and seeding it with the saved
     * index makes that track the first row of the fresh order (ADR-0042). */
    core->playback.song = idx;
    core->playback.play_mode = mode;

    /* Prefer the saved queue (source, base order, shuffle seed) over the
     * whole-library rebuild; a missing/stale snapshot falls back to it.  When
     * the queue still has to wait, keep the whole-library order (same as
     * before ADR-0081) so next/prev stay sane during the window. */
    SessionQueue q;
    memset(&q, 0, sizeof(q));
    int applied = 0;
    if (!queue_wait && g_pending_gen != 0 &&
        session_queue_load(&q) == 0 && q.gen == g_pending_gen)
        applied = session_queue_apply(core, &q);
    free(q.base);
    if (!applied) core_queue_reset(core);

    core_select_index(core, idx, 0);
    t = library_get(idx);
    int duration = t ? t->duration : 0;
    if (duration > 0 && elapsed > duration) elapsed = duration;
    if (elapsed < 0) elapsed = 0;
    core->playback.elapsed = elapsed;
    notify(core, CORE_DIRTY_PROGRESS);
    notify(core, CORE_DIRTY_MODE);
    g_restoring = 0;

    if (queue_wait) {
        /* Keep g_pending so session_save does not persist the provisional
         * whole-library queue while the real one is still on its way. */
        g_pending_phase = 1;
        LOG_I("session", "restored idx=%d elapsed=%d mode=%d track only; "
                "queue waits for the scan to settle\n", idx, elapsed, mode);
        return 1;
    }
    pending_clear();
    LOG_I("session", "restored idx=%d elapsed=%d mode=%d queue=%d path=%s\n",
            idx, elapsed, mode, applied, path);
    return 1;
}

/* Second restore phase: the library has settled (reload + finalize + the
 * whole-library queue rebuild), so the saved queue can be replayed by path.
 * The track is already selected and playing/paused as the user left it; this
 * only swaps the queue and moves order_pos. */
static int session_apply_queue(PlayerCore *core) {
    if (!core || !g_pending || g_pending_phase != 1) return 0;
    if (core_scanning_since_boot(core) || library_scanning()) return 0;

    int idx = library_find_path(g_pending_path);
    if (idx < 0 || idx != core->playback.song) {
        /* The track disappeared or the user moved on during the wait. */
        LOG_I("session", "pending queue dropped (track changed or gone)\n");
        pending_clear();
        return 0;
    }

    SessionQueue q;
    memset(&q, 0, sizeof(q));
    int applied = 0;
    if (g_pending_gen != 0 &&
        session_queue_load(&q) == 0 && q.gen == g_pending_gen)
        applied = session_queue_apply(core, &q);
    free(q.base);

    pending_clear();
    if (applied) {
        notify(core, CORE_DIRTY_QUEUE);
        LOG_I("session", "queue restored after scan settle\n");
    }
    return applied;
}

int session_restore(PlayerCore *core) {
    pending_clear();
    if (!core || !session_enabled_get()) return 0;
    char path[320];
    session_state_path(path, sizeof(path));
    FILE *f = fopen(path, "re");
    if (!f) return 0;

    char current[512] = "";
    int elapsed = 0;
    int mode = 1;
    int version = 1;
    unsigned qgen = 0;
    char line[2048];
    while (fgets(line, sizeof(line), f)) {
        trim_nl(line);
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        char *v = eq + 1;
        if (!strcmp(line, "version")) {
            version = atoi(v);
        } else if (!strcmp(line, "current")) {
            snprintf(current, sizeof(current), "%s", v);
        } else if (!strcmp(line, "elapsed")) {
            elapsed = atoi(v);
        } else if (!strcmp(line, "mode")) {
            mode = atoi(v);
        } else if (!strcmp(line, "qgen")) {
            qgen = (unsigned)strtoul(v, NULL, 10);
        }
    }
    fclose(f);
    if (version != 1 && version != SESSION_VERSION) return 0;
    if (!current[0]) return 0;

    snprintf(g_pending_path, sizeof(g_pending_path), "%s", current);
    g_pending_elapsed = elapsed < 0 ? 0 : elapsed;
    g_pending_mode = mode;
    g_pending_gen = qgen;
    g_pending = 1;

    if (session_try_apply(core)) return 1;
    if (g_pending) {
        LOG_I("session", "deferred: %s not usable yet (library=%d scanning=%d)\n",
                g_pending_path, library_count(), library_scanning());
        return 2;
    }
    return 0;
}

int session_restore_pending(void) {
    return g_pending;
}

int session_restore_poll(PlayerCore *core) {
    if (!g_pending || !core) return 0;
    if (!session_enabled_get()) {
        pending_clear();
        return 0;
    }
    /* The user beat the deferred track restore to playback; keep their
     * choice.  Once the track is on screen (phase 1) playing does not cancel
     * the queue restore: the queue still decides what plays next. */
    if (g_pending_phase == 0) {
        if (core->playback.playing || audio_active()) {
            LOG_I("session", "deferred state dropped: playback started\n");
            pending_clear();
            return 0;
        }
        return session_try_apply(core);
    }
    return session_apply_queue(core);
}
