/* ui_library.c - the split shell's library projection (ADR-0100 Phase 3c). */
#include "frontends/lvgl/ui/ui_library.h"
#include "frontends/lvgl/ui/ui_sortname.h"
#include "shared/log.h"

#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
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
    /* The daemon publishes rows ordered by path; the scan below covers the
     * window where it does not, and misses. */
    int lo = 0, hi = n - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        const MfTrackInfo *t = ui_lib_borrow(mid);
        if (!t) break;
        int r = strcmp(t->path, path);
        if (r == 0) return mid;
        if (r < 0) lo = mid + 1;
        else hi = mid - 1;
    }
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

static int key_cmp(const char *a, const char *b, const char *unknown_tok) {
    int ua = (!a || !a[0] || !strcmp(a, unknown_tok));
    int ub = (!b || !b[0] || !strcmp(b, unknown_tok));
    if (ua != ub) return ua ? 1 : -1;
    if (ua) return 0;
    return ui_name_cmp(a, b);
}

int ui_lib_artist_cmp(const char *a, const char *b) {
    return key_cmp(a, b, UI_LIB_UNKNOWN_ARTIST);
}

static const char *album_artist_key(const MfTrackInfo *t) {
    if (t->album_artist[0]) return t->album_artist;
    if (t->artist[0]) return t->artist;
    return UI_LIB_UNKNOWN_ARTIST;
}

const char *ui_lib_title(const MfTrackInfo *t) {
    if (t->title[0]) return t->title;
    const char *slash = strrchr(t->path, '/');
    return slash ? slash + 1 : t->path;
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
    r = ui_name_cmp(ui_lib_title(a), ui_lib_title(b));
    if (r) return r;
    return strcmp(a->path, b->path);
}

typedef struct {
    uint64_t prefix;   /* most comparisons end here, without a row lookup */
    int index;
} SortRow;

static int album_order_cmp(const void *pa, const void *pb) {
    const SortRow *a = pa, *b = pb;
    if (a->prefix != b->prefix) return a->prefix < b->prefix ? -1 : 1;
    return ui_lib_index_cmp(a->index, b->index);
}

static int title_order_cmp(const void *pa, const void *pb) {
    const SortRow *a = pa, *b = pb;
    if (a->prefix != b->prefix) return a->prefix < b->prefix ? -1 : 1;
    const MfTrackInfo *ta = ui_lib_borrow(a->index);
    const MfTrackInfo *tb = ui_lib_borrow(b->index);
    int r = ta && tb ? ui_name_cmp(ui_lib_title(ta), ui_lib_title(tb)) : 0;
    return r ? r : ui_lib_index_cmp(a->index, b->index);
}

typedef struct {
    int rows[UI_LIB_MAX_TRACKS];
    int n;
    /* what the rows were sorted from */
    const MfClient *mf;
    uint32_t gen;
    UiSortCjkPref cjk_pref;
    char inst[MF_MAX_DAEMON_INSTANCE];
} Order;

/* Pages used to sort their matches on every open, which takes seconds on the
 * player with tens of thousands of tracks. */
static const int *cached_order(Order *o, int by_title, int *count) {
    int total = g_mf ? mf_lib_page_count(g_mf) : 0;
    if (total > UI_LIB_MAX_TRACKS) total = UI_LIB_MAX_TRACKS;
    uint32_t gen = g_mf ? mf_lib_generation(g_mf) : 0;
    MfCommitPoint now;
    memset(&now, 0, sizeof(now));
    if (g_mf) now = mf_commit_point(g_mf);
    UiSortCjkPref pref = ui_name_cjk_pref();
    if (o->mf != g_mf || o->n != total || o->gen != gen ||
        o->cjk_pref != pref ||
        strcmp(o->inst, now.daemon_instance) != 0) {
        SortRow *rows = total > 0 ? malloc((size_t)total * sizeof(*rows)) : NULL;
        if (total > 0 && !rows) {
            *count = 0;
            return o->rows;
        }
        for (int i = 0; i < total; i++) {
            const MfTrackInfo *t = ui_lib_borrow(i);
            const char *name = !t ? "" : by_title ? ui_lib_title(t)
                                                  : album_artist_key(t);
            rows[i].index = i;
            /* Unknown artists stay last, as in key_cmp(). */
            rows[i].prefix = strcmp(name, UI_LIB_UNKNOWN_ARTIST)
                                 ? ui_name_prefix(name) : UINT64_MAX;
        }
        if (total > 1)
            qsort(rows, (size_t)total, sizeof(*rows),
                  by_title ? title_order_cmp : album_order_cmp);
        for (int i = 0; i < total; i++) o->rows[i] = rows[i].index;
        free(rows);
        o->n = total;
        o->mf = g_mf;
        o->gen = gen;
        o->cjk_pref = pref;
        snprintf(o->inst, sizeof(o->inst), "%s", now.daemon_instance);
        LOG_I("library", "sorted %d tracks by %s\n", total,
              by_title ? "title" : "album artist");
    }
    *count = o->n;
    return o->rows;
}

const int *ui_lib_order(int *count) {
    static Order order;
    return cached_order(&order, 0, count);
}

const int *ui_lib_title_order(int *count) {
    static Order order;
    return cached_order(&order, 1, count);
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
