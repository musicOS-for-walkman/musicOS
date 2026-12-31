/* frontend/src/mf_library.c - library/queue projection (ADR-0100 D4).
 *
 * The replica is published together with the view by mf_sync.c, so these
 * accessors never see a partially paged library.  Everything here is a pure
 * memory read: the rendering loop can call them at 60 Hz.
 */
#include "mf_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

MfLibReplica *mf__replica_new(int capacity, const MfCommitPoint *commit) {
    if (capacity < 0) return NULL;
    if (capacity > MF_MAX_TRACKS) capacity = MF_MAX_TRACKS;
    MfLibReplica *r = calloc(1, sizeof(*r));
    if (!r) return NULL;
    r->capacity = capacity;
    if (capacity > 0) {
        r->tracks = calloc((size_t)capacity, sizeof(*r->tracks));
        r->pool = strpool_new();
        if (!r->tracks || !r->pool) {
            free(r->tracks);
            strpool_free(r->pool);
            free(r);
            return NULL;
        }
    }
    if (commit) r->commit = *commit;
    return r;
}

/* `name` is a pool string, so equal names are equal pointers. */
static void replica_add_artist(MfLibReplica *r, const char *name, int *last) {
    if (!name || !name[0]) return;
    if (*last < r->artist_count && r->artist_keys[*last] == name) {
        r->artists[*last].track_count++;
        return;
    }
    for (int k = 0; k < r->artist_count; k++) {
        if (r->artist_keys[k] == name) {
            r->artists[k].track_count++;
            *last = k;
            return;
        }
    }
    if (r->artist_count >= r->artist_cap) {
        int ncap = r->artist_cap ? r->artist_cap * 2 : 64;
        MfArtistInfo *p = realloc(r->artists, (size_t)ncap * sizeof(*p));
        if (!p) return;
        r->artists = p;
        const char **q = realloc((void *)r->artist_keys,
                                 (size_t)ncap * sizeof(*q));
        if (!q) return;
        r->artist_keys = q;
        r->artist_cap = ncap;
    }
    *last = r->artist_count++;
    r->artist_keys[*last] = name;
    MfArtistInfo *a = &r->artists[*last];
    snprintf(a->name, sizeof(a->name), "%s", name);
    a->track_count = 1;
}

void mf__replica_finalize(MfLibReplica *r) {
    if (!r) return;
    r->artist_count = 0;
    int last = 0;
    for (int i = 0; i < r->count; i++) {
        const MfTrackInfo *t = &r->tracks[i];
        if (t->artist_count > 0) {
            for (int a = 0; a < t->artist_count && a < MF_MAX_TRACK_ARTISTS; a++) {
                bool dup = false;
                for (int b = 0; b < a; b++)
                    if (t->artists[a] == t->artists[b]) { dup = true; break; }
                if (!dup) replica_add_artist(r, t->artists[a], &last);
            }
        } else {
            replica_add_artist(r, t->artist, &last);
        }
    }
}

void mf__free_replica(MfLibReplica *r) {
    if (!r) return;
    free(r->artists);
    free((void *)r->artist_keys);
    free(r->tracks);
    strpool_free(r->pool);
    free(r);
}

int64_t mf_lib_track_count(const MfClient *mf) {
    return mf ? mf->view.library.tracks : 0;
}

int64_t mf_lib_visible_count(const MfClient *mf) {
    return mf ? mf->view.library.visible : 0;
}

bool mf_lib_scanning(const MfClient *mf) {
    return mf ? mf->view.library.scanning : false;
}

uint32_t mf_lib_generation(const MfClient *mf) {
    return mf ? mf->view.commit.library_generation : 0;
}

int mf_lib_page_count(const MfClient *mf) {
    return (mf && mf->lib) ? mf->lib->count : 0;
}

bool mf_lib_track_at(const MfClient *mf, int index, MfTrackInfo *out) {
    if (!mf || !out) return false;
    if (!mf->lib || index < 0 || index >= mf->lib->count) return false;
    *out = mf->lib->tracks[index];
    return true;
}

const MfTrackInfo *mf_lib_row_at(const MfClient *mf, int index) {
    if (!mf || !mf->lib || index < 0 || index >= mf->lib->count) return NULL;
    return &mf->lib->tracks[index];
}

bool mf_lib_make_ref(const MfClient *mf, int index, MfTrackRef *out) {
    if (!mf || !out) return false;
    if (!mf->lib || index < 0 || index >= mf->lib->count) return false;
    memset(out, 0, sizeof(*out));
    out->commit = mf->view.commit;
    out->commit.local_seq = 0;
    snprintf(out->track_uid, sizeof(out->track_uid), "%s",
             mf->lib->tracks[index].uid);
    snprintf(out->path, sizeof(out->path), "%s", mf->lib->tracks[index].path);
    out->queue_row = -1;
    return out->track_uid[0] && out->path[0];
}

