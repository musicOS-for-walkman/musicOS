/* ui_tick_ring.h - progress as a ring of a hundred ticks, one per percent.
 *
 * While work goes on a soft light travels around it once in ten seconds.  Each
 * step redraws only the few ticks it touches. */
#ifndef PLAYER_UI_TICK_RING_H
#define PLAYER_UI_TICK_RING_H

#include "lvgl/lvgl.h"

#define UI_TICK_RING 320    /* width and height */

typedef enum {
    UI_RING_RUN = 0,
    UI_RING_DONE,           /* full, with a check in the middle */
    UI_RING_STOPPED,        /* quiet colours */
} UiRingKind;

lv_obj_t *ui_tick_ring(lv_obj_t *parent, int x, int y);
void ui_tick_ring_set(lv_obj_t *ring, int percent, UiRingKind kind, int moving);

#endif /* PLAYER_UI_TICK_RING_H */
