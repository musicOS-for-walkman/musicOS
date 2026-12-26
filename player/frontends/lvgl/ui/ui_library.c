/* ui_library.c - the split shell's library projection (ADR-0100 Phase 3c). */
#include "frontends/lvgl/ui/ui_library.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "musicos_frontend/mf_commands.h"

static MfClient *g_mf;

void ui_lib_bind(MfClient *mf) { g_mf = mf; }

int ui_lib_count(void) { return g_mf ? (int)mf_lib_track_count(g_mf) : 0; }
int ui_lib_visible_count(void) {
    return g_mf ? (int)mf_lib_visible_count(g_mf) : 0;
}
int ui_lib_scanning(void) { return g_mf && mf_lib_scanning(g_mf) ? 1 : 0; }
unsigned ui_lib_generation(void) {
    return g_mf ? mf_lib_generation(g_mf) : 0;
}

const MfTrackInfo *ui_lib_borrow(int index) {
    return g_mf ? mf_lib_row_at(g_mf, index) : NULL;
}

int ui_lib_find_path(const char *path) {
    if (!path || !path[0]) return -1;
    int n = ui_lib_count();
    for (int i = 0; i < n; i++) {
        const MfTrackInfo *t = ui_lib_borrow(i);
        if (t && !strcmp(t->path, path)) return i;
    }
    return -1;
}

int ui_lib_find_id(int id) {
    int n = ui_lib_count();
    for (int i = 0; i < n; i++) {
        const MfTrackInfo *t = ui_lib_borrow(i);
        if (t && t->id == id) return i;
    }
    return -1;
}

static int text_cmp(const char *a, const char *b) {
    int r = strcasecmp(a, b);
    return r ? r : strcmp(a, b);
}

static int key_cmp(const char *a, const char *b, const char *unknown_tok) {
    int ua = (!a || !a[0] || !strcmp(a, unknown_tok));
    int ub = (!b || !b[0] || !strcmp(b, unknown_tok));
    if (ua != ub) return ua ? 1 : -1;
    if (ua) return 0;
    return text_cmp(a, b);
}

static const char *album_artist_key(const MfTrackInfo *t) {
    if (t->album_artist[0]) return t->album_artist;
    if (t->artist[0]) return t->artist;
    return UI_LIB_UNKNOWN_ARTIST;
}

int ui_lib_index_cmp(int ia, int ib) {
    if (ia == ib) return 0;
    const MfTrackInfo *a = ui_lib_borrow(ia);
    const MfTrackInfo *b = ui_lib_borrow(ib);
    if (!a) return -1;
    if (!b) return 1;
    int r = key_cmp(album_artist_key(a), album_artist_key(b),
                    UI_LIB_UNKNOWN_ARTIST);
    if (r) return r;
    r = key_cmp(a->album[0] ? a->album : UI_LIB_UNKNOWN_ALBUM,
                b->album[0] ? b->album : UI_LIB_UNKNOWN_ALBUM,
                UI_LIB_UNKNOWN_ALBUM);
    if (r) return r;
    int da = a->disc_no > 0 ? a->disc_no : 1;
    int db = b->disc_no > 0 ? b->disc_no : 1;
    if (da != db) return da < db ? -1 : 1;
    int ta = a->track_no > 0 ? a->track_no : INT_MAX;
    int tb = b->track_no > 0 ? b->track_no : INT_MAX;
    if (ta != tb) return ta < tb ? -1 : 1;
    r = text_cmp(a->title[0] ? a->title : a->path,
                 b->title[0] ? b->title : b->path);
    if (r) return r;
    return strcmp(a->path, b->path);
}

bool ui_lib_dir_ignored(const char *dir) {
    return g_mf && dir ? mf_lib_dir_ignored(g_mf, dir) : false;
}

int ui_lib_set_dir_ignored(const char *dir, int on) {
    if (!g_mf || !dir || !dir[0]) return -1;
    MfOpId op = 0;
    return mf_cmd_set_dir_ignored(g_mf, dir, on != 0, &op) == MF_OK ? 0 : -1;
}

int ui_lib_rescan(void) {
    if (!g_mf) return -1;
    MfOpId op = 0;
    return mf_cmd_library_scan(g_mf, &op) == MF_OK ? 0 : -1;
}

