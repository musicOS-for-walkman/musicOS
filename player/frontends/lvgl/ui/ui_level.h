/* ui_level.h - the two scales of the volume page.
 *
 * Both draw themselves in one object each: sixty ticks or sixteen cells as
 * objects of their own would cost a layout for every step of the volume.
 */
#ifndef PLAYER_UI_LEVEL_H
#define PLAYER_UI_LEVEL_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"

/* ---- volume scale ------------------------------------------------------ */

#define UI_VSCALE_W 128

typedef struct UiVolumeScale UiVolumeScale;

/* Vertical, 0..`max`, a tick for every second step and a number for every
 * twentieth.  `cb` gets LV_EVENT_VALUE_CHANGED while a finger moves the cap.
 * Freed with its object. */
UiVolumeScale *ui_vscale_new(lv_obj_t *parent, int x, int y, int h, int max,
                             const UiFonts *fonts, lv_event_cb_t cb, void *user);
lv_obj_t *ui_vscale_obj(const UiVolumeScale *s);
void ui_vscale_set_height(UiVolumeScale *s, int h);
void ui_vscale_set(UiVolumeScale *s, int value);   /* not while it is held */
int  ui_vscale_value(const UiVolumeScale *s);
int  ui_vscale_held(const UiVolumeScale *s);
/* The quiet look: something else has the volume keys. */
void ui_vscale_set_dim(UiVolumeScale *s, int dim);

/* ---- level meter ------------------------------------------------------- */

#define UI_METER_CELLS 16
#define UI_METER_W     (UI_METER_CELLS * 12 + (UI_METER_CELLS - 1) * 4)
#define UI_METER_H     28

lv_obj_t *ui_meter_new(lv_obj_t *parent, int x, int y);
/* 0..UI_METER_CELLS; redraws only the cells that change. */
void ui_meter_set(lv_obj_t *meter, int cells);

#endif /* PLAYER_UI_LEVEL_H */
