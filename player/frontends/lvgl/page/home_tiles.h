/* home_tiles.h - order and visibility of the main-menu tiles.
 *
 * Pure data, no LVGL.  The user arranges one list of tiles and may hide any of
 * them (Settings > Display > Main Menu Tiles).  A hidden tile always stays
 * reachable:
 *   none hidden      the grid holds every tile, no More tile
 *   one hidden       that tile takes the last place, where More would be
 *   two or more      More is last and opens a second grid with the hidden ones
 */
#ifndef PLAYER_HOME_TILES_H
#define PLAYER_HOME_TILES_H

#include <stddef.h>

/* Tile identities.  0..12 are the numbers ui.c routes by. */
#define QUICK_TILE_BACK 12   /* "Back to ...": where the queue was picked */
#define HOME_TILE_COUNT 13   /* tiles the user can arrange */
#define QUICK_TILE_MORE 13   /* opens the hidden tiles */
#define QUICK_TILE_MAIN 14   /* first tile there: back to the main menu */
#define QUICK_TILE_SLOTS 15

/* Longest text home_tiles_format() writes, with the terminator. */
#define HOME_TILES_TEXT 128

typedef struct {
    unsigned char order[HOME_TILE_COUNT];   /* tile ids, first to last */
    unsigned char hidden[HOME_TILE_COUNT];  /* by tile id */
} HomeTiles;

void home_tiles_default(HomeTiles *t);
int  home_tiles_equal(const HomeTiles *a, const HomeTiles *b);
int  home_tiles_hidden_count(const HomeTiles *t);

/* Move the tile at place `from` to place `to`; the ones between shift. */
void home_tiles_move(HomeTiles *t, int from, int to);

/* Stored form: names in order, a leading '-' marks a hidden tile, for example
 * "back,library,-files".  Parsing skips unknown and repeated names and appends
 * tiles the text does not mention, shown, so any text gives a full menu. */
void home_tiles_format(const HomeTiles *t, char *buf, size_t cap);
void home_tiles_parse(HomeTiles *t, const char *text);

/* Tile ids of the main grid / the More grid in display order; returns how
 * many.  The More grid is empty while fewer than two tiles are hidden. */
int  home_tiles_main(const HomeTiles *t, unsigned char out[QUICK_TILE_SLOTS]);
int  home_tiles_more(const HomeTiles *t, unsigned char out[QUICK_TILE_SLOTS]);

#endif /* PLAYER_HOME_TILES_H */
