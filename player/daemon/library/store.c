/* library_store.c - everything in the library that touches SQL.
 *
 * Schema creation and upgrades, the roots table, row -> LibraryTrack mapping
 * and loading the UI snapshot.  See library_internal.h for the state this
 * shares with the scanner and the query side.
 */
#include "daemon/library/internal.h"
#include "shared/log.h"
#include "shared/pathcfg.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

/* ------------------------------------------------------------------ */
/* database                                                            */
/* ------------------------------------------------------------------ */

int db_exec(sqlite3 *db, const char *sql) {
    if (!db) return -1;
    char *err = NULL;
    int rc = sqlite3_exec(db, sql, NULL, NULL, &err);
    if (rc != SQLITE_OK) {
        LOG_I("library", "sql error: %s\n", err ? err : sqlite3_errmsg(db));
        sqlite3_free(err);
    }
    return rc == SQLITE_OK ? 0 : -1;
}

int db_open(const char *path, sqlite3 **out) {
    sqlite3 *db = NULL;
    int rc = sqlite3_open(path, &db);
    if (rc != SQLITE_OK) {
        LOG_I("library", "open %s: %s\n", path,
                db ? sqlite3_errmsg(db) : "out of memory");
        if (db) sqlite3_close(db);
        return -1;
    }
    sqlite3_busy_timeout(db, DB_TIMEOUT_MS);
    db_exec(db, "PRAGMA journal_mode=WAL;");
    db_exec(db, "PRAGMA synchronous=NORMAL;");
    db_exec(db, "PRAGMA foreign_keys=ON;");
    *out = db;
    return 0;
}

int db_has_column(sqlite3 *db, const char *table, const char *column) {
    char sql[128];
    snprintf(sql, sizeof(sql), "PRAGMA table_info(%s)", table);
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK) return 0;
    int found = 0;
    while (sqlite3_step(st) == SQLITE_ROW) {
        const unsigned char *name = sqlite3_column_text(st, 1);
        if (name && !strcmp((const char *)name, column)) { found = 1; break; }
    }
    sqlite3_finalize(st);
    return found;
}

int db_add_column(sqlite3 *db, const char *table, const char *column,
                         const char *decl) {
    if (db_has_column(db, table, column)) return 0;
    char sql[256];
    snprintf(sql, sizeof(sql), "ALTER TABLE %s ADD COLUMN %s %s",
             table, column, decl);
    return db_exec(db, sql);
}