int ui_lib_rebuild(void) {
    if (!g_mf) return -1;
    MfOpId op = 0;
    return mf_cmd_library_rebuild(g_mf, &op) == MF_OK ? 1 : -1;
}

int ui_lib_drop_root(const char *root) {
    (void)root;   /* the daemon owns the roots; dropping is a no-op here */
    return 0;
}

void ui_lib_scan_progress(int *done, int *total) {
    const MfView *v = g_mf ? mf_view(g_mf) : NULL;
    int d = v ? (int)v->library.scan_done : 0;
    int t = v ? (int)v->library.scan_total : 0;
    if ((!v || !v->library.scanning) && t == 0) {
        int n = ui_lib_count();
        d = n;
        t = n;
    }
    if (done) *done = d;
    if (total) *total = t;
}

int ui_lib_playlist_count(void) {
    return g_mf ? mf_lib_playlist_count(g_mf) : 0;
}

bool ui_lib_playlist_at(int idx, MfPlaylistInfo *out) {
    return g_mf ? mf_lib_playlist_at(g_mf, idx, out) : false;
}

int ui_lib_playlist_track_ids(const char *path, int *out, int cap) {
    if (!g_mf || !path || !out || cap <= 0) return -1;
    if (mf_lib_playlist_tracks_request(g_mf, path) != MF_OK) return -1;
    int n = mf_lib_playlist_track_count(g_mf, path);
    if (n <= 0) return -1;   /* still loading: the caller falls back to the m3u */
    if (n > cap) n = cap;
    for (int i = 0; i < n; i++) {
        int32_t idx = 0;
        if (!mf_lib_playlist_track_at(g_mf, path, i, &idx)) return -1;
        out[i] = idx;
    }
    return n;
}

int ui_lib_playlist_refresh(const char *path) {
    if (!g_mf || !path) return -1;
    MfOpId op = 0;
    return mf_cmd_playlist_refresh(g_mf, path, &op) == MF_OK ? 0 : -1;
}

int ui_lib_playlist_forget(const char *path) {
    (void)path;
    /* The daemon drops the row when a refresh finds the file gone (3c). */
    return path ? ui_lib_playlist_refresh(path) : -1;
}

int ui_lib_artist_count(void) {
    return g_mf ? mf_lib_artist_count(g_mf) : 0;
}

bool ui_lib_artist_at(int idx, MfArtistInfo *out) {
    return g_mf ? mf_lib_artist_at(g_mf, idx, out) : false;
}

int ui_lib_artist_id(int idx) {
    return idx >= 0 && idx < ui_lib_artist_count() ? idx + 1 : 0;
}

bool ui_lib_track_has_artist_id(const MfTrackInfo *t, int artist_id) {
    if (!t || artist_id <= 0) return false;
    MfArtistInfo info;
    if (!ui_lib_artist_at(artist_id - 1, &info)) return false;
    int n = t->artist_count;
    if (n > MF_MAX_TRACK_ARTISTS) n = MF_MAX_TRACK_ARTISTS;
    for (int i = 0; i < n; i++)
        if (!strcmp(t->artists[i], info.name)) return true;
    return n == 0 && !strcmp(t->artist, info.name);
}

bool ui_lib_has_track_artist(const char *name) {
    if (!name || !name[0]) return false;
    int total = ui_lib_count();
    for (int i = 0; i < total; i++) {
        const MfTrackInfo *t = ui_lib_borrow(i);
        if (!t) continue;
        int n = t->artist_count;
        if (n > MF_MAX_TRACK_ARTISTS) n = MF_MAX_TRACK_ARTISTS;
        for (int k = 0; k < n; k++)
            if (!strcmp(t->artists[k], name)) return true;
        if (n == 0 && !strcmp(t->artist, name)) return true;
    }
    return false;
}

int ui_lib_init(const char *db_path) {
    (void)db_path;               /* the daemon owns the database */
    return ui_lib_count();
}

int ui_lib_reload(void) { return ui_lib_count(); }
void ui_lib_finalize_scan(void) {}
int ui_lib_needs_reprobe(void) { return 0; }
void ui_lib_shutdown(void) {}
