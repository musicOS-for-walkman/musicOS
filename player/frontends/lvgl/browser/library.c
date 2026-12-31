/* browser_library.c - the media-library pages: tracks, albums, artists, and the per-album
 * or per-artist filtered list.
 *
 * All Tracks is sorted by title and the album index by album name; every other
 * track list by album identity (album artist + album), then disc and track
 * number (ui_lib_index_cmp).  The same order is what the
 * queue builder copies, so the temporary playlist matches the rows on screen.
 *
 * See browser_internal.h for the state shared with browser.c.
 */
#include "frontends/lvgl/browser/internal.h"
#include "frontends/lvgl/ui/ui_sortname.h"

const char *album_name(const MfTrackInfo *t) {
    return t && t->album[0] ? t->album : UI_LIB_UNKNOWN_ALBUM;
}

const char *artist_name(const MfTrackInfo *t) {
    return t && t->artist[0] ? t->artist : UI_LIB_UNKNOWN_ARTIST;
}

/* Hi-Res definition used by the library category: above CD (16 bit / 44.1 kHz)
 * or DSD, whose sample_rate/bit_depth fields are not PCM-style.  48 kHz/16 bit
 * is deliberately not promoted: it is a CD-rate family, not hi-res. */
static int track_is_hires(const MfTrackInfo *t) {
    if (!t) return 0;
    if (t->codec[0] && strstr(t->codec, "DSD")) return 1;
    if (t->bit_depth > 16) return 1;
    if (t->sample_rate > 48000) return 1;
    return 0;
}

/* Album grouping uses the album artist, not each track's credit.  Compilations
 * therefore collapse under Various Artists instead of being attached to the
 * first featured artist (ADR-0019). */
const char *album_artist_name(const MfTrackInfo *t) {
    /* Same fallback as the store helper: an untagged album artist groups under
     * the track artist, not under "unknown". */
    if (!t) return UI_LIB_UNKNOWN_ARTIST;
    if (t->album_artist[0]) return t->album_artist;
    if (t->artist[0]) return t->artist;
    return UI_LIB_UNKNOWN_ARTIST;
}

const char *album_artist_display(const char *name) {
    if (!name) return "";
    if (!strcasecmp(name, "Various Artists")) return TR(STR_VARIOUS_ARTISTS);
    if (!strcmp(name, UI_LIB_UNKNOWN_ARTIST)) return TR(STR_UNKNOWN_ARTIST);
    if (!strcmp(name, UI_LIB_UNKNOWN_ALBUM)) return TR(STR_UNKNOWN_ALBUM);
    return i18n_localize(name, NULL, 0);
}

int track_has_artist(const MfTrackInfo *t, const char *name) {
    if (!t || !name) return 0;
    int n = t->artist_count;
    if (n > MF_MAX_TRACK_ARTISTS) n = MF_MAX_TRACK_ARTISTS;
    for (int i = 0; i < n; i++)
        if (!strcmp(t->artists[i], name)) return 1;
    /* Files without an ARTISTS tag fall back to the display credit, exactly
     * like the store's library_track_artists(). */
    return n == 0 && !strcmp(artist_name(t), name);
}

int album_matches(const MfTrackInfo *t, const char *album,
                         const char *album_artist) {
    return t && !strcmp(album_name(t), album) &&
           !strcmp(album_artist_name(t), album_artist);
}

enum {
    LIST_ALL = 0,
    LIST_TITLES,        /* everything, by track title */
    LIST_ALBUM,
    LIST_ARTIST,
    LIST_ALBUM_ARTIST,
};

static int track_by_artist(const MfTrackInfo *t, const char *name, int mode) {
    if (mode == LIST_ALBUM_ARTIST)
        return t && !strcmp(album_artist_name(t), name);
    return track_has_artist(t, name);
}

static int artist_exists(const char *name, int mode) {
    int total = ui_lib_count();
    for (int i = 0; i < total; i++) {
        const MfTrackInfo *t = ui_lib_borrow(i);
        if (t && !t->ignored && track_by_artist(t, name, mode)) return 1;
    }
    return 0;
}

/* How the open artist page selects tracks.  Song info and older queues can
 * open a name under Artists that is only an album artist ("Various Artists");
 * the page then becomes an album artist's instead of being empty. */