int db_create_schema(sqlite3 *db, int *upgraded) {
    if (upgraded) *upgraded = 0;

    if (db_exec(db,
        "CREATE TABLE IF NOT EXISTS roots ("
        " id INTEGER PRIMARY KEY,"
        " path TEXT NOT NULL UNIQUE,"
        " kind TEXT NOT NULL,"
        " present INTEGER NOT NULL DEFAULT 0,"
        " last_scan_ms INTEGER"
        ");"
        "CREATE TABLE IF NOT EXISTS tracks ("
        " id INTEGER PRIMARY KEY,"
        " root_id INTEGER NOT NULL,"
        " rel_path TEXT NOT NULL,"
        " path TEXT NOT NULL UNIQUE,"
        " uid TEXT,"
        " file_size INTEGER NOT NULL DEFAULT 0,"
        " mtime_ns INTEGER NOT NULL DEFAULT 0,"
        " title TEXT,"
        " artist TEXT,"
        " album TEXT,"
        " album_artist TEXT,"
        " track_no INTEGER,"
        " disc_no INTEGER,"
        " ignored INTEGER NOT NULL DEFAULT 0,"
        " duration_ms INTEGER,"
        " sample_rate INTEGER,"
        " channels INTEGER,"
        " bit_depth INTEGER,"
        " codec TEXT,"
        " format TEXT,"
        " cover_path TEXT,"
        " has_embedded_cover INTEGER NOT NULL DEFAULT 0,"
        " metadata_state INTEGER NOT NULL DEFAULT 0,"
        " metadata_version INTEGER NOT NULL DEFAULT 0,"
        " last_seen_scan INTEGER NOT NULL DEFAULT 0,"
        " present INTEGER NOT NULL DEFAULT 1,"
        " added_ms INTEGER NOT NULL DEFAULT 0,"
        " updated_ms INTEGER NOT NULL DEFAULT 0"
        ");"
        "CREATE INDEX IF NOT EXISTS tracks_root_rel ON tracks(root_id, rel_path);"
        "CREATE INDEX IF NOT EXISTS tracks_album ON tracks(album, disc_no, track_no);"
        "CREATE INDEX IF NOT EXISTS tracks_artist ON tracks(artist);"
        "CREATE INDEX IF NOT EXISTS tracks_state ON tracks(metadata_state);"
        "CREATE TABLE IF NOT EXISTS playlists ("
        " id INTEGER PRIMARY KEY,"
        " root_id INTEGER NOT NULL REFERENCES roots(id) ON DELETE CASCADE,"
        " path TEXT NOT NULL UNIQUE,"
        " name TEXT NOT NULL,"
        " track_count INTEGER NOT NULL DEFAULT 0,"
        " mtime_ns INTEGER NOT NULL DEFAULT 0,"
        " updated_ms INTEGER NOT NULL DEFAULT 0"
        ");"
        "CREATE INDEX IF NOT EXISTS playlists_name ON playlists(name, path);"
        "CREATE INDEX IF NOT EXISTS playlists_root ON playlists(root_id);"
        "CREATE TABLE IF NOT EXISTS playlist_tracks ("
        " playlist_id INTEGER NOT NULL REFERENCES playlists(id) ON DELETE CASCADE,"
        " pos INTEGER NOT NULL,"
        " track_id INTEGER NOT NULL REFERENCES tracks(id) ON DELETE CASCADE,"
        " PRIMARY KEY(playlist_id, pos)"
        ");"
        "CREATE INDEX IF NOT EXISTS playlist_tracks_track"
        " ON playlist_tracks(track_id);"
        "CREATE TABLE IF NOT EXISTS scan_state ("
        " id INTEGER PRIMARY KEY CHECK (id = 1),"
        " scan_id INTEGER NOT NULL DEFAULT 0,"
        " running INTEGER NOT NULL DEFAULT 0,"
        " started_ms INTEGER,"
        " finished_ms INTEGER,"
        " total INTEGER NOT NULL DEFAULT 0,"
        " scanned INTEGER NOT NULL DEFAULT 0,"
        " added INTEGER NOT NULL DEFAULT 0,"
        " updated INTEGER NOT NULL DEFAULT 0,"
        " removed INTEGER NOT NULL DEFAULT 0,"
        " last_error TEXT"
        ");"
        "INSERT OR IGNORE INTO scan_state(id) VALUES(1);") != 0)
        return -1;

    /* v1 databases predate multi-artist metadata.  ALTER is cheap and keeps
     * the cached snapshot usable while the re-probe scan runs. */
    if (db_add_column(db, "tracks", "metadata_version",
                      "INTEGER NOT NULL DEFAULT 0") != 0)
        return -1;
    if (db_add_column(db, "tracks", "album_artist", "TEXT") != 0) return -1;
    if (db_add_column(db, "tracks", "track_no", "INTEGER") != 0) return -1;
    if (db_add_column(db, "tracks", "disc_no", "INTEGER") != 0) return -1;
    int had_ignored = db_has_column(db, "tracks", "ignored");
    if (db_add_column(db, "tracks", "uid", "TEXT") != 0) return -1;
    if (db_add_column(db, "tracks", "ignored", "INTEGER NOT NULL DEFAULT 0") != 0)
        return -1;
    if (!had_ignored && upgraded) *upgraded = 1;

    if (db_exec(db,
        "CREATE TABLE IF NOT EXISTS artists ("
        " id INTEGER PRIMARY KEY,"
        " name TEXT NOT NULL,"
        " sort_key TEXT NOT NULL,"
        " mbid TEXT UNIQUE"
        ");"
        "CREATE INDEX IF NOT EXISTS artists_sort ON artists(sort_key);"
        "CREATE TABLE IF NOT EXISTS track_artists ("
        " track_id INTEGER NOT NULL REFERENCES tracks(id) ON DELETE CASCADE,"
        " artist_id INTEGER NOT NULL REFERENCES artists(id),"
        " role INTEGER NOT NULL,"
        " pos INTEGER NOT NULL DEFAULT 0,"
        " PRIMARY KEY(track_id, artist_id, role)"
        ");"
        "CREATE INDEX IF NOT EXISTS track_artists_artist"
        " ON track_artists(artist_id, role);") != 0)
        return -1;

    int version = 0;
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db, "PRAGMA user_version", -1, &st, NULL) == SQLITE_OK &&
        sqlite3_step(st) == SQLITE_ROW)
        version = sqlite3_column_int(st, 0);
    sqlite3_finalize(st);
    if (version < 2) {
    int has_tracks = 0;
    if (sqlite3_prepare_v2(db, "SELECT 1 FROM tracks LIMIT 1", -1, &st, NULL) == SQLITE_OK) {
        has_tracks = sqlite3_step(st) == SQLITE_ROW;
        sqlite3_finalize(st);
    }
    int stale = 0;
    if (sqlite3_prepare_v2(db,
        "SELECT 1 FROM tracks WHERE metadata_state=1 AND metadata_version<2 LIMIT 1",
        -1, &st, NULL) == SQLITE_OK) {
        stale = sqlite3_step(st) == SQLITE_ROW;
        sqlite3_finalize(st);
    }

    /* Re-probe only rows that predate multi-artist metadata.  A pre-v2 player
     * binary can rewrite user_version=1 while opening an already-migrated DB;
     * in that case metadata_version/artists are intact and must not be wiped. */
    if (stale) {
        if (db_exec(db, "UPDATE tracks SET metadata_version=0;"
                        "DELETE FROM track_artists;"
                        "DELETE FROM artists;") != 0)
            return -1;
    }
    if (db_exec(db, "PRAGMA user_version=2;") != 0) return -1;
    if (stale && upgraded) *upgraded = 1;
    LOG_I("library", "schema v2 (%s, tracks=%d)\n",
            stale ? "re-probe queued" : "up to date", has_tracks);
    version = 2;
    }

    if (version < 3) {
        if (db_exec(db, "PRAGMA user_version=3;") != 0) return -1;
        /* v3 adds the m3u index.  Trigger one scan so existing databases get
         * populated without waiting for the user to rebuild the library. */
        if (upgraded) *upgraded = 1;
        LOG_I("library", "schema v3 (m3u index)\n");
    }
    return 0;
}

