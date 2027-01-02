/* ui_path_step.h - one step of the signal path: an icon on a vertical line,
 * what it is, what it does now and an arrow to where it is changed. */
#ifndef PLAYER_UI_PATH_STEP_H
#define PLAYER_UI_PATH_STEP_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"

typedef enum {
    UI_STEP_PLAIN = 0,    /* always there, such as the file */
    UI_STEP_ON,           /* changes the sound */
    UI_STEP_OFF,          /* could, but does nothing now */
} UiStepState;

/* The line above and below the icon. */
typedef enum { UI_PATH_NONE = 0, UI_PATH_CLEAN, UI_PATH_CHANGED } UiPathLine;

typedef struct {
    lv_obj_t *row;
    lv_obj_t *icon, *title, *sub, *value;
    lv_obj_t *up, *down;
    lv_obj_t *line;       /* below it; not under the last step */
} UiPathStep;

/* UI_ROW_L high, the full width. */
void ui_path_step(UiPathStep *out, lv_obj_t *parent, int y, const UiFonts *fonts,
                  const char *icon, const char *title, lv_event_cb_t cb, void *user);
void ui_path_step_set(UiPathStep *s, UiStepState state, const char *sub,
                      const char *value, UiPathLine above, UiPathLine below);

#endif /* PLAYER_UI_PATH_STEP_H */
