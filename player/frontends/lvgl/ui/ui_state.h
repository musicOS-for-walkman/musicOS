/* ui_state.h - a page that says one thing: off, not available, failed, or
 * connecting.  Both receiver modes (USB DAC, Bluetooth) use it. */
#ifndef PLAYER_UI_STATE_H
#define PLAYER_UI_STATE_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"

typedef struct {
    const char *icon;
    int warn;                 /* something went wrong: icon in C_WARN */
    const char *title;
    const char *text;
    const char *note;         /* quiet last line, NULL: none */
    const char *action;       /* main button, NULL: none */
    lv_event_cb_t action_cb;
    const char *close;        /* second button, NULL: none */
    lv_event_cb_t close_cb;
    void *user;
} UiStateParams;

/* `body` is an empty page body, UI_BODY_H high.  The text is centred above
 * the buttons, which sit at the bottom edge. */
void ui_state_page(lv_obj_t *body, const UiFonts *fonts,
                   const UiStateParams *p);

/* A spinner, what is being connected, and the steps; `done` are behind us. */
void ui_steps_page(lv_obj_t *body, const UiFonts *fonts, const char *title,
                   const char *sub, const char *const *steps, int count,
                   int done);

#endif /* PLAYER_UI_STATE_H */