static int artist_mode(BrowserUI *b) {
    const char *name = b->page.arg;
    if (!b->page.album_artists && !artist_exists(name, LIST_ARTIST) &&
        artist_exists(name, LIST_ALBUM_ARTIST))
        b->page.album_artists = 1;
    return b->page.album_artists ? LIST_ALBUM_ARTIST : LIST_ARTIST;
}

/* Collect matching library indices in display order.  `cap` bounds the
 * destination; callers pass UI_LIB_MAX_TRACKS so they see the whole match
 * set before they decide how many rows to render. */
static int collect_order(int *out, int cap, int mode,
                         const char *name, const char *album_artist,
                         int hires_only) {
    int n = 0;
    int total = 0;
    const int *order = mode == LIST_TITLES ? ui_lib_title_order(&total)
                                           : ui_lib_order(&total);
    for (int i = 0; i < total && n < cap; i++) {
        const MfTrackInfo *t = ui_lib_borrow(order[i]);
        if (!t || t->ignored) continue;
        int match = 1;
        if (mode == LIST_ALBUM)
            match = album_matches(t, name, album_artist);
        else if (mode == LIST_ARTIST || mode == LIST_ALBUM_ARTIST)
            match = track_by_artist(t, name, mode);
        if (hires_only && !track_is_hires(t)) match = 0;
        if (match) out[n++] = order[i];
    }
    return n;
}

int browser_lib_order(BrowserUI *b, int hires_only) {
    return collect_order(b->sort_buf, UI_LIB_MAX_TRACKS, LIST_ALL, NULL, NULL,
                         hires_only);
}

/* End of the album run starting at `i` in a sorted index array. */
static int album_run_end(const int *idx, int n, int i) {
    const MfTrackInfo *t = ui_lib_borrow(idx[i]);
    if (!t) return i + 1;
    const char *album = album_name(t);
    const char *album_artist = album_artist_name(t);
    int j = i + 1;
    while (j < n) {
        const MfTrackInfo *u = ui_lib_borrow(idx[j]);
        if (!u || !album_matches(u, album, album_artist)) break;
        j++;
    }
    return j;
}

int browser_count_albums(const int *idx, int n) {
    int albums = 0;
    for (int i = 0; i < n; ) {
        i = album_run_end(idx, n, i);
        albums++;
    }
    return albums;
}

int browser_item_track(BrowserItem *it) {
    if (!it) return -1;
    switch (it->type) {
    case IT_PLAY_INDEX:
    case IT_ALBUM:
    case IT_ARTIST:
        return it->index;
    case IT_PLAY_PATH:
        return ui_lib_find_path(it->path);
    default:
        return -1;
    }
}

void set_last_arg2(BrowserUI *b, const char *arg2) {
    if (b->item_count > 0)
        snprintf(b->items[b->item_count - 1].arg2,
                 sizeof(b->items[b->item_count - 1].arg2), "%s",
                 arg2 ? arg2 : "");
}

/* Leaf pages list tracks (or files) and are the only pages where "play all
 * of this scope randomly" is meaningful.  The root/index pages (资料库,
 * 专辑/艺术家列表, m3u 列表, 文件根) stay unchanged. */
static int page_is_leaf(int type) {
    switch (type) {
    case BP_M3U_TRACKS:
    case BP_LIB_TRACKS:
    case BP_LIB_ALBUM:
    case BP_LIB_ARTIST_TRACKS:
    case BP_LIB_HIRES_TRACKS:
    case BP_LIB_HIRES_ALBUM:
    case BP_LIB_HIRES_ARTIST_TRACKS:
    case BP_FILES_DIR:
        return 1;
    default:
        return 0;
    }
}

/* The All Tracks pages play every track: fill queue_buf in display order and
 * locate the clicked row (`clicked` < 0 for shuffle).  0 on any other page. */
int browser_full_track_queue(BrowserUI *b, int clicked, int *start) {
    int hires = b->page.type == BP_LIB_HIRES_TRACKS;
    if (!hires && b->page.type != BP_LIB_TRACKS) return 0;
    int n = collect_order(b->queue_buf, UI_LIB_MAX_TRACKS, LIST_TITLES, NULL,
                          NULL, hires);
    if (clicked < 0) return n;
    int index = browser_item(b, clicked)->index;
    for (int i = 0; i < n; i++)
        if (b->queue_buf[i] == index) {
            *start = i;
            return n;
        }
    return 0;
}