int load_roots(sqlite3 *db) {
    sqlite3_stmt *ins = NULL, *sel = NULL, *upd = NULL;
    int rc = sqlite3_prepare_v2(db,
        "INSERT OR IGNORE INTO roots(path, kind, present) VALUES(?,?,0)", -1, &ins, NULL);
    if (rc != SQLITE_OK) goto fail;
    rc = sqlite3_prepare_v2(db, "SELECT id FROM roots WHERE path=?", -1, &sel, NULL);
    if (rc != SQLITE_OK) goto fail;
    rc = sqlite3_prepare_v2(db, "UPDATE roots SET present=? WHERE id=?", -1, &upd, NULL);
    if (rc != SQLITE_OK) goto fail;

    for (int i = 0; i < ROOT_COUNT; i++) {
        g_lib.roots[i].present = access(g_lib.roots[i].path, R_OK) == 0;
        sqlite3_bind_text(ins, 1, g_lib.roots[i].path, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(ins, 2, g_lib.roots[i].kind, -1, SQLITE_TRANSIENT);
        sqlite3_step(ins);
        sqlite3_reset(ins);
        sqlite3_clear_bindings(ins);

        sqlite3_bind_text(sel, 1, g_lib.roots[i].path, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(sel) == SQLITE_ROW) {
            g_lib.roots[i].id = sqlite3_column_int(sel, 0);
            sqlite3_bind_int(upd, 1, g_lib.roots[i].present);
            sqlite3_bind_int(upd, 2, g_lib.roots[i].id);
            sqlite3_step(upd);
            sqlite3_reset(upd);
            sqlite3_clear_bindings(upd);
        }
        sqlite3_reset(sel);
        sqlite3_clear_bindings(sel);
    }
    sqlite3_finalize(ins);
    sqlite3_finalize(sel);
    sqlite3_finalize(upd);
    return 0;
fail:
    LOG_I("library", "prepare roots: %s\n", sqlite3_errmsg(db));
    sqlite3_finalize(ins);
    sqlite3_finalize(sel);
    sqlite3_finalize(upd);
    return -1;
}

void track_from_row(sqlite3_stmt *st, LibraryTrack *t) {
    memset(t, 0, sizeof(*t));
    t->id = sqlite3_column_int(st, 0);
    const unsigned char *p;
    p = sqlite3_column_text(st, 1); if (p) snprintf(t->path, sizeof(t->path), "%s", (const char *)p);
    p = sqlite3_column_text(st, 2); if (p) snprintf(t->cover, sizeof(t->cover), "%s", (const char *)p);
    p = sqlite3_column_text(st, 3); if (p) snprintf(t->title, sizeof(t->title), "%s", (const char *)p);
    p = sqlite3_column_text(st, 4); if (p) snprintf(t->artist, sizeof(t->artist), "%s", (const char *)p);
    p = sqlite3_column_text(st, 5); if (p) snprintf(t->album, sizeof(t->album), "%s", (const char *)p);
    p = sqlite3_column_text(st, 6); if (p) snprintf(t->album_artist, sizeof(t->album_artist), "%s", (const char *)p);
    t->track_no = sqlite3_column_int(st, 7);
    t->disc_no = sqlite3_column_int(st, 8);
    p = sqlite3_column_text(st, 9); if (p) snprintf(t->codec, sizeof(t->codec), "%s", (const char *)p);
    p = sqlite3_column_text(st, 10); if (p) snprintf(t->format, sizeof(t->format), "%s", (const char *)p);
    int ms = sqlite3_column_int(st, 11);
    t->duration = (ms + 500) / 1000;
    t->sample_rate = sqlite3_column_int(st, 12);
    t->channels = sqlite3_column_int(st, 13);
    t->bit_depth = sqlite3_column_int(st, 14);
    t->file_size = sqlite3_column_int64(st, 15);
    t->ignored = sqlite3_column_int(st, 16) ? 1 : 0;
    p = sqlite3_column_text(st, 17);
    if (p) snprintf(t->uid, sizeof(t->uid), "%s", (const char *)p);
    /* Rows written before the uid column existed: derive a stable fallback
     * from path+size until the next scan stores the inode-aware uid. */
    if (!t->uid[0])
        library_uid(t->path, 0, 0, (unsigned long long)t->file_size, 0,
                    t->uid, sizeof(t->uid));
}

typedef struct {
    int id;
    int index;
} IdIndexEntry;

int id_index_cmp(const void *a, const void *b) {
    const IdIndexEntry *x = (const IdIndexEntry *)a;
    const IdIndexEntry *y = (const IdIndexEntry *)b;
    return (x->id > y->id) - (x->id < y->id);
}

/* Fill role-0 artist names for the snapshot.  The join is ordered so a track's
 * names stay in ARTISTS order; the id->snapshot map avoids a query per row. */
void load_track_artists(sqlite3 *db, int n) {
    if (!db || n <= 0) return;
    IdIndexEntry *map = malloc((size_t)n * sizeof(*map));
    if (!map) return;
    for (int i = 0; i < n; i++) {
        map[i].id = g_lib.tracks[i].id;
        map[i].index = i;
    }
    qsort(map, (size_t)n, sizeof(*map), id_index_cmp);

    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db,
        "SELECT ta.track_id, a.id, a.name"
        " FROM track_artists ta JOIN artists a ON a.id=ta.artist_id"
        " WHERE ta.role=0 ORDER BY ta.track_id, ta.pos", -1, &st, NULL) == SQLITE_OK) {
        while (sqlite3_step(st) == SQLITE_ROW) {
            int id = sqlite3_column_int(st, 0);
            IdIndexEntry key = { id, 0 };
            IdIndexEntry *hit = bsearch(&key, map, (size_t)n, sizeof(*map), id_index_cmp);
            if (!hit) continue;
            LibraryTrack *t = &g_lib.tracks[hit->index];
            if (t->artist_count >= MEDIA_MAX_ARTISTS) continue;
            int aid = sqlite3_column_int(st, 1);
            const unsigned char *name = sqlite3_column_text(st, 2);
            if (!name || !name[0]) continue;
            int dup = 0;
            for (int k = 0; k < t->artist_count; k++) {
                /* Keep same-name/different-MBID artists separate; fall back
                 * to name equality only for rows with no id. */
                if (aid > 0 ? t->artist_ids[k] == aid
                            : t->artist_ids[k] == 0 &&
                              !strcmp(t->artists[k], (const char *)name)) {
                    dup = 1;
                    break;
                }
            }
            if (dup) continue;
            snprintf(t->artists[t->artist_count], MEDIA_ARTIST_LEN, "%s",
                     (const char *)name);
            t->artist_ids[t->artist_count] = aid;
            t->artist_count++;
        }
        sqlite3_finalize(st);
    }
    free(map);
}

