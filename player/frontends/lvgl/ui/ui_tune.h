/* ui_tune.h - name, slider and value on one line, for settings that are heard
 * or seen while they move and sit in groups of three or four.
 *   |24| name |16| ----o---- |16| value |24|
 */
#ifndef PLAYER_UI_TUNE_H
#define PLAYER_UI_TUNE_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"

#define UI_TUNE_H      64
#define UI_TUNE_NAME   78    /* short names, no exact entry   */
#define UI_TUNE_NAME_L 108   /* long names, e.g. "Frequency"  */

typedef struct {
    lv_obj_t *row;
    lv_obj_t *name;
    lv_obj_t *slider;    /* LV_EVENT_VALUE_CHANGED goes to `slide_cb` */
    lv_obj_t *value;
    lv_obj_t *hit;       /* NULL without `value_cb` */
} UiTune;

/* With `value_cb` the value is underlined and a tap on it calls back. */
UiTune ui_tune(lv_obj_t *parent, int y, const UiFonts *fonts, const char *name,
               int name_w, int min, int max, lv_event_cb_t slide_cb,
               lv_event_cb_t value_cb, void *user);

/* Shows `v`; does nothing when nothing changed.  `off` greys it out. */
void ui_tune_set(UiTune *t, int v, const char *text, int off);

#endif /* PLAYER_UI_TUNE_H */
