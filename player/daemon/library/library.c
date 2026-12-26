/* library.c - SQLite-backed media library with a throttled background scanner.
 *
 * The UI never queries SQLite during normal operation.  library_init() loads a
 * complete snapshot; the scanner appends newly probed tracks to that snapshot
 * in discovery order, and the UI picks them up on its 1 s tick.  When the scan
 * finishes the UI calls library_finalize_scan() to sort the snapshot once.
 *
 * Settings/mount code can call library_rescan() after mounting or unmounting a
 * root; a running scan is never restarted concurrently.
 */
#define _GNU_SOURCE
#include "daemon/library/internal.h"
#include "daemon/library/dirconfig.h"
#include "shared/log.h"

/* The module's single state object. */
Library g_lib = {
    .roots = {
        { NULL, "internal", 0, 0 },
        { NULL, "sd",       0, 0 },
    },
    .generation = 1,
};

#include "daemon/media/media.h"
#include "shared/pathcfg.h"

#include <sqlite3.h>
#include <unicase.h>
#include <uninorm.h>

#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>



/* ------------------------------------------------------------------ */
/* helpers                                                             */
/* ------------------------------------------------------------------ */

int64_t realtime_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

int64_t stat_mtime_ns(const struct stat *st) {
    return (int64_t)st->st_mtim.tv_sec * 1000000000LL + st->st_mtim.tv_nsec;
}

/* Delegates to the media layer: the scanner and the file browser must agree on
 * what an audio file is (LIB-01). */
int has_audio_suffix(const char *name) {
    return media_is_audio_path(name);
}

void strip_ext(const char *path, char *out, size_t outsz) {
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    snprintf(out, outsz, "%s", base);
    char *dot = strrchr(out, '.');
    if (dot) *dot = 0;
}

void sibling_cover(const char *path, char *out, size_t cap) {
    static const char *const names[] = { "cover.jpg", "cover.png" };
    out[0] = 0;
    const char *slash = strrchr(path, '/');
    if (!slash) return;
    int dirlen = (int)(slash - path);
    if (dirlen <= 0 || (size_t)dirlen + 12 >= cap) return;
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        snprintf(out, cap, "%.*s/%s", dirlen, path, names[i]);
        if (access(out, R_OK) == 0) return;
    }
    out[0] = 0;
}

void path_relative(const char *root, const char *path,
                          char *out, size_t outsz) {
    size_t n = strlen(root);
    if (!strncmp(path, root, n) && path[n] == '/')
        snprintf(out, outsz, "%s", path + n + 1);
    else
        snprintf(out, outsz, "%s", path);
}

void mkdir_parent(const char *path) {
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s", path);
    char *slash = strrchr(tmp, '/');
    if (!slash) return;
    *slash = 0;
    if (tmp[0]) mkdir(tmp, 0755);
}

/* Artist identity fallback when MUSICBRAINZ_ARTISTID is absent:
 * NFKC + full Unicode casefold (libunistring), then trim.  MBIDs remain the
 * primary identity; this key only groups tracks without one (ADR-0019). */
