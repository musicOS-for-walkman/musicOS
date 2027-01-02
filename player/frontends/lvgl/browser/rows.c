/* rows.c - what a browser page shows, row by row.
 *
 * A page builder fills a list of items (items.c).  Here they get their row
 * kind and the headings between them, and every row its place: rows differ in
 * height, and a library can have 50,000 tracks.  A row is either an item or a
 * heading (`ref` below 0), so "row" and "item" are different numbers; only
 * this file turns one into the other.
 *
 * See internal.h for the state shared with browser.c.
 */
#include "frontends/lvgl/browser/internal.h"
#include "frontends/lvgl/ui/ui_sortname.h"

#define LETTER_GAP UI_GAP
#define ALBUM_GAP  UI_GROUP_GAP

static int grow(BrowserRows *t) {
    if (t->count < t->cap) return 1;
    int cap = t->cap ? t->cap * 2 : 512;
    int *ref = realloc(t->ref, (size_t)cap * sizeof(*ref));
    if (ref) t->ref = ref;
    int *y = realloc(t->y, ((size_t)cap + 1) * sizeof(*y));
    if (y) t->y = y;
    uint8_t *kind = realloc(t->kind, (size_t)cap);
    if (kind) t->kind = kind;
    int *heads = realloc(t->heads, (size_t)cap * sizeof(*heads));
    if (heads) t->heads = heads;
    if (!ref || !y || !kind || !heads) return 0;
    t->cap = cap;
    return 1;
}

static void add(BrowserRows *t, int ref, UiListRowKind kind, int gap) {
    if (!grow(t)) return;
    int i = t->count++;
    if (i > 0) t->y[i] += gap;
    else t->y[0] = 0;
    t->ref[i] = ref;
    t->kind[i] = (uint8_t)kind;
    t->y[i + 1] = t->y[i] + ui_list_row_h(kind);
}

static void add_head(BrowserRows *t, int value, UiListRowKind kind, int gap) {
    add(t, -1 - value, kind, gap);
    if (t->count && t->heads) t->heads[t->head_count++] = t->count - 1;
}

void browser_rows_free(BrowserUI *b) {
    free(b->rows.ref);
    free(b->rows.y);
    free(b->rows.kind);
    free(b->rows.heads);
    memset(&b->rows, 0, sizeof(b->rows));
}

/* ---- headings ------------------------------------------------------------ */

int browser_page_has_letters(const BrowserUI *b) {
    switch (b->page.type) {
    case BP_LIB_TRACKS:
    case BP_LIB_ALBUMS:
    case BP_LIB_ARTISTS:
    case BP_LIB_HIRES_TRACKS:
    case BP_LIB_HIRES_ALBUMS:
    case BP_LIB_HIRES_ARTISTS:
        return 1;
    default:
        return 0;
    }
}

/* Tracks under a heading with their album. */
static int page_has_albums(const BrowserUI *b) {
    return (browser_page_is_all_tracks(b) && !b->tracks_by_title) ||
           b->page.type == BP_LIB_ARTIST_TRACKS ||
           b->page.type == BP_LIB_HIRES_ARTIST_TRACKS;
}

/* Library index of an item that stands for a track, else -1. */
static int item_index(const BrowserUI *b, int item) {
    if (b->lazy_rows) return browser_lazy_track(b, item);
    return b->items[item].type == IT_PLAY_INDEX ? b->items[item].index : -1;
}

/* Section of an item: 0 = '#', 1-26 = A-Z. */
static int section_of(const BrowserUI *b, int item) {
    const char *name = "";
    if (b->lazy_rows) {
        const MfTrackInfo *t = ui_lib_borrow(browser_lazy_track(b, item));
        name = !t ? "" : b->tracks_by_title ? ui_lib_title(t) : album_name(t);
    } else {
        name = b->items[item].arg;
    }
    if (!strcmp(name, UI_LIB_UNKNOWN_ALBUM) ||
        !strcmp(name, UI_LIB_UNKNOWN_ARTIST)) return 0;
    char c = ui_name_section(name);
    return c == '#' ? 0 : c - 'A' + 1;
}

static UiListRowKind kind_of(const BrowserUI *b, int item) {
    int type = b->lazy_rows ? IT_PLAY_INDEX : b->items[item].type;
    switch (type) {
    case IT_ALBUM:
    case IT_ARTIST:
        return UI_LROW_MEDIA;
    case IT_PLAY_INDEX:
        return page_has_albums(b) || b->page.type == BP_LIB_ALBUM ||
               b->page.type == BP_LIB_HIRES_ALBUM ? UI_LROW_TRACK
                                                  : UI_LROW_MEDIA_S;
    case IT_PLAY_PATH:
        return UI_LROW_MEDIA_S;
    default:
        return b->items[item].sub[0] ? UI_LROW_ICON_2 : UI_LROW_ICON;
    }
}

void browser_rows_build(BrowserUI *b) {
    BrowserRows *t = &b->rows;
    int letters = browser_page_has_letters(b), albums = page_has_albums(b);
    int section = -1, sections = 0, labelled = 0;
    t->count = t->head_count = 0;
    for (int i = 0; i < B_LETTERS; i++) b->letters.first[i] = -1;
    for (int i = 0; i < b->item_count; i++) {
        int first_of_album = albums &&
            (i == 0 || !browser_same_album(item_index(b, i - 1),
                                           item_index(b, i)));
        /* A name's letter only has to be read where the heading can change. */
        int s = letters && (!albums || first_of_album) ? section_of(b, i)
                                                       : section;
        if (letters && s != section) {
            section = s;
            if (b->letters.first[s] < 0) {
                b->letters.first[s] = t->count;
                sections++;
            }
            if (!albums) add_head(t, s, UI_LROW_LETTER, LETTER_GAP);
        }
        if (first_of_album) add_head(t, i, UI_LROW_ALBUM, ALBUM_GAP);
        if (!labelled && browser_page_is_artist(b) &&
            b->items[i].type == IT_ALBUM) {
            add(t, -1, UI_LROW_LABEL, 0);
            labelled = 1;
        }
        add(t, i, kind_of(b, i), 0);
    }
    /* Letters are worth their room when the list is a few screens long. */
    b->letters.on = sections > 1 && t->count > 0 &&
                    t->y[t->count] > 2 * UI_BODY_H;
    b->row_w = b->letters.on ? UI_SCREEN_W - B_RAIL_W : UI_SCREEN_W;
}