int browser_page_add_shuffle(BrowserUI *b) {
    if (!b || !page_is_leaf(b->page.type) || b->item_count <= 0) return 0;
    int tracks = b->lazy_rows;
    if (!tracks) {
        if (b->item_count >= (int)(sizeof(b->items) / sizeof(b->items[0])))
            return 0;
        for (int i = 0; i < b->item_count; i++) {
            int t = b->items[i].type;
            if (t == IT_PLAY_INDEX || t == IT_PLAY_PATH) tracks++;
        }
        if (tracks <= 0) return 0;
        memmove(&b->items[1], &b->items[0],
                (size_t)b->item_count * sizeof(b->items[0]));
    }
    BrowserItem *it = &b->items[0];
    memset(it, 0, sizeof(*it));
    it->type = IT_SHUFFLE;
    it->index = -1;
    snprintf(it->icon, sizeof(it->icon), "%s", LV_SYMBOL_SHUFFLE);
    snprintf(it->title, sizeof(it->title), "%s", TR(STR_BR_SHUFFLE));
    it->sub[0] = 0;
    snprintf(it->value, sizeof(it->value), TR(STR_BR_COUNT_TRACKS), tracks);
    b->item_count++;
    return tracks;
}

void build_lib_root(BrowserUI *b) {
    int n = collect_order(b->sort_buf, UI_LIB_MAX_TRACKS, LIST_ALL, NULL, NULL, 0);
    int albums = browser_count_albums(b->sort_buf, n);
    int artists = browser_count_artists(b, n, 0);
    int album_artists = browser_count_artists(b, n, 1);
    int hires = collect_order(b->sort_buf, UI_LIB_MAX_TRACKS, LIST_ALL, NULL, NULL, 1);
    char val[32];
    set_section(b, TR(STR_BR_BROWSE));

    snprintf(val, sizeof(val), TR(STR_BR_COUNT_TRACKS_SHORT), n);
    item_add(b, IT_DIR, 0, NULL, NULL, LV_SYMBOL_AUDIO, TR(STR_BR_ALL_TRACKS),
             NULL, val, 1);

    snprintf(val, sizeof(val), TR(STR_BR_COUNT_ALBUMS_SHORT), albums);
    item_add(b, IT_DIR, 1, NULL, NULL, LV_SYMBOL_DIRECTORY, TR(STR_BR_ALBUMS),
             NULL, val, 1);

    snprintf(val, sizeof(val), TR(STR_BR_COUNT_ARTISTS_SHORT), artists);
    item_add(b, IT_DIR, 2, NULL, NULL, LV_SYMBOL_DIRECTORY, TR(STR_BR_ARTISTS),
             NULL, val, 1);
    snprintf(val, sizeof(val), TR(STR_BR_COUNT_ARTISTS_SHORT), album_artists);
    item_add(b, IT_DIR, 4, NULL, NULL, LV_SYMBOL_DIRECTORY,
             TR(STR_BR_ALBUM_ARTISTS), NULL, val, 1);

    snprintf(val, sizeof(val), TR(STR_BR_COUNT_TRACKS_SHORT), hires);
    item_add(b, IT_DIR, 3, NULL, NULL, LV_SYMBOL_AUDIO, "Hi-Res",
             NULL, val, 1);

    if (n == 0) set_empty(b, TR(STR_BR_EMPTY_NOT_SCANNED));
}

static void build_track_index(BrowserUI *b, int hires_only) {
    int n = collect_order(b->sort_buf, UI_LIB_MAX_TRACKS, LIST_TITLES, NULL,
                          NULL, hires_only);
    char sub[64];
    snprintf(sub, sizeof(sub), TR(hires_only ? STR_BR_COUNT_HIRES_TRACKS
                                             : STR_BR_COUNT_TRACKS), n);
    set_section(b, sub);
    if (n == 0)
        set_empty(b, TR(hires_only ? STR_BR_EMPTY_NO_HIRES_TRACKS
                                   : STR_BR_EMPTY_NOT_SCANNED));
    browser_items_lazy(b, n);
}