int load_snapshot(sqlite3 *db) {
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(db,
        "SELECT t.id, t.path, t.cover_path, t.title, t.artist, t.album,"
        " t.album_artist, t.track_no, t.disc_no, t.codec, t.format, t.duration_ms,"
        " t.sample_rate, t.channels, t.bit_depth, t.file_size, t.ignored,"
        " t.uid"
        " FROM tracks t JOIN roots r ON t.root_id=r.id"
        " WHERE t.metadata_state=1 AND r.present=1 ORDER BY t.path LIMIT ?", -1, &st, NULL);
    if (rc != SQLITE_OK) {
        LOG_I("library", "snapshot query: %s\n", sqlite3_errmsg(db));
        return 0;
    }
    sqlite3_bind_int(st, 1, LIBRARY_MAX_TRACKS);
    int n = 0;
    while (sqlite3_step(st) == SQLITE_ROW && n < LIBRARY_MAX_TRACKS) {
        track_from_row(st, &g_lib.tracks[n]);
        n++;
    }
    sqlite3_finalize(st);
    load_track_artists(db, n);
    __atomic_store_n(&g_lib.count, n, __ATOMIC_RELEASE);
    g_lib.sorted = 1;
    g_lib.generation++;
    g_lib.index_generation = 0;
    return n;
}