bool mf_queue_make_ref(const MfClient *mf, int row, MfTrackRef *out) {
    if (!mf || !out) return false;
    if (row < 0 || row >= mf->queue_order_count) return false;
    int index = mf->queue_order[row];
    if (!mf->lib || index < 0 || index >= mf->lib->count) return false;
    memset(out, 0, sizeof(*out));
    out->commit = mf->view.commit;
    out->commit.local_seq = 0;
    snprintf(out->track_uid, sizeof(out->track_uid), "%s",
             mf->lib->tracks[index].uid);
    snprintf(out->path, sizeof(out->path), "%s", mf->lib->tracks[index].path);
    out->queue_row = row;
    return out->track_uid[0] && out->path[0];
}

int mf_lib_artist_count(const MfClient *mf) {
    return (mf && mf->lib) ? mf->lib->artist_count : 0;
}

bool mf_lib_artist_at(const MfClient *mf, int index, MfArtistInfo *out) {
    if (!mf || !mf->lib || !out) return false;
    if (index < 0 || index >= mf->lib->artist_count) return false;
    *out = mf->lib->artists[index];
    return true;
}

int mf_lib_playlist_count(const MfClient *mf) {
    return (mf && mf->lib) ? mf->lib->playlist_count : 0;
}

MfError mf_lib_playlist_tracks_request(MfClient *mf, const char *path) {
    if (!mf || !path || !path[0]) return MF_ERR_INVALID_ARG;
    if (mf->playlist_ready && !strcmp(mf->playlist_path, path)) return MF_OK;
    if (!mf->tp_open) return MF_ERR_NOT_CONNECTED;
    if (strcmp(mf->playlist_path, path) != 0) {
        mf->playlist_ready = false;
        mf->playlist_id_count = 0;
        snprintf(mf->playlist_path, sizeof(mf->playlist_path), "%s", path);
    }
    char params[640];
    JsonWriter w;
    json_init(&w, params, sizeof(params));
    json_obj_open(&w, NULL);
    json_str(&w, "path", path);
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (!doc) return MF_ERR_PROTOCOL;
    return mf__enqueue_ex(mf, MF_REQ_PLAYLIST_TRACKS, 0, NULL,
                          "library.playlist_tracks", doc, 0, path, false);
}

int mf_lib_playlist_track_count(const MfClient *mf, const char *path) {
    if (!mf || !path || !mf->playlist_ready ||
        strcmp(mf->playlist_path, path) != 0)
        return 0;
    return mf->playlist_id_count;
}

bool mf_lib_playlist_track_at(const MfClient *mf, const char *path, int index,
                              int32_t *library_index) {
    if (!mf || !path || !library_index || index < 0 ||
        index >= mf_lib_playlist_track_count(mf, path))
        return false;
    *library_index = mf->playlist_ids[index];
    return true;
}

bool mf_lib_playlist_at(const MfClient *mf, int index, MfPlaylistInfo *out) {
    if (!mf || !mf->lib || !out) return false;
    if (index < 0 || index >= mf->lib->playlist_count) return false;
    *out = mf->lib->playlists[index];
    return true;
}

int mf_lib_ignored_dir_count(const MfClient *mf) {
    return (mf && mf->lib) ? mf->lib->ignored_count : 0;
}

bool mf_lib_ignored_dir_at(const MfClient *mf, int index, char *out,
                           size_t cap) {
    if (!mf || !mf->lib || !out || cap == 0) return false;
    if (index < 0 || index >= mf->lib->ignored_count) return false;
    snprintf(out, cap, "%s", mf->lib->ignored[index]);
    return true;
}

bool mf_lib_dir_ignored(const MfClient *mf, const char *dir) {
    if (!mf || !mf->lib || !dir || !dir[0]) return false;
    size_t len = strlen(dir);
    while (len > 1 && dir[len - 1] == '/') len--;
    for (int i = 0; i < mf->lib->ignored_count; i++) {
        const char *ign = mf->lib->ignored[i];
        size_t n = strlen(ign);
        while (n > 1 && ign[n - 1] == '/') n--;
        if (len == n && !strncmp(dir, ign, n)) return true;
        if (len > n && !strncmp(dir, ign, n) && dir[n] == '/') return true;
    }
    return false;
}

int mf_queue_row_count(const MfClient *mf) {
    if (!mf) return 0;
    if (mf->queue_order_count > 0) return mf->queue_order_count;
    return mf->view.queue.count;
}

int mf__queue_index_at(const MfClient *mf, int row) {
    if (!mf || row < 0 || row >= mf->queue_order_count) return -1;
    return mf->queue_order[row];
}

bool mf_queue_row_at(const MfClient *mf, int row, MfQueueRow *out) {
    if (!mf || !out) return false;
    if (row < 0 || row >= mf->queue_order_count) return false;
    int index = mf->queue_order[row];
    if (!mf->lib || index < 0 || index >= mf->lib->count) return false;
    const MfTrackInfo *t = &mf->lib->tracks[index];
    memset(out, 0, sizeof(*out));
    out->row = row;
    snprintf(out->track_uid, sizeof(out->track_uid), "%s", t->uid);
    snprintf(out->path, sizeof(out->path), "%s", t->path);
    snprintf(out->title, sizeof(out->title), "%s", t->title);
    snprintf(out->artist, sizeof(out->artist), "%s", t->artist);
    return true;
}