void build_lib_tracks(BrowserUI *b) { build_track_index(b, 0); }
void build_lib_hires_tracks(BrowserUI *b) { build_track_index(b, 1); }

typedef struct {
    const char *name;
    uint64_t prefix;
    int start, count;   /* the album's run in sort_buf */
} AlbumRun;

static int album_run_cmp(const void *pa, const void *pb) {
    const AlbumRun *a = pa, *b = pb;
    if (a->prefix != b->prefix) return a->prefix < b->prefix ? -1 : 1;
    int r = ui_name_cmp(a->name, b->name);
    return r ? r : a->start - b->start;   /* same name: by album artist */
}

static void build_album_index(BrowserUI *b, int hires_only) {
    int n = collect_order(b->sort_buf, UI_LIB_MAX_TRACKS, LIST_ALL, NULL, NULL,
                          hires_only);
    int albums = browser_count_albums(b->sort_buf, n), k = 0;
    char sub[64], val[32];
    snprintf(sub, sizeof(sub), TR(hires_only ? STR_BR_COUNT_HIRES_ALBUMS
                                             : STR_BR_COUNT_ALBUMS), albums);
    set_section(b, sub);
    AlbumRun *runs = albums > 0 ? malloc((size_t)albums * sizeof(*runs)) : NULL;
    for (int i = 0; runs && i < n && k < albums; k++) {
        int end = album_run_end(b->sort_buf, n, i);
        const char *name = album_name(ui_lib_borrow(b->sort_buf[i]));
        /* Untitled albums stay at the end. */
        runs[k] = (AlbumRun){ name, strcmp(name, UI_LIB_UNKNOWN_ALBUM)
                                        ? ui_name_prefix(name) : UINT64_MAX,
                              i, end - i };
        i = end;
    }
    if (k > 1) qsort(runs, (size_t)k, sizeof(*runs), album_run_cmp);
    for (int i = 0; i < k; i++) {
        int idx = b->sort_buf[runs[i].start];
        const char *album_artist = album_artist_name(ui_lib_borrow(idx));
        char album_disp[128];
        snprintf(val, sizeof(val), TR(STR_BR_COUNT_TRACKS), runs[i].count);
        item_add(b, IT_ALBUM, idx, NULL, runs[i].name, LV_SYMBOL_DIRECTORY,
                 i18n_localize(runs[i].name, album_disp, sizeof(album_disp)),
                 album_artist_display(album_artist), val, 1);
        set_last_arg2(b, album_artist);
    }
    free(runs);
    if (b->item_count == 0)
        set_empty(b, TR(hires_only ? STR_BR_EMPTY_NO_HIRES_ALBUMS
                                   : STR_BR_EMPTY_NOT_SCANNED));
}

void build_lib_albums(BrowserUI *b) { build_album_index(b, 0); }
void build_lib_hires_albums(BrowserUI *b) { build_album_index(b, 1); }

void build_lib_hires_root(BrowserUI *b) {
    int n = collect_order(b->sort_buf, UI_LIB_MAX_TRACKS, LIST_ALL, NULL, NULL, 1);
    int albums = browser_count_albums(b->sort_buf, n);
    int artists = browser_count_artists(b, n, 0);
    int album_artists = browser_count_artists(b, n, 1);
    char val[32];
    set_section(b, TR(STR_BR_BROWSE));

    snprintf(val, sizeof(val), TR(STR_BR_COUNT_TRACKS_SHORT), n);
    item_add(b, IT_DIR, 0, NULL, NULL, LV_SYMBOL_AUDIO, TR(STR_BR_ALL_TRACKS),
             NULL, val, 1);
    snprintf(val, sizeof(val), TR(STR_BR_COUNT_ALBUMS_SHORT), albums);
    item_add(b, IT_DIR, 1, NULL, NULL, LV_SYMBOL_DIRECTORY, TR(STR_BR_ALBUMS),
             NULL, val, 1);
    snprintf(val, sizeof(val), TR(STR_BR_COUNT_ARTISTS_SHORT), artists);
    item_add(b, IT_DIR, 2, NULL, NULL, LV_SYMBOL_DIRECTORY, TR(STR_BR_ARTISTS),
             NULL, val, 1);
    snprintf(val, sizeof(val), TR(STR_BR_COUNT_ARTISTS_SHORT), album_artists);
    item_add(b, IT_DIR, 4, NULL, NULL, LV_SYMBOL_DIRECTORY,
             TR(STR_BR_ALBUM_ARTISTS), NULL, val, 1);
    if (n == 0) set_empty(b, TR(STR_BR_EMPTY_NO_HIRES_TRACKS));
}

