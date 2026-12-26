/* loudness.c - see loudness.h. */
#define _GNU_SOURCE
#include "daemon/audio/loudness.h"
#include "daemon/audio/loudness_calc.h"
#include "daemon/media/media.h"
#include "shared/fsutil.h"
#include "shared/log.h"
#include "shared/pathcfg.h"

#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <pthread.h>
#include <sqlite3.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#define LOUDNESS_QUEUE 32
#define LOUDNESS_PATH  512

/* AUD-04: cache identity is the file *version* (mtime sec+nsec + size), not
 * the second-granularity mtime alone, so same-second replacements cannot hit
 * a stale LUFS entry.  A path being measured right now lives in the in-flight
 * set, so prefetch ticks cannot enqueue a duplicate while the worker is busy
 * with it. */
typedef struct {
    long long sec, nsec, size;
} FileVersion;

static int version_eq_impl(const FileVersion *a, const FileVersion *b);

static pthread_t g_thread;
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;
static int g_started, g_stop;
static char g_queue[LOUDNESS_QUEUE][LOUDNESS_PATH];
static int g_head, g_tail, g_count;
static char g_inflight[LOUDNESS_QUEUE][LOUDNESS_PATH];
static int g_inflight_n;
static LoudnessReadyCb g_ready;
static atomic_long g_measures;

static void db_path(char *out, size_t cap) {
    snprintf(out, cap, "%s/loudness.db", music_config_dir());
}

/* One connection per thread, opened once.  Before this, every lookup opened
 * and closed SQLite and re-ran two ALTER TABLE statements that always fail
 * (the columns exist), from the UI thread, once per second (2026-11-24 review
 * AUD-06).  WAL lets the worker insert while the UI thread reads, so the two
 * need separate connections rather than a shared one. */
static sqlite3 *g_rdb;                  /* UI thread reads */
/* The write connection is owned by the worker thread; it is deliberately not
 * a global, so no other thread can close it (P0-03). */
static pthread_mutex_t g_rmu = PTHREAD_MUTEX_INITIALIZER;
static int g_rdb_failed;
static atomic_int g_schema_ready;

static int db_open(sqlite3 **out) {
    if (out) *out = NULL;    /* never leave a freed handle with the caller */
    char path[LOUDNESS_PATH + 32];
    db_path(path, sizeof(path));
    (void)fsutil_mkdir_p(music_config_dir());
    sqlite3 *db = NULL;
    if (sqlite3_open(path, &db) != SQLITE_OK) {
        LOG_I("loudness", "cannot open %s: %s\n", path,
              db ? sqlite3_errmsg(db) : "?");
        if (db) sqlite3_close(db);
        return -1;
    }
    sqlite3_busy_timeout(db, 2000);
    /* WAL keeps a reader from blocking the measuring thread and survives a
     * power cut far better than the default rollback journal on /data. */
    (void)sqlite3_exec(db, "PRAGMA journal_mode=WAL", NULL, NULL, NULL);
    (void)sqlite3_exec(db, "PRAGMA synchronous=NORMAL", NULL, NULL, NULL);
    if (!atomic_load(&g_schema_ready)) {
        char *err = NULL;
        if (sqlite3_exec(db,
                "CREATE TABLE IF NOT EXISTS loudness("
                "path TEXT PRIMARY KEY, mtime INTEGER NOT NULL, "
                "lufs REAL NOT NULL, updated INTEGER NOT NULL, "
                "mtime_ns INTEGER NOT NULL DEFAULT 0, "
                "size INTEGER NOT NULL DEFAULT 0);",
                NULL, NULL, &err) != SQLITE_OK) {
            LOG_I("loudness", "schema: %s\n", err ? err : "?");
            sqlite3_free(err);
            sqlite3_close(db);
            return -1;
        }
        /* Migrate a pre-AUD-04 table.  These fail (harmlessly) on a table that
         * already has the columns, which is why the result is ignored - but
         * they only run once per process now. */
        (void)sqlite3_exec(db,
            "ALTER TABLE loudness ADD COLUMN mtime_ns INTEGER NOT NULL DEFAULT 0",
            NULL, NULL, NULL);
        (void)sqlite3_exec(db,
            "ALTER TABLE loudness ADD COLUMN size INTEGER NOT NULL DEFAULT 0",
            NULL, NULL, NULL);
        atomic_store(&g_schema_ready, 1);
    }
    *out = db;
    return 0;
}

/* In-memory front for the DB.  The prefetch path looks up the *next* track
 * every second, so a stat() must be enough once a row has been read: the
 * version in the entry guards against a replaced file. */
#define LOUDNESS_CACHE 48
typedef struct {
    char path[LOUDNESS_PATH];
    FileVersion ver;
    double lufs;
    int used;
} CacheEntry;
static CacheEntry g_cache[LOUDNESS_CACHE];
static unsigned g_cache_rr;

