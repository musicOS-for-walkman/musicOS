/* page_cover.h - the album-art tile on the player screen.
 *
 * Fourth per-page slice.  It owns the 8 PlayerUI fields (frame, disc, rule,
 * mark, image, decoded pixel buffer, image descriptor) and the geometric
 * layout that scales with the pull gesture (UI_COVER_MINI ..
 * UI_COVER_EXPANDED).
 *
 * It deliberately knows nothing about the library: ui.c decides which track is
 * playing and hands over a decoded image (cover_load_image) or clears the tile.
 * The empty state is the same grey tile + note icon the playlist rows use.
 */
#ifndef PLAYER_PAGE_COVER_H
#define PLAYER_PAGE_COVER_H

#include "lvgl/lvgl.h"
#include <stdint.h>

typedef struct CoverArt CoverArt;

/* `size` is the compact size; the gesture rescales it via cover_art_layout(). */
CoverArt *cover_art_create(lv_obj_t *parent, int x, int y, int size);

/* Rescales the frame and every element inside it. */
void cover_art_layout(CoverArt *c, int size);

/* Takes ownership of `data` (freed by cover_art_clear/cover_art_destroy) and
 * copies the descriptor, exactly as cover_load_image produced them. */
void cover_art_set_image(CoverArt *c, uint8_t *data, const lv_image_dsc_t *dsc);

/* Back to the empty (grey + note) state.  Safe when no image is set. */
void cover_art_clear(CoverArt *c);

/* Long-press on the album-art tile (compact/expanded player).  The callback
 * gets the player context from `user`; there is no click action. */
void cover_art_set_long_press_cb(CoverArt *c, lv_event_cb_t cb, void *user);

/* Root frame, for GPU scenes that snapshot the tile. */
lv_obj_t *cover_art_obj(const CoverArt *c);
/* Borrowed descriptor for the active cover image, or NULL when showing the
 * placeholder.  Valid until the next cover_art_clear() / cover_art_set_image(). */
const lv_image_dsc_t *cover_art_dsc(const CoverArt *c);
/* The same, averaged down to UI_COVER_COMPACT: for anything that small. */
const lv_image_dsc_t *cover_art_small_dsc(const CoverArt *c);
/* Bumped whenever the artwork or placeholder changes (async cover load). */
unsigned cover_art_version(const CoverArt *c);

/* Snapshot the tile at `size` (filled with the current art/placeholder), then
 * restore the live layout.  Used by GPU scenes so the expanded 448 px state
 * does not need a fresh raster as the pull animation grows it. */
lv_draw_buf_t *cover_art_snapshot(CoverArt *c, int size);

void cover_art_destroy(CoverArt *c);

#endif /* PLAYER_PAGE_COVER_H */
