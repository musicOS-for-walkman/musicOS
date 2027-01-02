/* collection.c - the album, artist or playlist behind a page: its facts line
 * and its cover (shown by page_top.c).
 *
 * See internal.h for the state shared with browser.c.
 */
#include "frontends/lvgl/browser/internal.h"

/* "9 tracks - 38 min" for the first `n` tracks of sort_buf. */
void browser_set_facts(BrowserUI *b, int n) {
    int64_t ms = 0;
    for (int i = 0; i < n; i++) {
        const MfTrackInfo *t = ui_lib_borrow(b->sort_buf[i]);
        if (t) ms += t->duration_ms;
    }
    int min = (int)((ms + 30000) / 60000);
    char time[48] = "", text[96];
    if (min >= 60)
        snprintf(time, sizeof(time), TR(STR_BR_DUR_H_MIN_FMT), min / 60, min % 60);
    else if (ms > 0)
        snprintf(time, sizeof(time), TR(STR_DUR_MIN_FMT), min ? min : 1);
    snprintf(text, sizeof(text), "%s%s%s", browser_tracks_text(n),
             time[0] ? " · " : "", time);
    set_section(b, text);
}

void browser_collection_cover(BrowserUI *b, UiListRow *out) {
    const MfTrackInfo *t = NULL;
    BrowserItem artist = { .type = IT_ARTIST, .index = -1 };
    /* The first track with a cover file, else the first one. */
    for (int i = 0; i < b->item_count && !(t && t->cover[0]); i++) {
        int idx = browser_item_track(browser_item(b, i));
        const MfTrackInfo *next = ui_lib_borrow(idx);
        if (!next || (t && !next->cover[0])) continue;
        t = next;
        artist.index = idx;
    }
    if (!t) return;
    const char *image = "";
    if (browser_page_is_artist(b) || b->page.type == BP_LIB_ARTIST_TRACKS ||
        b->page.type == BP_LIB_HIRES_ARTIST_TRACKS) {
        snprintf(artist.arg, sizeof(artist.arg), "%.127s", b->page.arg);
        image = browser_artist_image(&artist);
    }
    browser_row_cover(out, t, image);
}