static CacheEntry *cache_find(const char *path, const FileVersion *ver) {
    for (int i = 0; i < LOUDNESS_CACHE; i++) {
        CacheEntry *e = &g_cache[i];
        if (!e->used || strcmp(e->path, path)) continue;
        if (!version_eq_impl(&e->ver, ver)) return NULL;
        return e;
    }
    return NULL;
}

static void cache_put(const char *path, const FileVersion *ver, double lufs) {
    /* Same track already cached (new version): overwrite in place. */
    for (int i = 0; i < LOUDNESS_CACHE; i++) {
        CacheEntry *e = &g_cache[i];
        if (e->used && strcmp(e->path, path) == 0) {
            e->ver = *ver;
            e->lufs = lufs;
            return;
        }
    }
    /* Otherwise take the first free slot... */
    CacheEntry *slot = NULL;
    for (int i = 0; i < LOUDNESS_CACHE; i++) {
        if (!g_cache[i].used) { slot = &g_cache[i]; break; }
    }
    /* ...or rotate once the cache is full.  The old loop `continue`d on every
     * occupied slot and returned without storing anything as soon as all 48
     * entries were used (P2-02). */
    if (!slot) slot = &g_cache[(g_cache_rr++) % LOUDNESS_CACHE];
    snprintf(slot->path, sizeof(slot->path), "%s", path);
    slot->ver = *ver;
    slot->lufs = lufs;
    slot->used = 1;
}

static int file_version(const char *path, FileVersion *out) {
    struct stat st;
    if (stat(path, &st) != 0) return -1;
    out->sec = (long long)st.st_mtim.tv_sec;
    out->nsec = (long long)st.st_mtim.tv_nsec;
    out->size = (long long)st.st_size;
    return 0;
}

static int version_eq_impl(const FileVersion *a, const FileVersion *b) {
    return a->sec == b->sec && a->nsec == b->nsec && a->size == b->size;
}

int loudness_lookup(const char *path, double *lufs) {
    if (!path || !*path || !lufs) return -1;
    FileVersion ver;
    if (file_version(path, &ver) != 0) return -1;

    pthread_mutex_lock(&g_rmu);
    CacheEntry *hit = cache_find(path, &ver);
    if (hit) {
        *lufs = hit->lufs;
        pthread_mutex_unlock(&g_rmu);
        return 0;
    }
    if (g_rdb_failed) {
        pthread_mutex_unlock(&g_rmu);
        return -1;
    }
    if (!g_rdb && db_open(&g_rdb) != 0) {
        /* Latch only a permanent failure (no /data, disk full): a transient
         * SQLITE_BUSY must be retried on the next track instead of disabling
         * loudness for the whole session (P2-02). */
        int err = sqlite3_errcode(NULL);
        if (err == SQLITE_CANTOPEN || err == SQLITE_IOERR || err == SQLITE_FULL ||
            err == SQLITE_READONLY)
            g_rdb_failed = 1;
        pthread_mutex_unlock(&g_rmu);
        return -1;
    }
    sqlite3_stmt *st = NULL;
    int rc = -1;
    double lufs_out = 0.0;
    if (sqlite3_prepare_v2(g_rdb,
            "SELECT mtime, mtime_ns, size, lufs FROM loudness WHERE path=?1",
            -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, path, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(st) == SQLITE_ROW) {
            FileVersion db;
            db.sec = sqlite3_column_int64(st, 0);
            db.nsec = sqlite3_column_int64(st, 1);
            db.size = sqlite3_column_int64(st, 2);
            lufs_out = sqlite3_column_double(st, 3);
            if (version_eq_impl(&db, &ver)) {
                *lufs = lufs_out;
                cache_put(path, &ver, lufs_out);
                rc = 0;
            }
        }
    }
    sqlite3_finalize(st);
    pthread_mutex_unlock(&g_rmu);
    return rc;
}

/* All *_contains/_add/_remove helpers are called with g_mu held. */
static int queue_contains(const char *path) {
    for (int i = 0; i < g_count; i++) {
        int idx = (g_head + i) % LOUDNESS_QUEUE;
        if (!strcmp(g_queue[idx], path)) return 1;
    }
    return 0;
}

static int inflight_contains(const char *path) {
    for (int i = 0; i < g_inflight_n; i++)
        if (!strcmp(g_inflight[i], path)) return 1;
    return 0;
}

/* A task is pending while it waits in the queue *or* while the worker is
 * measuring it (AUD-04): the dequeue window used to allow duplicates. */
static int task_pending(const char *path) {
    return queue_contains(path) || inflight_contains(path);
}

static void inflight_add(const char *path) {
    if (g_inflight_n >= LOUDNESS_QUEUE) return;
    snprintf(g_inflight[g_inflight_n++], LOUDNESS_PATH, "%s", path);
}