void artist_sort_key(const char *name, char *out, size_t cap) {
    out[0] = 0;
    if (!name || !name[0] || cap < 2) return;

    size_t len = 0;
    uint8_t *key = u8_casefold((const uint8_t *)name, strlen(name), NULL,
                               UNINORM_NFKC, NULL, &len);
    if (key && len > 0) {
        size_t n = len < cap - 1 ? len : cap - 1;
        memcpy(out, key, n);
        out[n] = 0;
    } else {
        /* Malformed UTF-8: keep a deterministic ASCII fallback. */
        size_t i = 0;
        for (; name[i] && i + 1 < cap; i++) {
            unsigned char c = (unsigned char)name[i];
            out[i] = (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : (char)c;
        }
        out[i] = 0;
    }
    free(key);

    char *p = out;
    while (*p == ' ' || *p == '\t') p++;
    if (p != out) memmove(out, p, strlen(p) + 1);
    size_t n = strlen(out);
    while (n && (out[n - 1] == ' ' || out[n - 1] == '\t')) out[--n] = 0;
}

/* snapshot / scan result publishing                                   */
/* ------------------------------------------------------------------ */

int library_count(void) {
    return __atomic_load_n(&g_lib.count, __ATOMIC_ACQUIRE);
}

int library_visible_count(void) {
    int n = library_count(), visible = 0;
    for (int i = 0; i < n; i++)
        if (!g_lib.tracks[i].ignored) visible++;
    return visible;
}

const LibraryTrack *library_get(int idx) {
    if (idx < 0 || idx >= library_count()) return NULL;
    return &g_lib.tracks[idx];
}

/* FNV-1a 64 over path + stat identity: stable for the same file across
 * rescans/restarts, different for another card or a reused DB id. */
void library_uid(const char *path, unsigned long long dev,
                 unsigned long long ino, unsigned long long size,
                 unsigned long long mtime_ns, char *out, size_t n) {
    unsigned long long h = 1469598103934665603ull;
    const unsigned char *p = (const unsigned char *)path;
    while (p && *p) { h ^= *p++; h *= 1099511628211ull; }
    unsigned long long vals[4] = { dev, ino, size, mtime_ns };
    for (int i = 0; i < 4; i++) {
        for (int b = 0; b < 8; b++) {
            h ^= (vals[i] >> (b * 8)) & 0xff;
            h *= 1099511628211ull;
        }
    }
    snprintf(out, n, "%016llx", h);
}

int library_find_uid(const char *uid) {
    if (!uid || !uid[0]) return -1;
    int n = __atomic_load_n(&g_lib.count, __ATOMIC_ACQUIRE);
    for (int i = 0; i < n; i++)
        if (g_lib.tracks[i].uid[0] && !strcmp(g_lib.tracks[i].uid, uid))
            return i;
    return -1;
}

unsigned library_generation(void) {
    return __atomic_load_n(&g_lib.generation, __ATOMIC_ACQUIRE);
}

int library_find_id(int id) {
    int n = library_count();
    for (int i = 0; i < n; i++)
        if (g_lib.tracks[i].id == id) return i;
    return -1;
}

int library_find_path(const char *path) {
    if (!path) return -1;
    int n = library_count();
    for (int i = 0; i < n; i++)
        if (!strcmp(g_lib.tracks[i].path, path)) return i;
    return -1;
}

int library_dir_ignored(const char *dir) {
    return dirconfig_effective(dir);
}

typedef struct {
    int id;
    int ignored;
} IgnoredRow;

static void path_dirname_local(const char *path, char *out, size_t cap) {
    snprintf(out, cap, "%s", path ? path : "");
    char *slash = strrchr(out, '/');
    if (slash && slash != out) *slash = 0;
}

int library_set_dir_ignored(const char *dir, int on) {
    if (!dir || !dir[0] || !g_lib.db || library_scanning()) return -1;
    if (dirconfig_set_ignore(dir, on) != 0) return -1;

    char clean[512];
    snprintf(clean, sizeof(clean), "%s", dir);
    size_t n = strlen(clean);
    while (n > 1 && clean[n - 1] == '/') clean[--n] = 0;

    sqlite3_stmt *sel = NULL;
    if (sqlite3_prepare_v2(g_lib.db,
        "SELECT id, path FROM tracks WHERE path=? OR "
        "(substr(path,1,?)=? AND substr(path,?+1,1)='/')",
        -1, &sel, NULL) != SQLITE_OK)
        return -1;
    int len = (int)strlen(clean);
    sqlite3_bind_text(sel, 1, clean, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(sel, 2, len);
    sqlite3_bind_text(sel, 3, clean, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(sel, 4, len);

    IgnoredRow *rows = NULL;
    int count = 0, cap = 0, ok = 1;
    while (sqlite3_step(sel) == SQLITE_ROW) {
        if (count >= cap) {
            int ncap = cap ? cap * 2 : 64;
            IgnoredRow *p = realloc(rows, (size_t)ncap * sizeof(*p));
            if (!p) { ok = 0; break; }
            rows = p;
            cap = ncap;
        }
        rows[count].id = sqlite3_column_int(sel, 0);
        const unsigned char *p = sqlite3_column_text(sel, 1);
        char parent[512];
        path_dirname_local((const char *)p, parent, sizeof(parent));
        rows[count].ignored = dirconfig_effective(parent) ? 1 : 0;
        count++;
    }
    sqlite3_finalize(sel);
    if (!ok) { free(rows); return -1; }

    if (count > 0) {
        sqlite3_stmt *upd = NULL;
        if (sqlite3_prepare_v2(g_lib.db,
            "UPDATE tracks SET ignored=? WHERE id=?", -1, &upd, NULL) != SQLITE_OK) {
            free(rows);
            return -1;
        }
        db_exec(g_lib.db, "BEGIN IMMEDIATE");
        for (int i = 0; i < count; i++) {
            sqlite3_bind_int(upd, 1, rows[i].ignored);
            sqlite3_bind_int(upd, 2, rows[i].id);
            if (sqlite3_step(upd) != SQLITE_DONE) ok = 0;
            sqlite3_reset(upd);
            sqlite3_clear_bindings(upd);
        }
        sqlite3_finalize(upd);
        if (ok) db_exec(g_lib.db, "COMMIT");
        else db_exec(g_lib.db, "ROLLBACK");
    }
    free(rows);
    if (!ok) return -1;
    LOG_I("library", "dir ignore %s -> %d (%d tracks)\n", clean, on ? 1 : 0, count);
    return library_reload() < 0 ? -1 : 0;
}

int library_track_artists(const LibraryTrack *t, const char **out, int max) {
    if (!t || !out || max <= 0) return 0;
    if (t->artist_count > 0) {
        int n = t->artist_count < max ? t->artist_count : max;
        for (int i = 0; i < n; i++) out[i] = t->artists[i];
        return n;
    }
    if (t->artist[0]) {
        out[0] = t->artist;
        return 1;
    }
    out[0] = LIBRARY_UNKNOWN_ARTIST;
    return 1;
}

const char *library_track_album_artist(const LibraryTrack *t) {
    if (!t) return "";
    if (t->album_artist[0]) return t->album_artist;
    return t->artist;
}

static int artist_entry_cmp(const void *a, const void *b) {
    const ArtistEntry *x = (const ArtistEntry *)a;
    const ArtistEntry *y = (const ArtistEntry *)b;
    int c = strcasecmp(x->name, y->name);
    return c ? c : x->id - y->id;
}

static void rebuild_artist_index(void) {
    if (g_lib.index_generation == g_lib.generation) return;
    g_lib.artist_count = 0;
    int n = library_count();
    for (int i = 0; i < n; i++) {
        const LibraryTrack *t = &g_lib.tracks[i];
        if (t->ignored) continue;
        const char *names[MEDIA_MAX_ARTISTS];
        int m = library_track_artists(t, names, MEDIA_MAX_ARTISTS);
        for (int k = 0; k < m; k++) {
            if (!names[k][0]) continue;
            int aid = k < t->artist_count ? t->artist_ids[k] : 0;
            int found = -1;
            for (int j = 0; j < g_lib.artist_count; j++) {
                ArtistEntry *e = &g_lib.artist_index[j];
                if (aid > 0 ? e->id == aid
                            : e->id == 0 && !strcmp(e->name, names[k])) {
                    found = j;
                    break;
                }
            }
            if (found >= 0) {
                g_lib.artist_index[found].tracks++;
            } else if (g_lib.artist_count < ARTIST_INDEX_MAX) {
                ArtistEntry *e = &g_lib.artist_index[g_lib.artist_count++];
                e->id = aid;
                snprintf(e->name, sizeof(e->name), "%s", names[k]);
                e->tracks = 1;
            }
        }
    }
    qsort(g_lib.artist_index, (size_t)g_lib.artist_count, sizeof(g_lib.artist_index[0]),
          artist_entry_cmp);
    g_lib.index_generation = g_lib.generation;
}

int library_artist_count(void) {
    rebuild_artist_index();
    return g_lib.artist_count;
}

const char *library_artist_name(int idx) {
    rebuild_artist_index();
    if (idx < 0 || idx >= g_lib.artist_count) return NULL;
    return g_lib.artist_index[idx].name;
}

int library_artist_id(int idx) {
    rebuild_artist_index();
    if (idx < 0 || idx >= g_lib.artist_count) return 0;
    return g_lib.artist_index[idx].id;
}

int library_artist_track_count(int idx) {
    rebuild_artist_index();
    if (idx < 0 || idx >= g_lib.artist_count) return 0;
    return g_lib.artist_index[idx].tracks;
}

int library_track_has_artist_id(const LibraryTrack *t, int artist_id) {
    if (!t || artist_id <= 0) return 0;
    for (int k = 0; k < t->artist_count; k++)
        if (t->artist_ids[k] == artist_id) return 1;
    return 0;
}

int library_has_track_artist(const char *name) {
    if (!name || !name[0]) return 0;
    rebuild_artist_index();
    for (int i = 0; i < g_lib.artist_count; i++)
        if (!strcmp(g_lib.artist_index[i].name, name)) return 1;
    return 0;
}
void publish_track(const LibraryTrack *t) {
    if (library_scanning()) return;   /* DB-only; daemon reloads at end (V01) */
    if (library_find_path(t->path) >= 0) return;
    int n = __atomic_load_n(&g_lib.count, __ATOMIC_ACQUIRE);
    if (n >= LIBRARY_MAX_TRACKS) return;
    memcpy(&g_lib.tracks[n], t, sizeof(*t));
    __atomic_store_n(&g_lib.count, n + 1, __ATOMIC_RELEASE);
    g_lib.sorted = 0;
    g_lib.generation++;
    g_lib.index_generation = 0;
}

int track_cmp_path(const void *a, const void *b) {
    const LibraryTrack *ta = (const LibraryTrack *)a;
    const LibraryTrack *tb = (const LibraryTrack *)b;
    return strcmp(ta->path, tb->path);
}

void library_finalize_scan(void) {
    if (__atomic_load_n(&g_lib.scanning, __ATOMIC_ACQUIRE)) return;
    int n = library_count();
    if (g_lib.sorted || n < 2) return;
    qsort(g_lib.tracks, (size_t)n, sizeof(g_lib.tracks[0]), track_cmp_path);
    g_lib.sorted = 1;
    g_lib.generation++;
    g_lib.index_generation = 0;
}

/* ------------------------------------------------------------------ */
/* public lifecycle                                                    */
/* ------------------------------------------------------------------ */

int library_init(const char *db_path) {
    memset(g_lib.tracks, 0, sizeof(g_lib.tracks));
    __atomic_store_n(&g_lib.count, 0, __ATOMIC_RELEASE);
    g_lib.db = NULL;
    g_lib.inited = 1;
    g_lib.thread_started = 0;
    g_lib.sorted = 1;
    g_lib.stop = 0;
    g_lib.scanning = 0;
    g_lib.scan_done = 0;
    g_lib.scan_finished = 0;
    g_lib.scan_total = 0;
    g_lib.needs_reprobe = 0;
    g_lib.artist_count = 0;
    g_lib.generation++;
    g_lib.index_generation = 0;

    g_lib.roots[0].path = music_root();
    g_lib.roots[1].path = music_sd_root();

    if (!db_path || !db_path[0]) return 0;
    mkdir_parent(db_path);
    if (db_open(db_path, &g_lib.db) != 0) {
        LOG_I("library", "running without SQLite\n");
        return 0;
    }
    int upgraded = 0;
    if (db_create_schema(g_lib.db, &upgraded) != 0) {
        LOG_I("library", "schema failed, running without SQLite\n");
        sqlite3_close(g_lib.db);
        g_lib.db = NULL;
        return 0;
    }
    g_lib.needs_reprobe = upgraded;
    load_roots(g_lib.db);
    int n = load_snapshot(g_lib.db);
    LOG_I("library", "loaded %d tracks from %s\n", n, db_path);
    if (g_lib.needs_reprobe)
        LOG_I("library", "schema upgrade needs one re-probe scan\n");
    return n;
}

int library_needs_reprobe(void) {
    return g_lib.needs_reprobe;
}

int library_reload(void) {
    if (!g_lib.db || library_scanning()) return -1;
    return load_snapshot(g_lib.db);
}

int library_drop_root(const char *root_path) {
    if (!g_lib.db || !root_path || library_scanning()) return -1;
    int id = -1;
    for (int i = 0; i < ROOT_COUNT; i++) {
        if (!strcmp(g_lib.roots[i].path, root_path)) {
            id = g_lib.roots[i].id;
            g_lib.roots[i].present = 0;
            break;
        }
    }
    if (id < 0) return -1;
    char sql[160];
    snprintf(sql, sizeof(sql), "DELETE FROM tracks WHERE root_id=%d", id);
    db_exec(g_lib.db, sql);
    snprintf(sql, sizeof(sql), "UPDATE roots SET present=0 WHERE id=%d", id);
    db_exec(g_lib.db, sql);
    LOG_I("library", "dropped root %s\n", root_path);
    return load_snapshot(g_lib.db);
}

int library_rebuild(void) {
    if (!g_lib.inited || !g_lib.db) return -1;
    if (library_scanning()) return 0;

    const char *fn = sqlite3_db_filename(g_lib.db, "main");
    if (!fn || !fn[0]) return -1;
    char db_path[512];
    snprintf(db_path, sizeof(db_path), "%s", fn);

    if (g_lib.thread_started) {
        pthread_join(g_lib.thread, NULL);
        g_lib.thread_started = 0;
    }
    sqlite3_close(g_lib.db);
    g_lib.db = NULL;
    memset(g_lib.tracks, 0, sizeof(g_lib.tracks));
    __atomic_store_n(&g_lib.count, 0, __ATOMIC_RELEASE);
    g_lib.sorted = 1;
    g_lib.artist_count = 0;
    g_lib.generation++;
    g_lib.index_generation = 0;

    unlink(db_path);
    char aux[600];
    snprintf(aux, sizeof(aux), "%s-wal", db_path);
    unlink(aux);
    snprintf(aux, sizeof(aux), "%s-shm", db_path);
    unlink(aux);

    mkdir_parent(db_path);
    if (db_open(db_path, &g_lib.db) != 0) {
        LOG_I("library", "rebuild: cannot create %s\n", db_path);
        return -1;
    }
    if (db_create_schema(g_lib.db, NULL) != 0) {
        LOG_I("library", "rebuild: schema failed\n");
        sqlite3_close(g_lib.db);
        g_lib.db = NULL;
        return -1;
    }
    load_roots(g_lib.db);
    int n = load_snapshot(g_lib.db);
    LOG_I("library", "rebuilt %s (snapshot=%d), starting scan\n",
            db_path, n);
    if (library_rescan() != 0) return -1;
    return 1;
}

int library_take_scan_finished(void) {
    return __atomic_exchange_n(&g_lib.scan_finished, 0, __ATOMIC_ACQ_REL);
}

int library_scanning(void) {
    return __atomic_load_n(&g_lib.scanning, __ATOMIC_ACQUIRE);
}

void library_scan_progress(int *done, int *total) {
    if (done) *done = __atomic_load_n(&g_lib.scan_done, __ATOMIC_ACQUIRE);
    if (total) *total = __atomic_load_n(&g_lib.scan_total, __ATOMIC_ACQUIRE);
}

int library_rescan(void) {
    if (!g_lib.inited) return -1;
    if (__atomic_load_n(&g_lib.scanning, __ATOMIC_ACQUIRE)) return -1;
    if (g_lib.thread_started) {
        pthread_join(g_lib.thread, NULL);
        g_lib.thread_started = 0;
    }
    g_lib.stop = 0;
    g_lib.scan_done = 0;
    g_lib.scan_finished = 0;
    g_lib.scan_total = 0;
    __atomic_store_n(&g_lib.scanning, 1, __ATOMIC_RELEASE);
    if (pthread_create(&g_lib.thread, NULL, scanner_thread, NULL) != 0) {
        __atomic_store_n(&g_lib.scanning, 0, __ATOMIC_RELEASE);
        LOG_I("library", "cannot start scanner thread\n");
        return -1;
    }
    g_lib.thread_started = 1;
    return 0;
}

#ifdef __EMSCRIPTEN__
int library_rescan_sync(void) {
    if (!g_lib.inited) return -1;
    if (__atomic_load_n(&g_lib.scanning, __ATOMIC_ACQUIRE)) return -1;
    if (g_lib.thread_started) {
        pthread_join(g_lib.thread, NULL);
        g_lib.thread_started = 0;
    }
    g_lib.stop = 0;
    g_lib.scan_done = 0;
    g_lib.scan_finished = 0;
    g_lib.scan_total = 0;
    __atomic_store_n(&g_lib.scanning, 1, __ATOMIC_RELEASE);
    scanner_thread(NULL);
    return 0;
}
#endif

void library_shutdown(void) {
    if (!g_lib.inited) return;
    __atomic_store_n(&g_lib.stop, 1, __ATOMIC_RELEASE);
    if (g_lib.thread_started) {
        pthread_join(g_lib.thread, NULL);
        g_lib.thread_started = 0;
    }
    if (g_lib.db) {
        sqlite3_close(g_lib.db);
        g_lib.db = NULL;
    }
    g_lib.inited = 0;
}
