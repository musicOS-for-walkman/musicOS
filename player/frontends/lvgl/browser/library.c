/* browser_library.c - the media-library pages: tracks, albums, artists, and the per-album
 * or per-artist filtered list.
 *
 * All Tracks is sorted by title, or by album name and then within each album;
 * the album index by album name; every other track list by album identity
 * (album artist + album), then disc and track number (ui_lib_index_cmp).  The
 * same order is what the queue builder copies, so the temporary playlist
 * matches the rows on screen.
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

int browser_same_album(int index_a, int index_b) {
    const MfTrackInfo *a = ui_lib_borrow(index_a), *b = ui_lib_borrow(index_b);
    return a && b && album_matches(a, album_name(b), album_artist_name(b));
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

int browser_page_is_all_tracks(const BrowserUI *b) {
    return b->page.type == BP_LIB_TRACKS || b->page.type == BP_LIB_HIRES_TRACKS;
}

int browser_page_is_artist(const BrowserUI *b) {
    return b->page.type == BP_LIB_ARTIST || b->page.type == BP_LIB_HIRES_ARTIST;
}

/* The All Tracks pages play every track: the rows are the order. */
int browser_full_track_queue(BrowserUI *b) {
    if (!browser_page_is_all_tracks(b) || b->lazy_rows <= 0) return 0;
    memcpy(b->queue_buf, b->sort_buf, (size_t)b->lazy_rows * sizeof(int));
    return b->lazy_rows;
}

int browser_tracks_below(BrowserUI *b, int *out, int cap) {
    if (browser_page_is_artist(b))
        return collect_order(out, cap, artist_mode(b), b->page.arg, NULL,
                             b->page.type == BP_LIB_HIRES_ARTIST);
    return collect_order(out, cap, LIST_ALL, NULL, NULL,
                         b->page.type == BP_LIB_HIRES);
}

static void menu_row(BrowserUI *b, int which, const char *icon,
                     const char *title, UiStrId count_fmt, int n) {
    item_add(b, IT_DIR, which, NULL, NULL, icon, title, NULL,
             browser_count_text(TR(count_fmt), n), 1);
}

/* Albums and artists first: that is how most people look for music. */
static int build_menu(BrowserUI *b, int hires_only) {
    int n = collect_order(b->sort_buf, UI_LIB_MAX_TRACKS, LIST_ALL, NULL, NULL,
                          hires_only);
    menu_row(b, 1, UI_ICON_ALBUM, TR(STR_BR_ALBUMS), STR_BR_COUNT_ALBUMS_SHORT,
             browser_count_albums(b->sort_buf, n));
    menu_row(b, 2, UI_ICON_ARTIST, TR(STR_BR_ARTISTS),
             STR_BR_COUNT_ARTISTS_SHORT, browser_count_artists(b, n, 0));
    menu_row(b, 4, UI_ICON_ARTIST, TR(STR_BR_ALBUM_ARTISTS),
             STR_BR_COUNT_ARTISTS_SHORT, browser_count_artists(b, n, 1));
    menu_row(b, 0, LV_SYMBOL_AUDIO, TR(STR_BR_TRACKS),
             STR_BR_COUNT_TRACKS_SHORT, n);
    return n;
}

void build_lib_root(BrowserUI *b) {
    int n = build_menu(b, 0);
    int hires = collect_order(b->sort_buf, UI_LIB_MAX_TRACKS, LIST_ALL, NULL,
                              NULL, 1);
    menu_row(b, 3, UI_ICON_STAR, "Hi-Res", STR_BR_COUNT_TRACKS_SHORT, hires);
    if (n == 0) set_empty(b, TR(STR_BR_EMPTY_NOT_SCANNED));
}

void build_lib_hires_root(BrowserUI *b) {
    if (build_menu(b, 1) == 0) set_empty(b, TR(STR_BR_EMPTY_NO_HIRES_TRACKS));
}