static void inflight_remove(const char *path) {
    for (int i = 0; i < g_inflight_n; i++) {
        if (strcmp(g_inflight[i], path)) continue;
        memmove(g_inflight[i], g_inflight[i + 1],
                (size_t)(g_inflight_n - i - 1) * LOUDNESS_PATH);
        g_inflight_n--;
        return;
    }
}

static int measure_file(const char *path, double *lufs) {
    atomic_fetch_add(&g_measures, 1);
    MediaDecoder *dec = media_decode_open(path, 0.0);
    if (!dec) {
        LOG_I("loudness", "cannot decode %s\n", path);
        return -1;
    }
    int in_ch = dec->channels > 0 ? dec->channels : 2;
    if (in_ch > 2) in_ch = 2;
    int out_ch = in_ch;
    LoudnessMeter *meter = loudness_meter_new(48000, out_ch);
    SwrContext *swr = NULL;
    AVChannelLayout in_layout, out_layout;
    av_channel_layout_default(&in_layout, in_ch);
    av_channel_layout_default(&out_layout, out_ch);
    int rc = swr_alloc_set_opts2(&swr, &out_layout, AV_SAMPLE_FMT_FLT, 48000,
                                 &in_layout, AV_SAMPLE_FMT_S32,
                                 dec->rate > 0 ? dec->rate : 44100, 0, NULL);
    if (rc < 0 || !swr || swr_init(swr) < 0 || !meter) {
        LOG_I("loudness", "resampler init failed for %s\n", path);
        if (swr) swr_free(&swr);
        if (meter) loudness_meter_free(meter);
        dec->close(dec);
        av_channel_layout_uninit(&in_layout);
        av_channel_layout_uninit(&out_layout);
        return -1;
    }
    int32_t *in = malloc(4096 * 2 * sizeof(*in));
    float *out = malloc(8192 * 2 * sizeof(*out));
    int ok = in && out;
    while (ok) {
        int n = dec->read(dec, in, 4096);
        if (n < 0) { ok = 0; break; }
        if (n == 0) break;
        const uint8_t *inp = (const uint8_t *)in;
        int left = n;
        while (left > 0) {
            uint8_t *outp = (uint8_t *)out;
            int got = swr_convert(swr, &outp, 8192, &inp, left);
            if (got < 0) { ok = 0; break; }
            if (got > 0 && loudness_meter_feed(meter, out, (size_t)got) != 0) {
                ok = 0;
                break;
            }
            left = 0; /* swr_convert consumed the whole input chunk */
        }
    }
    if (ok) {
        /* Flush the resampler tail. */
        for (;;) {
            uint8_t *outp = (uint8_t *)out;
            int got = swr_convert(swr, &outp, 8192, NULL, 0);
            if (got <= 0) break;
            if (loudness_meter_feed(meter, out, (size_t)got) != 0) {
                ok = 0;
                break;
            }
        }
    }
    if (ok && loudness_meter_finish(meter, lufs) != 0) ok = 0;
    free(in);
    free(out);
    swr_free(&swr);
    loudness_meter_free(meter);
    dec->close(dec);
    av_channel_layout_uninit(&in_layout);
    av_channel_layout_uninit(&out_layout);
    return ok ? 0 : -1;
}

