/* order.c - display order for library track lists and their temporary queues.
 *
 * Albums group by the same identity the browser uses (album artist + album,
 * ADR-0019), then disc number, track number, title and path.  The exact
 * album/album-artist comparison is repeated after the case-insensitive one so
 * two albums that differ only in case stay contiguous; otherwise the album
 * run detection in the browser would split them.
 *
 * Folders deliberately do not use this ordering: they are a directory view and
 * sort by filename (browser/files.c).  See ADR-0039.
 */
#include "daemon/library/library.h"

#include <limits.h>
#include <string.h>
#include <strings.h>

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

static const char *album_artist_key(const LibraryTrack *t) {
    if (t->album_artist[0]) return t->album_artist;
    if (t->artist[0]) return t->artist;
    return LIBRARY_UNKNOWN_ARTIST;
}

int library_track_order_cmp(const LibraryTrack *a, const LibraryTrack *b) {
    if (a == b) return 0;
    if (!a) return -1;
    if (!b) return 1;

    int r = key_cmp(album_artist_key(a), album_artist_key(b),
                    LIBRARY_UNKNOWN_ARTIST);
    if (r) return r;

    const char *album_a = a->album[0] ? a->album : LIBRARY_UNKNOWN_ALBUM;
    const char *album_b = b->album[0] ? b->album : LIBRARY_UNKNOWN_ALBUM;
    r = key_cmp(album_a, album_b, LIBRARY_UNKNOWN_ALBUM);
    if (r) return r;

    int disc_a = a->disc_no > 0 ? a->disc_no : 1;
    int disc_b = b->disc_no > 0 ? b->disc_no : 1;
    if (disc_a != disc_b) return disc_a < disc_b ? -1 : 1;

    int track_a = a->track_no > 0 ? a->track_no : INT_MAX;
    int track_b = b->track_no > 0 ? b->track_no : INT_MAX;
    if (track_a != track_b) return track_a < track_b ? -1 : 1;

    const char *title_a = a->title[0] ? a->title : a->path;
    const char *title_b = b->title[0] ? b->title : b->path;
    r = text_cmp(title_a, title_b);
    if (r) return r;
    return strcmp(a->path, b->path);
}
