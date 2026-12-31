/* artists.c - the Artists and Album Artists lists (whole library and Hi-Res).
 *
 * Artists has everybody credited on a track, Album Artists one entry per album
 * artist.  Both use the same code: every track yields one or more names, and
 * sorting the (name, track) pairs leaves each artist as one run.
 */
#include "frontends/lvgl/browser/internal.h"
#include "frontends/lvgl/ui/ui_sortname.h"

typedef struct {
    uint64_t prefix;    /* settles most comparisons without folding names */
    const char *name;   /* borrowed from the library row */
    int pos;            /* position in b->sort_buf, i.e. display order */
} Credit;

static int credit_cmp(const void *pa, const void *pb) {
    const Credit *a = pa, *b = pb;
    if (a->prefix != b->prefix) return a->prefix < b->prefix ? -1 : 1;
    int r = !strcmp(a->name, b->name) ? 0 : ui_lib_artist_cmp(a->name, b->name);
    return r ? r : (a->pos > b->pos) - (a->pos < b->pos);
}

static int name_count(const MfTrackInfo *t, int album_artists) {
    if (!t) return 0;
    if (album_artists || t->artist_count <= 0) return 1;
    return t->artist_count < MF_MAX_TRACK_ARTISTS ? t->artist_count
                                                  : MF_MAX_TRACK_ARTISTS;
}

static const char *name_at(const MfTrackInfo *t, int album_artists, int i) {
    if (album_artists) return album_artist_name(t);
    return t->artist_count > 0 && t->artists[i][0] ? t->artists[i]
                                                   : artist_name(t);
}

/* Sorted credits of the first `n` tracks in b->sort_buf; free() the result. */
static Credit *collect_credits(const BrowserUI *b, int n, int album_artists,
                               int *count) {
    int total = 0, k = 0;
    *count = 0;
    for (int i = 0; i < n; i++)
        total += name_count(ui_lib_borrow(b->sort_buf[i]), album_artists);
    Credit *c = total ? malloc((size_t)total * sizeof(*c)) : NULL;
    if (!c) return NULL;
    for (int i = 0; i < n; i++) {
        const MfTrackInfo *t = ui_lib_borrow(b->sort_buf[i]);
        int names = name_count(t, album_artists);
        for (int j = 0; j < names; j++)
            c[k++] = (Credit){ 0, name_at(t, album_artists, j), i };
    }
    /* Display order already keeps album artists together. */
    if (!album_artists) {
        for (int i = 0; i < k; i++)
            c[i].prefix = strcmp(c[i].name, UI_LIB_UNKNOWN_ARTIST)
                              ? ui_name_prefix(c[i].name) : UINT64_MAX;
        qsort(c, (size_t)k, sizeof(*c), credit_cmp);
    }
    *count = k;
    return c;
}

static int credit_run_end(const Credit *c, int n, int i) {
    int j = i + 1;
    while (j < n && !strcmp(c[j].name, c[i].name)) j++;
    return j;
}

int browser_count_artists(const BrowserUI *b, int n, int album_artists) {
    int count, artists = 0;
    Credit *c = collect_credits(b, n, album_artists, &count);
    for (int i = 0; i < count; artists++) i = credit_run_end(c, count, i);
    free(c);
    return artists;
}

void build_lib_artists(BrowserUI *b, int hires_only) {
    int count, artists = 0;
    int n = browser_lib_order(b, hires_only);
    Credit *c = collect_credits(b, n, b->page.album_artists, &count);
    char sub[64], val[32];
    for (int i = 0; i < count; artists++) {
        int end = credit_run_end(c, count, i), tracks = 0;
        /* The row's art when there is no artist image: prefer an album with a
         * cover file over one that may only have embedded art. */
        int art = -1;
        for (int j = i; j < end; j++) {
            /* The same name can be credited twice on one track. */
            if (j > i && c[j].pos == c[j - 1].pos) continue;
            int idx = b->sort_buf[c[j].pos];
            const MfTrackInfo *t = ui_lib_borrow(idx);
            if (art < 0 && t && t->cover[0]) art = idx;
            b->queue_buf[tracks++] = idx;
        }
        if (art < 0) art = b->queue_buf[0];
        snprintf(val, sizeof(val), TR(STR_BR_COUNT_ALBUMS),
                 browser_count_albums(b->queue_buf, tracks));
        item_add(b, IT_ARTIST, art, NULL, c[i].name, LV_SYMBOL_DIRECTORY,
                 album_artist_display(c[i].name), NULL, val, 1);
        i = end;
    }
    free(c);
    snprintf(sub, sizeof(sub), TR(hires_only ? STR_BR_COUNT_HIRES_ARTISTS
                                             : STR_BR_COUNT_ARTISTS), artists);
    set_section(b, sub);
    if (b->item_count == 0)
        set_empty(b, TR(hires_only ? STR_BR_EMPTY_NO_HIRES_ARTISTS
                                   : STR_BR_EMPTY_NOT_SCANNED));
}
