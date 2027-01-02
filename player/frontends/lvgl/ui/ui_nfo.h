/* ui_nfo.h - reads album.nfo and artist.nfo, the small XML files that Kodi,
 * Jellyfin and other media managers leave beside the music.
 *
 * Only the elements right below <album> or <artist> count, so a track list or
 * an artwork list inside does not get in the way.  The files come from other
 * programs: anything broken or too large reads as "nothing there".
 */
#ifndef PLAYER_UI_NFO_H
#define PLAYER_UI_NFO_H

#include <stddef.h>

typedef struct {
    char *text;             /* paragraphs, one per line; NULL = none */
    char genre[160];        /* "Rock, Pop" */
    char label[96];
    int year, month, day;   /* 0 = unknown */
} UiNfo;

/* `root` is "album" or "artist".  Returns 0 when the file is one and says
 * something; `out` is always valid afterwards. */
int ui_nfo_load(const char *path, const char *root, UiNfo *out);
int ui_nfo_parse(const char *xml, size_t n, const char *root, UiNfo *out);
void ui_nfo_free(UiNfo *nfo);

#endif /* PLAYER_UI_NFO_H */