/* ------------------------------------------------------------------ */

/* ------------------------------------------------------------------ */
/* m3u playlist index                                                  */
/* ------------------------------------------------------------------ */

static void playlist_trim(char *s) {
    if (!s) return;
    char *p = s;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (p != s) memmove(s, p, strlen(p) + 1);
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' ||
                     s[n - 1] == '\r' || s[n - 1] == '\n'))
        s[--n] = 0;
}

static void playlist_basename(const char *path, char *out, size_t cap) {
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    snprintf(out, cap, "%s", base);
    char *dot = strrchr(out, '.');
    if (dot && !strcasecmp(dot, ".m3u")) *dot = 0;
}

int playlist_root_id(const char *path) {
    if (!path) return -1;
    for (int i = 0; i < ROOT_COUNT; i++) {
        const char *root = g_lib.roots[i].path;
        if (!root) continue;
        size_t n = strlen(root);
        if (!strncmp(path, root, n) && path[n] == '/')
            return g_lib.roots[i].id;
    }
    return -1;
}

int playlist_db_forget(sqlite3 *db, const char *path) {
    if (!db || !path || !path[0]) return -1;
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db, "DELETE FROM playlists WHERE path=?",
                           -1, &st, NULL) != SQLITE_OK)
        return -1;
    sqlite3_bind_text(st, 1, path, -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(st) == SQLITE_DONE ? 0 : -1;
    sqlite3_finalize(st);
    return rc;
}

/* Replace one playlist row and its ordered track ids.  The caller owns the
 * transaction so a scan rebuild is one fsync, not one per m3u. */
