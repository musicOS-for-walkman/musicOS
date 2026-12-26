/* page_quick.h - the pull-up main menu (10 tiles).
 *
 * Sixth per-page slice.  It owned 9 PlayerUI fields (layer, header, label, two
 * grip widgets, tiles container and four 9-slot arrays) plus the tile grid
 * content and the scroll-enable rule for the mini state.  The 2026-10-28
 * visualizer entry made the grid ten tiles; the first six still fill the
 * compact viewport (播放列表 / 音乐库 / 文件 / 蓝牙 / 可视化 / 设置).
 *
 * The pull gesture stays in ui.c (it also moves the player layer and chooses
 * between compact/expanded/mini), so the menu takes the current pull value and
 * whether a drag is in progress.  Gesture hit-testing needs two containers, so
 * quick_menu_layer()/quick_menu_tiles() hand them out; nothing else leaks.
 */
#ifndef PLAYER_PAGE_QUICK_H
#define PLAYER_PAGE_QUICK_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"

typedef struct QuickMenu QuickMenu;

typedef struct {
    /* A tile was tapped.  ui.c dispatches by index (settings/browser/usbdac/
     * bluetooth prototypes) so the menu holds no routing knowledge. */
    void (*on_tile)(void *ctx, int index);
    /* Press handler attached to every tile; owned by ui.c's gesture code. */
    lv_event_cb_t on_tile_press;
    void *tile_press_ctx;
    void *ctx;
} QuickMenuHooks;

QuickMenu *quick_menu_create(lv_obj_t *parent, const UiFonts *fonts,
                             const QuickMenuHooks *hooks);

/* Position, height, tile scroll gate and fade for the current pull value.
 * `dragging` suppresses the scrollable flag mid-gesture: enabling it while the
 * menu is still travelling scrolls the rows and leaves a gap under the header. */
void quick_menu_set_pull(QuickMenu *m, double pull, int dragging);

/* Enables or disables the tile list's own scrolling.  The gesture turns it off
 * when a drag starts on a tile so the list does not swallow the movement. */
void quick_menu_set_scrollable(QuickMenu *m, int on);

/* Container access for gesture hit-testing. */
lv_obj_t *quick_menu_layer(QuickMenu *m);
lv_obj_t *quick_menu_tiles(QuickMenu *m);

/* "音乐库" tile subtitle: number of tracks. */
void quick_menu_set_track_count(QuickMenu *m, int count);

/* Live status line under a tile (Bluetooth source, USB DAC, receiver).  The
 * menu keeps the text it was created with until the owner supplies a state,
 * and the setter is a no-op when the text is unchanged so the 1 s poll does
 * not invalidate the label every tick. */
void quick_menu_set_tile_sub(QuickMenu *m, int index, const char *text);

/* Tile title, for the prototype toast fallback. */
const char *quick_menu_tile_name(const QuickMenu *m, int index);

/* Header strip and individual tiles, for GPU scenes. */
lv_obj_t *quick_menu_header(QuickMenu *m);
int quick_menu_tile_count(const QuickMenu *m);
lv_obj_t *quick_menu_tile(QuickMenu *m, int index);

void quick_menu_destroy(QuickMenu *m);

#endif /* PLAYER_PAGE_QUICK_H */