UiRowMap browser_row_map(const BrowserUI *b) {
    static const int none[1] = { 0 };
    return (UiRowMap){ .count = b->rows.count,
                       .y = b->rows.count ? b->rows.y : none,
                       .heads = b->rows.heads,
                       .head_count = b->rows.head_count };
}

int browser_row_item(const BrowserUI *b, int row) {
    return row >= 0 && row < b->rows.count && b->rows.ref[row] >= 0
               ? b->rows.ref[row] : -1;
}

int browser_row_letter(const BrowserUI *b, int row) {
    return row >= 0 && row < b->rows.count &&
           b->rows.kind[row] == UI_LROW_LETTER ? -1 - b->rows.ref[row] : -1;
}

int browser_row_album(const BrowserUI *b, int row, int *count) {
    if (row < 0 || row >= b->rows.count || b->rows.kind[row] != UI_LROW_ALBUM)
        return -1;
    int item = -1 - b->rows.ref[row], n = 0;
    while (browser_row_item(b, row + 1 + n) >= 0) n++;
    if (count) *count = n;
    return item;
}

int browser_row_height(const BrowserUI *b, int row) {
    return ui_list_row_h((UiListRowKind)b->rows.kind[row]);
}

/* ---- contents ------------------------------------------------------------ */

void browser_row_cover(UiListRow *out, const MfTrackInfo *t,
                       const char *image) {
    const char *aa = t->album_artist[0] ? t->album_artist : t->artist;
    snprintf(out->cover, sizeof(out->cover), "%s",
             image && image[0] ? image : t->cover);
    snprintf(out->track, sizeof(out->track), "%s", t->path);
    if (t->album[0])
        cover_thumb_album_key(out->group, sizeof(out->group), aa, t->album);
}

/* A compilation's tracks name their artist; on any other album it is above. */
static void fill_track(UiListRow *out, const MfTrackInfo *t, int position) {
    snprintf(out->number, sizeof(out->number), "%d",
             (t->track_no > 0 ? (int)t->track_no : position + 1) % 1000);
    if (!strcmp(artist_name(t), album_artist_name(t))) out->sub[0] = 0;
}

static void fill_album(UiListRow *out, const MfTrackInfo *t) {
    char name[128];
    snprintf(out->title, sizeof(out->title), "%s",
             i18n_localize(album_name(t), name, sizeof(name)));
    snprintf(out->sub, sizeof(out->sub), "%s",
             album_artist_display(album_artist_name(t)));
    browser_row_cover(out, t, NULL);
}

static int item_plays(BrowserUI *b, const BrowserItem *it) {
    if (b->playing_path[0] == 0) return 0;
    if (it->type == IT_PLAY_INDEX || it->type == IT_PLAY_PATH)
        return !strcmp(it->path, b->playing_path);
    if (it->type != IT_ALBUM) return 0;
    const MfTrackInfo *t = ui_lib_borrow(ui_lib_find_path(b->playing_path));
    return t && !strcmp(album_name(t), it->arg) &&
           !strcmp(album_artist_name(t), it->arg2);
}

void browser_row_fill(BrowserUI *b, int row, UiListRow *out) {
    memset(out, 0, sizeof(*out));
    out->w = b->row_w;
    if (row < 0 || row >= b->rows.count) return;
    out->kind = (UiListRowKind)b->rows.kind[row];
    int ref = b->rows.ref[row];
    if (out->kind == UI_LROW_LETTER) {
        int s = -1 - ref;
        out->title[0] = (char)(s ? 'A' + s - 1 : '#');
        return;
    }
    if (out->kind == UI_LROW_LABEL) {
        snprintf(out->title, sizeof(out->title), "%s", TR(STR_BR_ALBUMS));
        return;
    }
    if (out->kind == UI_LROW_ALBUM) {
        const MfTrackInfo *t = ui_lib_borrow(item_index(b, -1 - ref));
        if (t) fill_album(out, t);
        return;
    }
    BrowserItem *it = browser_item(b, ref);
    snprintf(out->title, sizeof(out->title), "%s", it->title);
    snprintf(out->sub, sizeof(out->sub), "%s", it->sub);
    snprintf(out->value, sizeof(out->value), "%s", it->value);
    snprintf(out->icon, sizeof(out->icon), "%s", it->icon);
    out->chevron = it->chevron;
    out->playing = item_plays(b, it);
    const MfTrackInfo *t = ui_lib_borrow(browser_item_track(it));
    if (!t) return;
    if (out->kind == UI_LROW_TRACK) {
        /* Without a number in the file: the place in the album. */
        int first = row;
        while (first > 0 && browser_row_item(b, first - 1) >= 0) first--;
        fill_track(out, t, row - first);
        return;
    }
    browser_row_cover(out, t, browser_artist_image(it));
    if (b->lazy_rows) {
        char name[128];
        snprintf(out->sub, sizeof(out->sub), "%.126s · %.120s", it->sub,
                 i18n_localize(album_name(t), name, sizeof(name)));
        out->value[0] = 0;
    }
}
