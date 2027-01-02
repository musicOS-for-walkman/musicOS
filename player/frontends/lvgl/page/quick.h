/* page_quick.h - the pull-up main menu.
 *
 * Sixth per-page slice.  It owned 9 PlayerUI fields (layer, header, label, two
 * grip widgets, tiles container and four 9-slot arrays) plus the tile grid
 * content and the scroll-enable rule for the mini state.  Three columns; the
 * compact viewport shows the Back row and the first six tiles.
 *
 * The user arranges and hides tiles (home_tiles.h).  Hidden ones move to a
 * second grid behind a More tile; both grids share the same container, so the
 * pull gesture, the scrolling and the GPU scene do not know the difference.
 *
 * The pull gesture stays in ui.c (it also moves the player layer and chooses
 * between compact/expanded/mini), so the menu takes the current pull value and
 * whether a drag is in progress.  Gesture hit-testing needs two containers, so
 * quick_menu_layer()/quick_menu_tiles() hand them out; nothing else leaks.
 */
#ifndef PLAYER_PAGE_QUICK_H
#define PLAYER_PAGE_QUICK_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/page/home_tiles.h"
#include "frontends/lvgl/ui/ui_fonts.h"

typedef struct QuickMenu QuickMenu;

typedef struct {
    /* A tile was tapped.  ui.c dispatches by index (settings/browser/usbdac/
     * bluetooth prototypes) so the menu holds no routing knowledge. */
    void (*on_tile)(void *ctx, int index);
    /* Press handler attached to every tile; owned by ui.c's gesture code. */
    lv_event_cb_t on_tile_press;
    void *tile_press_ctx;
    /* The handle at the top of the sheet was tapped. */
    void (*on_handle)(void *ctx);
    void *ctx;
} QuickMenuHooks;

QuickMenu *quick_menu_create(lv_obj_t *parent, const UiFonts *fonts,
                             const QuickMenuHooks *hooks);

/* Order and visibility of the tiles; a no-op when nothing changed. */
void quick_menu_set_layout(QuickMenu *m, const HomeTiles *layout);
/* Swap between the main grid and the hidden tiles.  Folding the menu away
 * returns to the main grid. */
void quick_menu_show_more(QuickMenu *m, int on);

/* Position, height, tile scroll gate and fade for the current pull value.
 * `moving` suppresses the scrollable flag while a drag or snap animation is in
 * flight so the list only scrolls once settled in mini. */
void quick_menu_set_pull(QuickMenu *m, double pull, int moving);

/* Enables or disables the tile list's own scrolling.  The gesture turns it off
 * when a drag starts on a tile so the list does not swallow the movement. */
void quick_menu_set_scrollable(QuickMenu *m, int on);

/* Container access for gesture hit-testing. */
lv_obj_t *quick_menu_layer(QuickMenu *m);
lv_obj_t *quick_menu_tiles(QuickMenu *m);

/* Library tile subtitle: number of tracks. */
void quick_menu_set_track_count(QuickMenu *m, int count);

/* Live status line under a tile (Bluetooth source, USB DAC, receiver).  The
 * menu keeps the text it was created with until the owner supplies a state,
 * and the setter is a no-op when the text is unchanged so the 1 s poll does
 * not invalidate the label every tick. */
void quick_menu_set_tile_sub(QuickMenu *m, int index, const char *text);

/* The icon takes the accent color while the thing behind the tile is on. */
void quick_menu_set_tile_on(QuickMenu *m, int index, int on);

/* Cover of the Back row, borrowed until the next call; NULL: an arrow. */
void quick_menu_set_cover(QuickMenu *m, const lv_image_dsc_t *dsc);

/* Tile title and icon (UI_ICON_AIRPLAY or a font symbol). */
const char *quick_menu_tile_name(int index);
const char *quick_menu_tile_symbol(int index);

/* The two looks of the handle and the individual tiles, for GPU scenes. */
lv_obj_t *quick_menu_grip(QuickMenu *m);
lv_obj_t *quick_menu_word(QuickMenu *m);
int quick_menu_tile_count(const QuickMenu *m);
lv_obj_t *quick_menu_tile(QuickMenu *m, int index);

void quick_menu_destroy(QuickMenu *m);

#endif /* PLAYER_PAGE_QUICK_H */