static void *worker(void *arg) {
    (void)arg;
    /* Sole owner of the write connection: it is opened here, used only here
     * and closed here.  Publishing it in a global made loudness_shutdown()
     * close the same handle a second time (heap UAF, 2026-11-26 review P0-03). */
    sqlite3 *db = NULL;
    (void)db_open(&db);       /* db stays NULL on failure */
    for (;;) {
        char path[LOUDNESS_PATH];
        pthread_mutex_lock(&g_mu);
        while (!g_stop && g_count == 0) pthread_cond_wait(&g_cv, &g_mu);
        if (g_stop) { pthread_mutex_unlock(&g_mu); break; }
        snprintf(path, sizeof(path), "%s", g_queue[g_head]);
        g_head = (g_head + 1) % LOUDNESS_QUEUE;
        g_count--;
        inflight_add(path);
        pthread_mutex_unlock(&g_mu);

        FileVersion before, after;
        double lufs = 0.0;
        int have_before = file_version(path, &before) == 0;
        int measured = have_before && measure_file(path, &lufs) == 0;
        /* The file changed while we were measuring: the result describes a
         * mix of two versions (or the decode broke on a truncated stream).
         * Drop it and requeue instead of binding the old LUFS to the new
         * version (AUD-04).  A file that vanished before measuring is just
         * dropped. */
        int changed = have_before && (file_version(path, &after) != 0 ||
                                      !version_eq_impl(&before, &after));

        if (measured && !changed) {
            if (db) {
                sqlite3_stmt *st = NULL;
                if (sqlite3_prepare_v2(db,
                        "INSERT INTO loudness(path,mtime,mtime_ns,size,lufs,updated) "
                        "VALUES(?1,?2,?3,?4,?5,?6) "
                        "ON CONFLICT(path) DO UPDATE SET mtime=?2,mtime_ns=?3,"
                        "size=?4,lufs=?5,updated=?6",
                        -1, &st, NULL) == SQLITE_OK) {
                    sqlite3_bind_text(st, 1, path, -1, SQLITE_TRANSIENT);
                    sqlite3_bind_int64(st, 2, before.sec);
                    sqlite3_bind_int64(st, 3, before.nsec);
                    sqlite3_bind_int64(st, 4, before.size);
                    sqlite3_bind_double(st, 5, lufs);
                    sqlite3_bind_int64(st, 6, (sqlite3_int64)time(NULL));
                    if (sqlite3_step(st) != SQLITE_DONE)
                        LOG_I("loudness", "db write %s: %s\n", path, sqlite3_errmsg(db));
                }
                sqlite3_finalize(st);
            }
            pthread_mutex_lock(&g_rmu);
            cache_put(path, &before, lufs);
            pthread_mutex_unlock(&g_rmu);
            LOG_I("loudness", "%s: %.2f LUFS\n", path, lufs);
            /* Keep the path in-flight until the DB row exists: a prefetch
             * landing in between would miss the cache and enqueue a
             * duplicate measure (AUD-04). */
            pthread_mutex_lock(&g_mu);
            inflight_remove(path);
            pthread_mutex_unlock(&g_mu);
            LoudnessReadyCb cb = g_ready;
            if (cb) cb(path, lufs);
        } else {
            int requeued = 0;
            pthread_mutex_lock(&g_mu);
            inflight_remove(path);
            if (changed && !g_stop && g_count < LOUDNESS_QUEUE &&
                !task_pending(path)) {
                snprintf(g_queue[g_tail], LOUDNESS_PATH, "%s", path);
                g_tail = (g_tail + 1) % LOUDNESS_QUEUE;
                g_count++;
                pthread_cond_signal(&g_cv);
                requeued = 1;
            }
            pthread_mutex_unlock(&g_mu);
            if (changed)
                LOG_I("loudness", "%s: changed during measurement, %s\n",
                      path, requeued ? "requeued" : "dropped");
        }
    }
    if (db) {
        sqlite3_close(db);
        db = NULL;
    }
    return NULL;
}

void loudness_init(void) {
    pthread_mutex_lock(&g_mu);
    if (g_started) { pthread_mutex_unlock(&g_mu); return; }
    g_started = 1;
    g_stop = 0;
    pthread_mutex_unlock(&g_mu);
    if (pthread_create(&g_thread, NULL, worker, NULL) != 0) {
        LOG_I("loudness", "cannot start worker\n");
        pthread_mutex_lock(&g_mu);
        g_started = 0;
        pthread_mutex_unlock(&g_mu);
    }
}

void loudness_shutdown(void) {
    pthread_mutex_lock(&g_mu);
    if (!g_started) { pthread_mutex_unlock(&g_mu); return; }
    g_stop = 1;
    pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_mu);
    pthread_join(g_thread, NULL);
    pthread_mutex_lock(&g_rmu);
    /* Only the reader connection lives here; the writer one belonged to the
     * worker thread and is already closed (P0-03). */
    if (g_rdb) { sqlite3_close(g_rdb); g_rdb = NULL; }
    g_rdb_failed = 0;
    memset(g_cache, 0, sizeof(g_cache));
    g_cache_rr = 0;
    pthread_mutex_unlock(&g_rmu);
    pthread_mutex_lock(&g_mu);
    g_started = 0;
    pthread_mutex_unlock(&g_mu);
}

void loudness_set_ready_cb(LoudnessReadyCb cb) {
    g_ready = cb;
}

int loudness_request(const char *path) {
    if (!path || !*path) return -1;
    FileVersion ver;
    if (file_version(path, &ver) != 0) return -1;
    double lufs = 0.0;
    if (loudness_lookup(path, &lufs) == 0) return 0;
    pthread_mutex_lock(&g_mu);
    if (task_pending(path)) {
        pthread_mutex_unlock(&g_mu);
        return 0;
    }
    if (g_count >= LOUDNESS_QUEUE) {
        pthread_mutex_unlock(&g_mu);
        LOG_I("loudness", "queue full, dropping %s\n", path);
        return -1;
    }
    snprintf(g_queue[g_tail], LOUDNESS_PATH, "%s", path);
    g_tail = (g_tail + 1) % LOUDNESS_QUEUE;
    g_count++;
    pthread_cond_signal(&g_cv);
    pthread_mutex_unlock(&g_mu);
    return 0;
}

long loudness_measure_count(void) {
    return atomic_load(&g_measures);
}
