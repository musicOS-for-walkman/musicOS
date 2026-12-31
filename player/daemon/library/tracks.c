/* library/tracks.c - the in-memory track rows and their pooled strings. */
#include "daemon/library/internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int library_cover_of(const char *path, char *out, size_t cap) {
    snapshot_lock();
    const LibraryTrack *t = library_get(library_find_path(path));
    snprintf(out, cap, "%s", t ? t->cover : "");
    snapshot_unlock();
    return out[0] != 0;
}

/* Empty the snapshot; the caller holds the snapshot lock.  Only the rows in use
 * are cleared: touching the whole array would commit every page of its (mostly
 * empty) upper bound. */
void clear_tracks(void) {
    int n = library_count();
    __atomic_store_n(&g_lib.count, 0, __ATOMIC_RELEASE);
    if (n > 0) memset(g_lib.tracks, 0, (size_t)n * sizeof(g_lib.tracks[0]));
    strpool_free(g_lib.pool);
    g_lib.pool = strpool_new();
}

/* Paths, uids and titles are nearly unique; the rest repeats per album. */
void track_store(LibraryTrack *t, const LibraryRow *row) {
    StrPool *p = g_lib.pool;
    memset(t, 0, sizeof(*t));
    t->id = row->id;
    t->uid = strpool_add(p, row->uid);
    t->path = strpool_add(p, row->path);
    t->title = strpool_add(p, row->title);
    t->cover = strpool_intern(p, row->cover);
    t->album = strpool_intern(p, row->album);
    t->artist = strpool_intern(p, row->artist);
    t->album_artist = strpool_intern(p, row->album_artist);
    t->codec = strpool_intern(p, row->codec);
    t->format = strpool_intern(p, row->format);
    t->file_size = row->file_size;
    t->duration = row->duration;
    t->sample_rate = row->sample_rate;
    t->channels = row->channels;
    t->bit_depth = row->bit_depth;
    t->track_no = row->track_no;
    t->disc_no = row->disc_no;
    t->ignored = row->ignored;
    if (row->artist_count > 0) {
        size_t n = (size_t)row->artist_count;
        t->artists = strpool_alloc(p, n * sizeof(t->artists[0]));
        t->artist_ids = strpool_alloc(p, n * sizeof(t->artist_ids[0]));
        if (!t->artists || !t->artist_ids) return;
        for (size_t i = 0; i < n; i++) {
            t->artists[i] = strpool_intern(p, row->artists[i]);
            t->artist_ids[i] = row->artist_ids[i];
        }
        t->artist_count = row->artist_count;
    }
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

static void set_track_artists(LibraryTrack *t, const char *const *names,
                              const int *ids, int count) {
    if (!t || count <= 0) return;
    const char **an = strpool_alloc(g_lib.pool, (size_t)count * sizeof(*an));
    int *ai = strpool_alloc(g_lib.pool, (size_t)count * sizeof(*ai));
    if (!an || !ai) return;
    memcpy(an, names, (size_t)count * sizeof(*an));
    memcpy(ai, ids, (size_t)count * sizeof(*ai));
    t->artists = an;
    t->artist_ids = ai;
    t->artist_count = count;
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
        const char *names[MEDIA_MAX_ARTISTS];
        int ids[MEDIA_MAX_ARTISTS];
        int count = 0, current = 0;
        LibraryTrack *t = NULL;
        while (sqlite3_step(st) == SQLITE_ROW) {
            int id = sqlite3_column_int(st, 0);
            if (!t || id != current) {
                set_track_artists(t, names, ids, count);
                count = 0;
                current = id;
                IdIndexEntry key = { id, 0 };
                IdIndexEntry *hit = bsearch(&key, map, (size_t)n, sizeof(*map),
                                            id_index_cmp);
                t = hit ? &g_lib.tracks[hit->index] : NULL;
            }
            if (!t || count >= MEDIA_MAX_ARTISTS) continue;
            int aid = sqlite3_column_int(st, 1);
            const unsigned char *raw = sqlite3_column_text(st, 2);
            if (!raw || !raw[0]) continue;
            char name[MEDIA_ARTIST_LEN];
            snprintf(name, sizeof(name), "%s", (const char *)raw);
            int dup = 0;
            for (int k = 0; k < count; k++) {
                /* Keep same-name/different-MBID artists separate; fall back
                 * to name equality only for rows with no id. */
                if (aid > 0 ? ids[k] == aid
                            : ids[k] == 0 && !strcmp(names[k], name)) {
                    dup = 1;
                    break;
                }
            }
            if (dup) continue;
            names[count] = strpool_intern(g_lib.pool, name);
            ids[count++] = aid;
        }
        set_track_artists(t, names, ids, count);
        sqlite3_finalize(st);
    }
    free(map);
}