int playlist_db_replace(sqlite3 *db, const char *path, int root_id) {
    if (!db || !path || !path[0] || root_id < 0) return -1;

    struct stat st;
    if (stat(path, &st) != 0) return -1;
    FILE *f = fopen(path, "re");
    if (!f) return -1;

    int *ids = malloc((size_t)LIBRARY_MAX_TRACKS * sizeof(*ids));
    if (!ids) { fclose(f); return -1; }
    int n = 0;

    char base[PATH_MAX];
    snprintf(base, sizeof(base), "%s", path);
    char *slash = strrchr(base, '/');
    if (slash) *slash = 0;
    else base[0] = 0;

    sqlite3_stmt *sel = NULL;
    if (sqlite3_prepare_v2(db,
        "SELECT id FROM tracks WHERE path=? AND metadata_state=1 AND present=1",
        -1, &sel, NULL) != SQLITE_OK) {
        free(ids);
        fclose(f);
        return -1;
    }

    char line[2048];
    int first = 1;
    while (fgets(line, sizeof(line), f)) {
        if (first) {
            first = 0;
            if ((unsigned char)line[0] == 0xef && (unsigned char)line[1] == 0xbb &&
                (unsigned char)line[2] == 0xbf)
                memmove(line, line + 3, strlen(line + 3) + 1);
        }
        playlist_trim(line);
        if (!line[0] || line[0] == '#') continue;
        for (char *p = line; *p; p++) if (*p == '\\') *p = '/';
        if (strstr(line, "://")) continue;

        char candidate[PATH_MAX];
        if (line[0] == '/')
            snprintf(candidate, sizeof(candidate), "%.*s",
                     (int)sizeof(candidate) - 1, line);
        else if (base[0])
            snprintf(candidate, sizeof(candidate), "%.*s/%.*s",
                     (int)sizeof(candidate) / 2 - 1, base,
                     (int)sizeof(candidate) / 2 - 1, line);
        else
            snprintf(candidate, sizeof(candidate), "%.*s",
                     (int)sizeof(candidate) - 1, line);

        char resolved[PATH_MAX];
        const char *use = realpath(candidate, resolved) ? resolved : candidate;
        int track_id = -1;
        sqlite3_bind_text(sel, 1, use, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(sel) == SQLITE_ROW) track_id = sqlite3_column_int(sel, 0);
        sqlite3_reset(sel);
        sqlite3_clear_bindings(sel);
        if (track_id < 0 && strcmp(use, candidate) != 0) {
            sqlite3_bind_text(sel, 1, candidate, -1, SQLITE_TRANSIENT);
            if (sqlite3_step(sel) == SQLITE_ROW) track_id = sqlite3_column_int(sel, 0);
            sqlite3_reset(sel);
            sqlite3_clear_bindings(sel);
        }
        if (track_id < 0) continue;

        int dup = 0;
        for (int i = 0; i < n; i++)
            if (ids[i] == track_id) { dup = 1; break; }
        if (!dup && n < LIBRARY_MAX_TRACKS) ids[n++] = track_id;
    }
    sqlite3_finalize(sel);
    fclose(f);

    char name[128];
    playlist_basename(path, name, sizeof(name));
    if (!name[0]) snprintf(name, sizeof(name), "playlist");

    int ok = 0;
    sqlite3_stmt *del = NULL, *ins = NULL, *entry = NULL, *upd = NULL;
    if (sqlite3_prepare_v2(db, "DELETE FROM playlists WHERE path=?",
                           -1, &del, NULL) == SQLITE_OK &&
        sqlite3_prepare_v2(db,
            "INSERT INTO playlists(root_id,path,name,track_count,mtime_ns,updated_ms)"
            " VALUES(?,?,?,?,?,?)", -1, &ins, NULL) == SQLITE_OK &&
        sqlite3_prepare_v2(db,
            "INSERT INTO playlist_tracks(playlist_id,pos,track_id) VALUES(?,?,?)",
            -1, &entry, NULL) == SQLITE_OK &&
        sqlite3_prepare_v2(db,
            "UPDATE playlists SET track_count=? WHERE id=?",
            -1, &upd, NULL) == SQLITE_OK) {
        sqlite3_bind_text(del, 1, path, -1, SQLITE_TRANSIENT);
        sqlite3_step(del);

        sqlite3_bind_int(ins, 1, root_id);
        sqlite3_bind_text(ins, 2, path, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(ins, 3, name, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(ins, 4, n);
        sqlite3_bind_int64(ins, 5, stat_mtime_ns(&st));
        sqlite3_bind_int64(ins, 6, realtime_ms());
        if (sqlite3_step(ins) == SQLITE_DONE) {
            sqlite3_int64 pid = sqlite3_last_insert_rowid(db);
            int wrote = 1;
            for (int i = 0; i < n; i++) {
                sqlite3_bind_int(entry, 1, (int)pid);
                sqlite3_bind_int(entry, 2, i);
                sqlite3_bind_int(entry, 3, ids[i]);
                if (sqlite3_step(entry) != SQLITE_DONE) wrote = 0;
                sqlite3_reset(entry);
                sqlite3_clear_bindings(entry);
                if (!wrote) break;
            }
            if (wrote) {
                sqlite3_bind_int(upd, 1, n);
                sqlite3_bind_int64(upd, 2, pid);
                sqlite3_step(upd);
                ok = 1;
            }
        }
    }
    sqlite3_finalize(del);
    sqlite3_finalize(ins);
    sqlite3_finalize(entry);
    sqlite3_finalize(upd);
    free(ids);
    return ok ? 0 : -1;
}

int library_playlist_refresh(const char *path) {
    if (!g_lib.db || !path || !path[0]) return -1;
    /* A deleted .m3u must not leave a ghost row: the UI unlink()s the file and
     * asks for a refresh (ADR-0100 Phase 3c).  Only a true ENOENT forgets the
     * row; a transient read error keeps it. */
    struct stat gone;
    if (stat(path, &gone) != 0 && errno == ENOENT) {
        int rc = playlist_db_forget(g_lib.db, path);
        if (rc == 0) LOG_I("library", "playlist %s gone, row forgotten\n", path);
        return rc == 0 ? 0 : -1;
    }
    int root_id = playlist_root_id(path);
    if (root_id < 0) return -1;
    if (db_exec(g_lib.db, "BEGIN IMMEDIATE") != 0) return -1;
    int rc = playlist_db_replace(g_lib.db, path, root_id);
    if (rc != 0 || db_exec(g_lib.db, "COMMIT") != 0) {
        db_exec(g_lib.db, "ROLLBACK");
        return -1;
    }
    LOG_I("library", "playlist refresh %s\n", path);
    return 0;
}

int library_playlist_forget(const char *path) {
    if (!g_lib.db || !path || !path[0]) return -1;
    int rc = playlist_db_forget(g_lib.db, path);
    if (rc == 0) LOG_I("library", "playlist forget %s\n", path);
    return rc;
}

int library_playlist_count(void) {
    if (!g_lib.db) return 0;
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(g_lib.db,
        "SELECT COUNT(*) FROM playlists p JOIN roots r ON r.id=p.root_id"
        " WHERE r.present=1", -1, &st, NULL) != SQLITE_OK)
        return 0;
    int n = 0;
    if (sqlite3_step(st) == SQLITE_ROW) n = sqlite3_column_int(st, 0);
    sqlite3_finalize(st);
    return n;
}

int library_playlist_get(int idx, LibraryPlaylist *out) {
    if (!g_lib.db || !out || idx < 0) return -1;
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(g_lib.db,
        "SELECT p.id, p.path, p.name,"
        " (SELECT COUNT(*) FROM playlist_tracks pt WHERE pt.playlist_id=p.id)"
        " FROM playlists p JOIN roots r ON r.id=p.root_id"
        " WHERE r.present=1"
        " ORDER BY p.name COLLATE NOCASE, p.path LIMIT 1 OFFSET ?",
        -1, &st, NULL) != SQLITE_OK)
        return -1;
    sqlite3_bind_int(st, 1, idx);
    int rc = -1;
    if (sqlite3_step(st) == SQLITE_ROW) {
        memset(out, 0, sizeof(*out));
        out->id = sqlite3_column_int(st, 0);
        const unsigned char *p = sqlite3_column_text(st, 1);
        if (p) snprintf(out->path, sizeof(out->path), "%s", (const char *)p);
        p = sqlite3_column_text(st, 2);
        if (p) snprintf(out->name, sizeof(out->name), "%s", (const char *)p);
        out->track_count = sqlite3_column_int(st, 3);
        rc = 0;
    }
    sqlite3_finalize(st);
    return rc;
}