int browser_menu_has_tracks(const BrowserUI *b) { return !b->empty_text[0]; }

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

/* The albums of the first `n` tracks in sort_buf by name; free() the result. */
static AlbumRun *album_runs(const BrowserUI *b, int n, int *count) {
    int albums = browser_count_albums(b->sort_buf, n), k = 0;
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
    *count = k;
    return runs;
}

static int collect_by_album(BrowserUI *b, int hires_only) {
    int n = collect_order(b->sort_buf, UI_LIB_MAX_TRACKS, LIST_ALL, NULL, NULL,
                          hires_only), albums = 0, k = 0;
    AlbumRun *runs = album_runs(b, n, &albums);
    for (int i = 0; i < albums; i++)
        for (int j = 0; j < runs[i].count; j++)
            b->queue_buf[k++] = b->sort_buf[runs[i].start + j];
    if (k == n) memcpy(b->sort_buf, b->queue_buf, (size_t)n * sizeof(int));
    free(runs);
    return n;
}

static void build_track_index(BrowserUI *b, int hires_only) {
    int n = b->tracks_by_title
                ? collect_order(b->sort_buf, UI_LIB_MAX_TRACKS, LIST_TITLES,
                                NULL, NULL, hires_only)
                : collect_by_album(b, hires_only);
    set_section(b, browser_tracks_text(n));
    if (n == 0)
        set_empty(b, TR(hires_only ? STR_BR_EMPTY_NO_HIRES_TRACKS
                                   : STR_BR_EMPTY_NOT_SCANNED));
    browser_items_lazy(b, n);
}

void build_lib_tracks(BrowserUI *b) { build_track_index(b, 0); }
void build_lib_hires_tracks(BrowserUI *b) { build_track_index(b, 1); }

static void build_album_index(BrowserUI *b, int hires_only) {
    int n = collect_order(b->sort_buf, UI_LIB_MAX_TRACKS, LIST_ALL, NULL, NULL,
                          hires_only);
    int k = 0;
    AlbumRun *runs = album_runs(b, n, &k);
    set_section(b, browser_albums_text(k));
    for (int i = 0; i < k; i++) {
        int idx = b->sort_buf[runs[i].start];
        const char *album_artist = album_artist_name(ui_lib_borrow(idx));
        char album_disp[128], sub[160];
        snprintf(sub, sizeof(sub), "%.120s · %s",
                 album_artist_display(album_artist),
                 browser_tracks_text(runs[i].count));
        item_add(b, IT_ALBUM, idx, NULL, runs[i].name, NULL,
                 i18n_localize(runs[i].name, album_disp, sizeof(album_disp)),
                 sub, NULL, 0);
        set_last_arg2(b, album_artist);
    }
    free(runs);
    if (b->item_count == 0)
        set_empty(b, TR(hires_only ? STR_BR_EMPTY_NO_HIRES_ALBUMS
                                   : STR_BR_EMPTY_NOT_SCANNED));
}

void build_lib_albums(BrowserUI *b) { build_album_index(b, 0); }
void build_lib_hires_albums(BrowserUI *b) { build_album_index(b, 1); }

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
    browser_set_facts(b, n);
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
    char sub[96];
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
            /* Somebody else's album says whose it is. */
            int own = !strcmp(album_artist, b->page.arg);
            snprintf(sub, sizeof(sub), "%.60s%s%s",
                     own ? "" : album_artist_display(album_artist),
                     own ? "" : " · ", browser_tracks_text(hits));
            item_add(b, IT_ALBUM, b->sort_buf[i], NULL, album, NULL,
                     i18n_localize(album, album_disp, sizeof(album_disp)),
                     sub, NULL, 1);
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
    snprintf(b->items[0].value, sizeof(b->items[0].value), "%s",
             browser_count_text("%d", tracks));
    snprintf(sub, sizeof(sub), "%s · %s", browser_albums_text(albums),
             browser_tracks_text(tracks));
    set_section(b, sub);
}
