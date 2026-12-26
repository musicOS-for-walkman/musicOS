/* library_scan.c - the throttled background scanner.
 *
 * See library_internal.h: the scanner walks the roots, probes changed files
 * and upserts them in batches.  It never serves a query; the snapshot the UI
 * reads is rebuilt by library.c when a scan finishes.
 */
#include "daemon/library/internal.h"
#include "daemon/library/dirconfig.h"
#include "shared/log.h"
#include "web_media.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* scanner                                                             */
/* ------------------------------------------------------------------ */

typedef struct {
    char path[512];
    int root;
    int ignored;
} ScanItem;

typedef struct {
    ScanItem *items;
    int n;
    int cap;
    int errors;          /* opendir/stat/realloc failures: snapshot incomplete */
} ScanList;

static int scan_list_add(ScanList *l, const char *path, int root, int ignored) {
    if (l->n >= l->cap) {
        int cap = l->cap ? l->cap * 2 : 256;
        ScanItem *p = realloc(l->items, (size_t)cap * sizeof(*p));
        if (!p) return -1;
        l->items = p;
        l->cap = cap;
    }
    snprintf(l->items[l->n].path, sizeof(l->items[l->n].path), "%s", path);
    l->items[l->n].root = root;
    l->items[l->n].ignored = ignored;
    l->n++;
    return 0;
}

static int has_m3u_suffix(const char *name) {
    const char *e = strrchr(name, '.');
    return e && !strcasecmp(e, ".m3u");
}

static void scan_dir(const char *dir, int root, int inherited_ignored,
                     ScanList *list, ScanList *m3u) {
    int ignored = inherited_ignored || dirconfig_own_ignore(dir);
    DIR *d = opendir(dir);
    if (!d) {
        LOG_I("library", "scan: cannot open %s: %s\n", dir, strerror(errno));
        list->errors++;
        return;
    }
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        char full[512];
        int n = snprintf(full, sizeof(full), "%s/%s", dir, de->d_name);
        if (n < 0 || (size_t)n >= sizeof(full)) {
            list->errors++;
            continue;
        }
        struct stat st;
        if (stat(full, &st) != 0) {
            list->errors++;
            continue;
        }
        if (S_ISDIR(st.st_mode)) scan_dir(full, root, ignored, list, m3u);
        else if (S_ISREG(st.st_mode)) {
            if (has_audio_suffix(de->d_name)) {
                if (scan_list_add(list, full, root, ignored) != 0) list->errors++;
            } else if (has_m3u_suffix(de->d_name)) {
                if (scan_list_add(m3u, full, root, 0) != 0) list->errors++;
            }
        }
    }
    closedir(d);
}

typedef struct {
    sqlite3_stmt *lookup;
    sqlite3_stmt *seen;
    sqlite3_stmt *upsert;
    sqlite3_stmt *fail;
    sqlite3_stmt *fetch;
    sqlite3_stmt *id_sel;
    sqlite3_stmt *artist_upd_mbid;
    sqlite3_stmt *artist_ins_mbid;
    sqlite3_stmt *artist_sel_mbid;
    sqlite3_stmt *artist_sel_sort;
    sqlite3_stmt *artist_ins;
    sqlite3_stmt *ta_del;
    sqlite3_stmt *ta_ins;
    int batch;
    int in_tx;
} ScanDb;

static void scan_db_commit(ScanDb *sd) {
    if (!sd->in_tx) return;
    sqlite3_exec(sd->upsert ? sqlite3_db_handle(sd->upsert) : NULL, "COMMIT", NULL, NULL, NULL);
    sd->in_tx = 0;
    sd->batch = 0;
}

static void scan_db_begin(ScanDb *sd) {
    if (sd->in_tx) return;
    sqlite3_exec(sqlite3_db_handle(sd->upsert), "BEGIN IMMEDIATE", NULL, NULL, NULL);
    sd->in_tx = 1;
    sd->batch = 0;
}