int library_playlist_track_ids(const char *path, int *out, int cap) {
    if (!g_lib.db || !path || !out || cap <= 0) return -1;
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(g_lib.db,
        "SELECT p.id FROM playlists p JOIN roots r ON r.id=p.root_id"
        " WHERE p.path=? AND r.present=1", -1, &st, NULL) != SQLITE_OK)
        return -1;
    sqlite3_bind_text(st, 1, path, -1, SQLITE_TRANSIENT);
    int exists = sqlite3_step(st) == SQLITE_ROW;
    sqlite3_finalize(st);
    if (!exists) return -1;

    if (sqlite3_prepare_v2(g_lib.db,
        "SELECT pt.track_id FROM playlists p"
        " JOIN playlist_tracks pt ON pt.playlist_id=p.id"
        " JOIN tracks t ON t.id=pt.track_id"
        " WHERE p.path=? AND t.metadata_state=1 AND t.present=1"
        " ORDER BY pt.pos", -1, &st, NULL) != SQLITE_OK)
        return -1;
    sqlite3_bind_text(st, 1, path, -1, SQLITE_TRANSIENT);
    int n = 0;
    while (n < cap && sqlite3_step(st) == SQLITE_ROW)
        out[n++] = sqlite3_column_int(st, 0);
    sqlite3_finalize(st);
    return n;
}