void build_lib_filter(BrowserUI *b, int by_album, int hires_only) {
    const char *name = b->page.arg;
    const char *album_artist = b->page.arg2;
    int mode = by_album ? LIST_ALBUM : artist_mode(b);
    int n = collect_order(b->sort_buf, UI_LIB_MAX_TRACKS, mode,
                          name, album_artist, hires_only);
    if (by_album && b->page.credit[0]) {
        int kept = 0;
        for (int i = 0; i < n; i++)
            if (track_has_artist(ui_lib_borrow(b->sort_buf[i]), b->page.credit))
                b->sort_buf[kept++] = b->sort_buf[i];
        n = kept;
    }
    char sub[64];
    snprintf(sub, sizeof(sub), TR(STR_BR_COUNT_TRACKS), n);
    set_section(b, sub);
    if (n == 0) {
        set_empty(b, TR(STR_BR_EMPTY_NO_TRACKS));
        return;
    }
    int limit = n < B_MAX_ITEMS ? n : B_MAX_ITEMS;
    for (int i = 0; i < limit; i++) {
        int idx = b->sort_buf[i];
        const MfTrackInfo *t = ui_lib_borrow(idx);
        /* Artist and album pages both show the credit string; entering
         * "Rihanna" must not hide that the row is "Eminem feat. Rihanna". */
        add_track_item(b, idx, t ? artist_name(t) : NULL);
    }
    if (limit < n) set_empty(b, TR(STR_BR_EMPTY_CAP_8000));
}

/* An artist's albums, plus a first row that opens the flat track list.
 * Under Artists an album counts, and opens, only the tracks that credit this
 * artist: on somebody else's album they may be a guest on a single track. */
void build_lib_artist_albums(BrowserUI *b, int hires_only) {
    int n = collect_order(b->sort_buf, UI_LIB_MAX_TRACKS, LIST_ALL, NULL, NULL,
                          hires_only);
    char val[32], sub[64];
    int albums = 0, tracks = 0, mode = artist_mode(b);
    item_add(b, IT_ARTIST_TRACKS, -1, NULL, b->page.arg, LV_SYMBOL_AUDIO,
             TR(STR_BR_ALL_TRACKS), NULL, "", 1);
    for (int i = 0; i < n && b->item_count < B_MAX_ITEMS; ) {
        const MfTrackInfo *t = ui_lib_borrow(b->sort_buf[i]);
        if (!t) { i++; continue; }
        int end = album_run_end(b->sort_buf, n, i), hits = 0;
        for (int j = i; j < end; j++)
            hits += track_by_artist(ui_lib_borrow(b->sort_buf[j]),
                                    b->page.arg, mode);
        if (hits) {
            const char *album = album_name(t);
            const char *album_artist = album_artist_name(t);
            char album_disp[128];
            snprintf(val, sizeof(val), TR(STR_BR_COUNT_TRACKS), hits);
            item_add(b, IT_ALBUM, b->sort_buf[i], NULL, album,
                     LV_SYMBOL_DIRECTORY,
                     i18n_localize(album, album_disp, sizeof(album_disp)),
                     album_artist_display(album_artist), val, 1);
            set_last_arg2(b, album_artist);
            albums++;
            tracks += hits;
        }
        i = end;
    }
    if (!albums) {
        b->item_count = 0;
        set_empty(b, TR(STR_BR_EMPTY_NO_TRACKS));
        return;
    }
    snprintf(b->items[0].value, sizeof(b->items[0].value),
             TR(STR_BR_COUNT_TRACKS), tracks);
    snprintf(sub, sizeof(sub), TR(STR_BR_COUNT_ALBUMS), albums);
    set_section(b, sub);
}