static int scan_db_prepare(sqlite3 *db, ScanDb *sd) {
    memset(sd, 0, sizeof(*sd));
    if (!db) return 0;
    if (sqlite3_prepare_v2(db,
        "SELECT id, metadata_state, file_size, mtime_ns, metadata_version"
        " FROM tracks WHERE path=?",
        -1, &sd->lookup, NULL) != SQLITE_OK) goto fail;
    if (sqlite3_prepare_v2(db,
        "UPDATE tracks SET last_seen_scan=?, present=1, ignored=? WHERE id=?",
        -1, &sd->seen, NULL) != SQLITE_OK) goto fail;
    if (sqlite3_prepare_v2(db,
        "INSERT INTO tracks("
        " root_id, rel_path, path, file_size, mtime_ns,"
        " title, artist, album, album_artist, track_no, disc_no,"
        " duration_ms, sample_rate, channels, bit_depth, codec, format,"
        " cover_path, has_embedded_cover, metadata_state, metadata_version,"
        " last_seen_scan, present, added_ms, updated_ms, ignored, uid)"
        " VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)"
        " ON CONFLICT(path) DO UPDATE SET"
        " root_id=excluded.root_id, rel_path=excluded.rel_path,"
        " file_size=excluded.file_size, mtime_ns=excluded.mtime_ns,"
        " title=excluded.title, artist=excluded.artist, album=excluded.album,"
        " album_artist=excluded.album_artist, track_no=excluded.track_no,"
        " disc_no=excluded.disc_no, duration_ms=excluded.duration_ms,"
        " sample_rate=excluded.sample_rate, channels=excluded.channels,"
        " bit_depth=excluded.bit_depth, codec=excluded.codec,"
        " format=excluded.format, cover_path=excluded.cover_path,"
        " has_embedded_cover=excluded.has_embedded_cover,"
        " metadata_state=1, metadata_version=excluded.metadata_version,"
        " last_seen_scan=excluded.last_seen_scan, present=1,"
        " updated_ms=excluded.updated_ms, ignored=excluded.ignored,"
        " uid=excluded.uid",
        -1, &sd->upsert, NULL) != SQLITE_OK) goto fail;
    if (sqlite3_prepare_v2(db,
        "INSERT INTO tracks("
        " root_id, rel_path, path, file_size, mtime_ns, metadata_state,"
        " last_seen_scan, present, added_ms, updated_ms, ignored, uid)"
        " VALUES(?,?,?,?,?,2,?,1,?,?,?,?)"
        " ON CONFLICT(path) DO UPDATE SET"
        " root_id=excluded.root_id, rel_path=excluded.rel_path,"
        " file_size=excluded.file_size, mtime_ns=excluded.mtime_ns,"
        " last_seen_scan=excluded.last_seen_scan, present=1,"
        " updated_ms=excluded.updated_ms, ignored=excluded.ignored,"
        " uid=excluded.uid",
        -1, &sd->fail, NULL) != SQLITE_OK) goto fail;
    if (sqlite3_prepare_v2(db,
        "SELECT id, path, cover_path, title, artist, album, album_artist,"
        " track_no, disc_no, codec, format, duration_ms,"
        " sample_rate, channels, bit_depth, file_size, ignored"
        " , uid FROM tracks WHERE id=?", -1, &sd->fetch, NULL) != SQLITE_OK)
        goto fail;
    if (sqlite3_prepare_v2(db, "SELECT id FROM tracks WHERE path=?",
                           -1, &sd->id_sel, NULL) != SQLITE_OK) goto fail;
    if (sqlite3_prepare_v2(db,
        "UPDATE artists SET name=?, sort_key=? WHERE mbid=?",
        -1, &sd->artist_upd_mbid, NULL) != SQLITE_OK) goto fail;
    if (sqlite3_prepare_v2(db,
        "INSERT INTO artists(name, sort_key, mbid) VALUES(?,?,?)"
        " ON CONFLICT(mbid) DO UPDATE SET"
        " name=excluded.name, sort_key=excluded.sort_key",
        -1, &sd->artist_ins_mbid, NULL) != SQLITE_OK) goto fail;
    if (sqlite3_prepare_v2(db, "SELECT id FROM artists WHERE mbid=?",
                           -1, &sd->artist_sel_mbid, NULL) != SQLITE_OK) goto fail;
    if (sqlite3_prepare_v2(db,
        "SELECT id FROM artists WHERE sort_key=?"
        " ORDER BY (mbid IS NULL) DESC, id LIMIT 1",
        -1, &sd->artist_sel_sort, NULL) != SQLITE_OK) goto fail;
    if (sqlite3_prepare_v2(db,
        "INSERT INTO artists(name, sort_key) VALUES(?,?)",
        -1, &sd->artist_ins, NULL) != SQLITE_OK) goto fail;
    if (sqlite3_prepare_v2(db, "DELETE FROM track_artists WHERE track_id=?",
                           -1, &sd->ta_del, NULL) != SQLITE_OK) goto fail;
    if (sqlite3_prepare_v2(db,
        "INSERT OR IGNORE INTO track_artists(track_id, artist_id, role, pos)"
        " VALUES(?,?,?,?)", -1, &sd->ta_ins, NULL) != SQLITE_OK) goto fail;
    return 0;
fail:
    LOG_I("library", "prepare scan: %s\n", sqlite3_errmsg(db));
    return -1;
}

