/* origin.c - remembers and reopens a page below an artist (see internal.h).
 *
 * arg   the artist; for an album page also the album and its album artist,
 *       separated by tabs (the saved queue holds one value per line)
 * arg2  "tracks" or "album" for the page below the artist, with
 *       "album-artist," in front when it was reached from Album Artists
 */
#include "frontends/lvgl/browser/internal.h"

#define BY_ALBUM_ARTIST "album-artist,"

void browser_origin_pack_artist(const BrowserUI *b, UiQueueOrigin *o) {
    const BrowserPage *p = &b->page;
    int album = p->type == BP_LIB_ALBUM || p->type == BP_LIB_HIRES_ALBUM;
    int hires = p->type == BP_LIB_HIRES_ALBUM ||
                p->type == BP_LIB_HIRES_ARTIST_TRACKS;
    o->kind = hires ? UI_QUEUE_ORIGIN_LIB_HIRES_ARTIST
                    : UI_QUEUE_ORIGIN_LIB_ARTIST;
    if (album && b->depth > 0)
        snprintf(o->arg, sizeof(o->arg), "%.127s\t%.127s\t%.127s",
                 b->stack[b->depth - 1].arg, p->arg, p->arg2);
    else
        snprintf(o->arg, sizeof(o->arg), "%s", p->arg);
    snprintf(o->arg2, sizeof(o->arg2), "%s%s",
             p->album_artists ? BY_ALBUM_ARTIST : "", album ? "album" : "tracks");
}

static void push(BrowserUI *b, int type, int album_artists) {
    b->stack[b->depth++] = (BrowserPage){ .type = type,
                                          .album_artists = album_artists };
}

void browser_origin_open_artist(BrowserUI *b, const UiQueueOrigin *o) {
    int hires = o->kind == UI_QUEUE_ORIGIN_LIB_HIRES_ARTIST;
    const char *below = o->arg2;
    size_t skip = strlen(BY_ALBUM_ARTIST);
    int by_album_artist = !strncmp(below, BY_ALBUM_ARTIST, skip);
    if (by_album_artist) below += skip;

    char arg[sizeof(o->arg)], *part[3] = { arg, NULL, NULL };
    snprintf(arg, sizeof(arg), "%s", o->arg);
    for (int i = 1; i < 3 && part[i - 1]; i++) {
        part[i] = strchr(part[i - 1], '\t');
        if (part[i]) *part[i]++ = 0;
    }

    push(b, BP_LIB_ROOT, 0);
    if (hires) push(b, BP_LIB_HIRES, 0);
    push(b, hires ? BP_LIB_HIRES_ARTISTS : BP_LIB_ARTISTS, by_album_artist);
    BrowserPage *p = &b->page;
    *p = (BrowserPage){ .type = hires ? BP_LIB_HIRES_ARTIST : BP_LIB_ARTIST,
                        .scroll_y = o->scroll_y,
                        .album_artists = by_album_artist };
    snprintf(p->arg, sizeof(p->arg), "%s", part[0]);
    if (!strcmp(below, "tracks")) {
        b->stack[b->depth++] = *p;
        p->type = hires ? BP_LIB_HIRES_ARTIST_TRACKS : BP_LIB_ARTIST_TRACKS;
    } else if (!strcmp(below, "album") && part[2]) {
        b->stack[b->depth++] = *p;
        p->type = hires ? BP_LIB_HIRES_ALBUM : BP_LIB_ALBUM;
        snprintf(p->arg, sizeof(p->arg), "%s", part[1]);
        snprintf(p->arg2, sizeof(p->arg2), "%.127s", part[2]);
        if (!by_album_artist)
            snprintf(p->credit, sizeof(p->credit), "%.127s", part[0]);
    }
    b->stack[b->depth - 1].scroll_y = o->parent_scroll_y;
}