static void scan_db_finalize(ScanDb *sd) {
    scan_db_commit(sd);
    sqlite3_finalize(sd->lookup);
    sqlite3_finalize(sd->seen);
    sqlite3_finalize(sd->upsert);
    sqlite3_finalize(sd->fail);
    sqlite3_finalize(sd->fetch);
    sqlite3_finalize(sd->id_sel);
    sqlite3_finalize(sd->artist_upd_mbid);
    sqlite3_finalize(sd->artist_ins_mbid);
    sqlite3_finalize(sd->artist_sel_mbid);
    sqlite3_finalize(sd->artist_sel_sort);
    sqlite3_finalize(sd->artist_ins);
    sqlite3_finalize(sd->ta_del);
    sqlite3_finalize(sd->ta_ins);
    memset(sd, 0, sizeof(*sd));
}

static int scan_db_artist_id(ScanDb *sd, const char *name, const char *mbid) {
    if (!name || !name[0]) return -1;
    sqlite3 *db = sqlite3_db_handle(sd->id_sel);
    char sort_key[MEDIA_ARTIST_LEN];
    artist_sort_key(name, sort_key, sizeof(sort_key));
    int id = -1;

    if (mbid && mbid[0]) {
        sqlite3_stmt *upd = sd->artist_upd_mbid;
        sqlite3_bind_text(upd, 1, name, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(upd, 2, sort_key, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(upd, 3, mbid, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(upd) == SQLITE_DONE && sqlite3_changes(db) == 0) {
            sqlite3_stmt *ins = sd->artist_ins_mbid;
            sqlite3_bind_text(ins, 1, name, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(ins, 2, sort_key, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(ins, 3, mbid, -1, SQLITE_TRANSIENT);
            sqlite3_step(ins);
            sqlite3_reset(ins);
            sqlite3_clear_bindings(ins);
        }
        sqlite3_reset(upd);
        sqlite3_clear_bindings(upd);

        sqlite3_stmt *sel = sd->artist_sel_mbid;
        sqlite3_bind_text(sel, 1, mbid, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(sel) == SQLITE_ROW) id = sqlite3_column_int(sel, 0);
        sqlite3_reset(sel);
        sqlite3_clear_bindings(sel);
        return id;
    }

    /* No MBID: normalized name is the identity.  Prefer an existing row that
     * also has no MBID, but reuse a same-name MBID row instead of creating a
     * duplicate display entry. */
    sqlite3_stmt *sel = sd->artist_sel_sort;
    sqlite3_bind_text(sel, 1, sort_key, -1, SQLITE_TRANSIENT);
    if (sqlite3_step(sel) == SQLITE_ROW) id = sqlite3_column_int(sel, 0);
    sqlite3_reset(sel);
    sqlite3_clear_bindings(sel);
    if (id >= 0) return id;

    sqlite3_stmt *ins = sd->artist_ins;
    sqlite3_bind_text(ins, 1, name, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(ins, 2, sort_key, -1, SQLITE_TRANSIENT);
    if (sqlite3_step(ins) == SQLITE_DONE)
        id = (int)sqlite3_last_insert_rowid(db);
    sqlite3_reset(ins);
    sqlite3_clear_bindings(ins);
    return id;
}

static void scan_db_set_artists(ScanDb *sd, int track_id, const MediaInfo *mi) {
    sqlite3_bind_int(sd->ta_del, 1, track_id);
    sqlite3_step(sd->ta_del);
    sqlite3_reset(sd->ta_del);
    sqlite3_clear_bindings(sd->ta_del);

    int count = mi->artist_count;
    if (count < 0) count = 0;
    if (count > MEDIA_MAX_ARTISTS) count = MEDIA_MAX_ARTISTS;

    for (int i = 0; i < count; i++) {
        const char *name = mi->artists[i];
        if (!name[0]) continue;
        const char *mbid = i < mi->artist_mbid_count ? mi->artist_mbids[i] : NULL;
        int artist_id = scan_db_artist_id(sd, name, mbid);
        if (artist_id < 0) continue;
        sqlite3_bind_int(sd->ta_ins, 1, track_id);
        sqlite3_bind_int(sd->ta_ins, 2, artist_id);
        sqlite3_bind_int(sd->ta_ins, 3, 0);
        sqlite3_bind_int(sd->ta_ins, 4, i);
        sqlite3_step(sd->ta_ins);
        sqlite3_reset(sd->ta_ins);
        sqlite3_clear_bindings(sd->ta_ins);
    }

    /* No ARTISTS: index the credit as one artist; never split "A feat. B". */
    if (count == 0 && mi->artist[0]) {
        int artist_id = scan_db_artist_id(sd, mi->artist, NULL);
        if (artist_id >= 0) {
            sqlite3_bind_int(sd->ta_ins, 1, track_id);
            sqlite3_bind_int(sd->ta_ins, 2, artist_id);
            sqlite3_bind_int(sd->ta_ins, 3, 0);
            sqlite3_bind_int(sd->ta_ins, 4, 0);
            sqlite3_step(sd->ta_ins);
            sqlite3_reset(sd->ta_ins);
            sqlite3_clear_bindings(sd->ta_ins);
        }
    }

    if (mi->album_artist[0]) {
        int artist_id = scan_db_artist_id(sd, mi->album_artist, NULL);
        if (artist_id >= 0) {
            sqlite3_bind_int(sd->ta_ins, 1, track_id);
            sqlite3_bind_int(sd->ta_ins, 2, artist_id);
            sqlite3_bind_int(sd->ta_ins, 3, 1);
            sqlite3_bind_int(sd->ta_ins, 4, 0);
            sqlite3_step(sd->ta_ins);
            sqlite3_reset(sd->ta_ins);
            sqlite3_clear_bindings(sd->ta_ins);
        }
    }
}

static void scan_db_upsert_ok(ScanDb *sd, int root_id, const char *rel,
                              const char *path, const struct stat *st,
                              const MediaInfo *mi, int scan_id, int64_t now,
                              int ignored) {
    LibraryTrack t;
    memset(&t, 0, sizeof(t));
    snprintf(t.path, sizeof(t.path), "%s", path);
    sibling_cover(path, t.cover, sizeof(t.cover));
    snprintf(t.title, sizeof(t.title), "%s", mi->title);
    snprintf(t.artist, sizeof(t.artist), "%s", mi->artist);
    snprintf(t.album, sizeof(t.album), "%s", mi->album);
    snprintf(t.album_artist, sizeof(t.album_artist), "%s", mi->album_artist);
    snprintf(t.codec, sizeof(t.codec), "%s", mi->codec);
    snprintf(t.format, sizeof(t.format), "%s", mi->format);
    t.track_no = mi->track_no;
    t.disc_no = mi->disc_no;
    t.artist_count = mi->artist_count;
    if (t.artist_count < 0) t.artist_count = 0;
    if (t.artist_count > MEDIA_MAX_ARTISTS) t.artist_count = MEDIA_MAX_ARTISTS;
    for (int i = 0; i < t.artist_count; i++)
        snprintf(t.artists[i], MEDIA_ARTIST_LEN, "%s", mi->artists[i]);
    if (!t.title[0]) strip_ext(path, t.title, sizeof(t.title));
    if (!t.artist[0]) snprintf(t.artist, sizeof(t.artist), "Unknown Artist");
    if (!t.album[0]) snprintf(t.album, sizeof(t.album), "Unknown Album");
    if (!t.codec[0]) snprintf(t.codec, sizeof(t.codec), "AUDIO");
    if (!t.format[0]) snprintf(t.format, sizeof(t.format), "AUDIO");
    t.duration = mi->duration > 0 ? mi->duration : 0;
    t.file_size = (long long)st->st_size;
    t.sample_rate = mi->rate;
    t.channels = mi->channels;
    t.bit_depth = mi->bit_depth;
    t.ignored = ignored;
    library_uid(path, (unsigned long long)st->st_dev,
                (unsigned long long)st->st_ino,
                (unsigned long long)st->st_size,
                (unsigned long long)stat_mtime_ns(st), t.uid, sizeof(t.uid));

    sqlite3_stmt *s = sd->upsert;
    sqlite3_bind_int(s, 1, root_id);
    sqlite3_bind_text(s, 2, rel, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(s, 3, path, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(s, 4, (sqlite3_int64)st->st_size);
    sqlite3_bind_int64(s, 5, stat_mtime_ns(st));
    sqlite3_bind_text(s, 6, t.title, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(s, 7, t.artist, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(s, 8, t.album, -1, SQLITE_TRANSIENT);
    if (t.album_artist[0]) sqlite3_bind_text(s, 9, t.album_artist, -1, SQLITE_TRANSIENT);
    else sqlite3_bind_null(s, 9);
    if (t.track_no > 0) sqlite3_bind_int(s, 10, t.track_no);
    else sqlite3_bind_null(s, 10);
    if (t.disc_no > 0) sqlite3_bind_int(s, 11, t.disc_no);
    else sqlite3_bind_null(s, 11);
    sqlite3_bind_int64(s, 12, (sqlite3_int64)t.duration * 1000);
    sqlite3_bind_int(s, 13, mi->rate);
    sqlite3_bind_int(s, 14, mi->channels);
    if (mi->bit_depth > 0) sqlite3_bind_int(s, 15, mi->bit_depth);
    else sqlite3_bind_null(s, 15);
    sqlite3_bind_text(s, 16, t.codec, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(s, 17, t.format, -1, SQLITE_TRANSIENT);
    if (t.cover[0]) sqlite3_bind_text(s, 18, t.cover, -1, SQLITE_TRANSIENT);
    else sqlite3_bind_null(s, 18);
    sqlite3_bind_int(s, 19, 0);
    sqlite3_bind_int(s, 20, 1);
    sqlite3_bind_int(s, 21, 2);              /* metadata_version */
    sqlite3_bind_int(s, 22, scan_id);
    sqlite3_bind_int(s, 23, 1);
    sqlite3_bind_int64(s, 24, now);
    sqlite3_bind_int64(s, 25, now);
    sqlite3_bind_int(s, 26, ignored ? 1 : 0);
    sqlite3_bind_text(s, 27, t.uid, -1, SQLITE_TRANSIENT);
    if (sqlite3_step(s) != SQLITE_DONE)
        LOG_I("library", "upsert %s: %s\n", path, sqlite3_errmsg(sqlite3_db_handle(s)));
    sqlite3_reset(s);
    sqlite3_clear_bindings(s);
    sd->batch++;

    int track_id = -1;
    sqlite3_bind_text(sd->id_sel, 1, path, -1, SQLITE_TRANSIENT);
    if (sqlite3_step(sd->id_sel) == SQLITE_ROW)
        track_id = sqlite3_column_int(sd->id_sel, 0);
    sqlite3_reset(sd->id_sel);
    sqlite3_clear_bindings(sd->id_sel);
    if (track_id >= 0) scan_db_set_artists(sd, track_id, mi);

    publish_track(&t);
}

static void scan_db_upsert_fail(ScanDb *sd, int root_id, const char *rel,
                                const char *path, const struct stat *st,
                                int scan_id, int64_t now, int ignored) {
    sqlite3_stmt *s = sd->fail;
    sqlite3_bind_int(s, 1, root_id);
    sqlite3_bind_text(s, 2, rel, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(s, 3, path, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(s, 4, (sqlite3_int64)st->st_size);
    sqlite3_bind_int64(s, 5, stat_mtime_ns(st));
    sqlite3_bind_int(s, 6, scan_id);
    sqlite3_bind_int64(s, 7, now);
    sqlite3_bind_int64(s, 8, now);
    sqlite3_bind_int(s, 9, ignored ? 1 : 0);
    char uid[24];
    library_uid(path, (unsigned long long)st->st_dev,
                (unsigned long long)st->st_ino,
                (unsigned long long)st->st_size,
                (unsigned long long)stat_mtime_ns(st), uid, sizeof(uid));
    sqlite3_bind_text(s, 10, uid, -1, SQLITE_TRANSIENT);
    if (sqlite3_step(s) != SQLITE_DONE)
        LOG_I("library", "fail-row %s: %s\n", path, sqlite3_errmsg(sqlite3_db_handle(s)));
    sqlite3_reset(s);
    sqlite3_clear_bindings(s);
    sd->batch++;
}


static void rebuild_playlists(sqlite3 *db, const ScanList *m3u,
                              const int *root_ok, const int *root_failed) {
    if (!db || __atomic_load_n(&g_lib.stop, __ATOMIC_ACQUIRE)) return;
    if (db_exec(db, "BEGIN IMMEDIATE") != 0) return;

    int ok = 1;
    for (int i = 0; i < ROOT_COUNT; i++) {
        if (!root_ok[i] || root_failed[i]) continue;
        sqlite3_stmt *d = NULL;
        if (sqlite3_prepare_v2(db, "DELETE FROM playlists WHERE root_id=?",
                               -1, &d, NULL) != SQLITE_OK) {
            ok = 0;
            break;
        }
        sqlite3_bind_int(d, 1, g_lib.roots[i].id);
        sqlite3_step(d);
        sqlite3_finalize(d);
    }

    int rebuilt = 0;
    for (int i = 0; ok && i < m3u->n; i++) {
        int root = m3u->items[i].root;
        if (!root_ok[root] || root_failed[root]) continue;
        if (playlist_db_replace(db, m3u->items[i].path,
                                g_lib.roots[root].id) != 0) {
            LOG_I("library", "playlist index failed: %s\n",
                    m3u->items[i].path);
            ok = 0;
        } else {
            rebuilt++;
        }
    }
    if (ok && db_exec(db, "COMMIT") == 0) {
        LOG_I("library", "playlist index rebuilt: %d files\n", rebuilt);
    } else {
        db_exec(db, "ROLLBACK");
    }
}

void *scanner_thread(void *arg) {
    (void)arg;
#if !defined(__EMSCRIPTEN__)
    setpriority(PRIO_PROCESS, 0, 10);
#endif

    sqlite3 *db = NULL;
    int db_ok = 0;
    if (g_lib.db) {
        char db_path[512];
        const char *fn = sqlite3_db_filename(g_lib.db, "main");
        if (fn && fn[0]) {
            snprintf(db_path, sizeof(db_path), "%s", fn);
            if (db_open(db_path, &db) == 0) {
                db_create_schema(db, NULL);
                db_ok = 1;
            }
        }
    }

    int64_t started = realtime_ms();
    int scan_id = (int)(started & 0x7fffffff);
    if (scan_id <= 0) scan_id = 1;
    if (db_ok) {
        sqlite3_stmt *st = NULL;
        if (sqlite3_prepare_v2(db,
            "UPDATE scan_state SET scan_id=?, running=1, started_ms=?,"
            " finished_ms=NULL, total=0, scanned=0, added=0, updated=0,"
            " removed=0, last_error=NULL WHERE id=1", -1, &st, NULL) == SQLITE_OK) {
            sqlite3_bind_int(st, 1, scan_id);
            sqlite3_bind_int64(st, 2, started);
            sqlite3_step(st);
            sqlite3_finalize(st);
        }
    }

    ScanList list = { 0 };
    ScanList m3u = { 0 };
    int root_ok[ROOT_COUNT] = { 0 };
    int root_failed[ROOT_COUNT] = { 0 };
    for (int i = 0; i < ROOT_COUNT; i++) {
        if (i == 0 && web_media_has_remote()) {
            /* Remote manifest owns /contents/Music; keep its indexed tracks
             * intact and only scan local mounts (e.g. browser SD folder). */
            g_lib.roots[i].present = 1;
            root_ok[i] = 0;
            continue;
        }
        g_lib.roots[i].present = access(g_lib.roots[i].path, R_OK) == 0;
        root_ok[i] = g_lib.roots[i].present;
        if (g_lib.roots[i].present) {
            int before = list.n;
            int errors_before = list.errors;
            scan_dir(g_lib.roots[i].path, i, 0, &list, &m3u);
            /* A root is only safe to prune when every subdirectory, stat and
             * allocation succeeded.  Otherwise "not seen" means "not
             * traversed" and deleting it loses the cache. */
            root_ok[i] = (list.errors == errors_before);
            LOG_I("library", "root %s: %d files (%d errors)\n",
                    g_lib.roots[i].path, list.n - before,
                    list.errors - errors_before);
        } else {
            LOG_I("library", "root %s: not mounted\n", g_lib.roots[i].path);
        }
        if (db_ok) {
            sqlite3_stmt *st = NULL;
            if (sqlite3_prepare_v2(db, "UPDATE roots SET present=? WHERE id=?",
                                   -1, &st, NULL) == SQLITE_OK) {
                sqlite3_bind_int(st, 1, g_lib.roots[i].present);
                sqlite3_bind_int(st, 2, g_lib.roots[i].id);
                sqlite3_step(st);
                sqlite3_finalize(st);
            }
        }
    }

    __atomic_store_n(&g_lib.scan_total, list.n, __ATOMIC_RELEASE);
    __atomic_store_n(&g_lib.scan_done, 0, __ATOMIC_RELEASE);
    LOG_I("library", "scan start id=%d files=%d\n", scan_id, list.n);

    ScanDb sd;
    if (scan_db_prepare(db_ok ? db : NULL, &sd) != 0) {
        scan_db_finalize(&sd);
        if (db) { sqlite3_close(db); db = NULL; }
        db_ok = 0;
    }

    int added = 0, updated = 0, failed = 0, skipped = 0;
    for (int i = 0; i < list.n; i++) {
        if (__atomic_load_n(&g_lib.stop, __ATOMIC_ACQUIRE)) break;
        const ScanItem *it = &list.items[i];
        struct stat st;
        if (stat(it->path, &st) != 0) {
            root_failed[it->root] = 1;
            __atomic_add_fetch(&g_lib.scan_done, 1, __ATOMIC_RELEASE);
            continue;
        }
        int root_id = g_lib.roots[it->root].id;
        char rel[512];
        path_relative(g_lib.roots[it->root].path, it->path, rel, sizeof(rel));

        int need_probe = 1;
        int old_id = 0;
        if (db_ok) {
            sqlite3_bind_text(sd.lookup, 1, it->path, -1, SQLITE_TRANSIENT);
            if (sqlite3_step(sd.lookup) == SQLITE_ROW) {
                old_id = sqlite3_column_int(sd.lookup, 0);
                int state = sqlite3_column_int(sd.lookup, 1);
                sqlite3_int64 size = sqlite3_column_int64(sd.lookup, 2);
                sqlite3_int64 mtime = sqlite3_column_int64(sd.lookup, 3);
                int metadata_version = sqlite3_column_int(sd.lookup, 4);
                if ((state == 1 || state == 2) && metadata_version >= 2 &&
                    size == (sqlite3_int64)st.st_size &&
                    mtime == stat_mtime_ns(&st)) {
                    need_probe = 0;
                }
            }
            sqlite3_reset(sd.lookup);
            sqlite3_clear_bindings(sd.lookup);
            if (!need_probe) {
                if (sd.seen) {
                    /* Same bounded transaction as the probe path.  Without
                     * this, a warm scan of 1000 unchanged tracks issued 1000
                     * autocommits and fsynced the DB per row. */
                    scan_db_begin(&sd);
                    sqlite3_bind_int(sd.seen, 1, scan_id);
                    sqlite3_bind_int(sd.seen, 2, it->ignored ? 1 : 0);
                    sqlite3_bind_int(sd.seen, 3, old_id);
                    sqlite3_step(sd.seen);
                    sqlite3_reset(sd.seen);
                    sqlite3_clear_bindings(sd.seen);
                    sd.batch++;
                    if (sd.batch >= SCAN_BATCH) scan_db_commit(&sd);
                }
                if (old_id && library_find_path(it->path) < 0) {
                    sqlite3_bind_int(sd.fetch, 1, old_id);
                    if (sqlite3_step(sd.fetch) == SQLITE_ROW) {
                        LibraryTrack t;
                        track_from_row(sd.fetch, &t);
                        publish_track(&t);
                    }
                    sqlite3_reset(sd.fetch);
                    sqlite3_clear_bindings(sd.fetch);
                }
                skipped++;
                __atomic_add_fetch(&g_lib.scan_done, 1, __ATOMIC_RELEASE);
                continue;
            }
        }

        MediaInfo mi;
        int ok = media_probe(it->path, &mi) == 0;
        int64_t now = realtime_ms();
        if (db_ok) {
            scan_db_begin(&sd);
            if (ok) scan_db_upsert_ok(&sd, root_id, rel, it->path, &st, &mi,
                                      scan_id, now, it->ignored);
            else scan_db_upsert_fail(&sd, root_id, rel, it->path, &st,
                                     scan_id, now, it->ignored);
            if (sd.batch >= SCAN_BATCH) scan_db_commit(&sd);
        } else if (ok) {
            MediaInfo m2 = mi;
            LibraryTrack t;
            memset(&t, 0, sizeof(t));
            snprintf(t.path, sizeof(t.path), "%s", it->path);
            sibling_cover(it->path, t.cover, sizeof(t.cover));
            snprintf(t.title, sizeof(t.title), "%s", m2.title);
            snprintf(t.artist, sizeof(t.artist), "%s", m2.artist);
            snprintf(t.album, sizeof(t.album), "%s", m2.album);
            snprintf(t.album_artist, sizeof(t.album_artist), "%s", m2.album_artist);
            snprintf(t.codec, sizeof(t.codec), "%s", m2.codec);
            snprintf(t.format, sizeof(t.format), "%s", m2.format);
            t.track_no = m2.track_no;
            t.disc_no = m2.disc_no;
            t.artist_count = m2.artist_count;
            if (t.artist_count < 0) t.artist_count = 0;
            if (t.artist_count > MEDIA_MAX_ARTISTS) t.artist_count = MEDIA_MAX_ARTISTS;
            for (int a = 0; a < t.artist_count; a++)
                snprintf(t.artists[a], MEDIA_ARTIST_LEN, "%s", m2.artists[a]);
            if (!t.title[0]) strip_ext(it->path, t.title, sizeof(t.title));
            if (!t.artist[0]) snprintf(t.artist, sizeof(t.artist), "Unknown Artist");
            if (!t.album[0]) snprintf(t.album, sizeof(t.album), "Unknown Album");
            if (!t.codec[0]) snprintf(t.codec, sizeof(t.codec), "AUDIO");
            if (!t.format[0]) snprintf(t.format, sizeof(t.format), "AUDIO");
            t.duration = m2.duration > 0 ? m2.duration : 0;
            t.file_size = (long long)st.st_size;
            t.sample_rate = m2.rate;
            t.channels = m2.channels;
            t.bit_depth = m2.bit_depth;
            t.ignored = it->ignored;
            publish_track(&t);
        }
        if (ok) {
            if (old_id) updated++;
            else added++;
        } else {
            failed++;
        }
        __atomic_add_fetch(&g_lib.scan_done, 1, __ATOMIC_RELEASE);
        usleep(SCAN_SLEEP_US);
        if (((i + 1) % 50) == 0)
            LOG_I("library", "progress %d/%d\n", i + 1, list.n);
    }

    if (db_ok) {
        scan_db_commit(&sd);
        int removed = 0;
        if (!__atomic_load_n(&g_lib.stop, __ATOMIC_ACQUIRE)) {
            for (int i = 0; i < ROOT_COUNT; i++) {
                if (!root_ok[i] || root_failed[i]) continue;
                if (access(g_lib.roots[i].path, R_OK) != 0) continue;
                sqlite3_stmt *st = NULL;
                if (sqlite3_prepare_v2(db,
                    "DELETE FROM tracks WHERE root_id=? AND last_seen_scan!=?",
                    -1, &st, NULL) == SQLITE_OK) {
                    sqlite3_bind_int(st, 1, g_lib.roots[i].id);
                    sqlite3_bind_int(st, 2, scan_id);
                    sqlite3_step(st);
                    removed += sqlite3_changes(db);
                    sqlite3_finalize(st);
                }
            }
        }
        rebuild_playlists(db, &m3u, root_ok, root_failed);
        sqlite3_stmt *st = NULL;
        if (sqlite3_prepare_v2(db,
            "UPDATE scan_state SET running=0, finished_ms=?, total=?, scanned=?,"
            " added=?, updated=?, removed=? WHERE id=1", -1, &st, NULL) == SQLITE_OK) {
            sqlite3_bind_int64(st, 1, realtime_ms());
            sqlite3_bind_int(st, 2, list.n);
            sqlite3_bind_int(st, 3, __atomic_load_n(&g_lib.scan_done, __ATOMIC_ACQUIRE));
            sqlite3_bind_int(st, 4, added);
            sqlite3_bind_int(st, 5, updated);
            sqlite3_bind_int(st, 6, removed);
            sqlite3_step(st);
            sqlite3_finalize(st);
        }
        scan_db_finalize(&sd);
        sqlite3_close(db);
    } else {
        scan_db_finalize(&sd);
    }

    LOG_I("library", "scan done id=%d done=%d/%d added=%d updated=%d failed=%d skipped=%d snapshot=%d elapsed=%lldms\n",
            scan_id, __atomic_load_n(&g_lib.scan_done, __ATOMIC_ACQUIRE), list.n,
            added, updated, failed, skipped, library_count(),
            (long long)(realtime_ms() - started));

    free(list.items);
    free(m3u.items);
    __atomic_store_n(&g_lib.scan_finished, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&g_lib.scanning, 0, __ATOMIC_RELEASE);
    return NULL;
}

/* ------------------------------------------------------------------ */
