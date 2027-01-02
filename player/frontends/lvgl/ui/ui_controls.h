/* ui_controls.h - the controls every page shares: button, icon button, switch,
 * slider, progress bar, segmented choice, card and modal card.
 *
 * One implementation each.  A page chooses what a control says and where it
 * sits; colours, corners and inner sizes live here and in ui_theme.h.  Rows
 * and section labels are in ui_rows.h, the two-button dialog in ui_dialog.h.
 */
#ifndef PLAYER_UI_CONTROLS_H
#define PLAYER_UI_CONTROLS_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"

/* ---- buttons --------------------------------------------------------- */

typedef enum {
    UI_BTN_OUTLINE = 0,   /* 1 px line: the other way out, e.g. Cancel      */
    UI_BTN_ACCENT,        /* accent fill: the one thing this page is for    */
    UI_BTN_DANGER,        /* warning fill: deletes or resets something      */
    UI_BTN_TONAL,         /* raised fill: everything else, not on a card    */
} UiButtonKind;

/* Use UI_BUTTON_H (main) or UI_TOUCH (small) for `h`. */
lv_obj_t *ui_button(lv_obj_t *parent, int x, int y, int w, int h,
                    const char *text, const lv_font_t *font, UiButtonKind kind,
                    lv_event_cb_t cb, void *user);

/* Change the text (NULL keeps it), the kind and whether it can be pressed. */
void ui_button_set(lv_obj_t *btn, const char *text, UiButtonKind kind,
                   int disabled);

/* An icon with nothing around it.  The object is the touch target. */
lv_obj_t *ui_icon_button(lv_obj_t *parent, int x, int y, int w, int h,
                         const char *symbol, int icon_px, lv_color_t color,
                         lv_event_cb_t cb, void *user);

/* ---- switch, slider, progress ----------------------------------------- */

#define UI_SWITCH_W 72
#define UI_SWITCH_H 42

/* `cb` receives LV_EVENT_VALUE_CHANGED. */
lv_obj_t *ui_switch(lv_obj_t *parent, int x, int y, int checked,
                    lv_event_cb_t cb, void *user);

#define UI_SLIDER_H 32    /* knob; the track is centred in it */

/* (x, y) is the corner of the UI_SLIDER_H high box, `w` the track.  A range
 * that crosses zero fills from the middle. */
lv_obj_t *ui_slider(lv_obj_t *parent, int x, int y, int w, int min, int max,
                    int value);
void ui_slider_set_disabled(lv_obj_t *slider, int disabled);

/* An lv_bar with the range 0..1000.  `muted` is the quiet kind inside rows. */
lv_obj_t *ui_progress(lv_obj_t *parent, int x, int y, int w, int muted);

/* ---- segmented choice -------------------------------------------------- */

#define UI_SEGMENTED_MAX 6

typedef struct {
    lv_obj_t *item[UI_SEGMENTED_MAX];   /* user data: index */
    int count;
} UiSegmented;

void ui_segmented(UiSegmented *out, lv_obj_t *parent, int x, int y, int w,
                  int h, const char *const *texts, int count,
                  const lv_font_t *font, lv_event_cb_t cb, void *user);
void ui_segmented_select(UiSegmented *seg, int index);   /* -1: none */
/* One item, for a page that places its own. */
lv_obj_t *ui_segment(lv_obj_t *parent, int x, int y, int w, int h,
                     const char *text, const lv_font_t *font,
                     lv_event_cb_t cb, void *user);
void ui_segment_set(lv_obj_t *item, int selected);

/* ---- surfaces ----------------------------------------------------------- */

/* Raised surface without a border. */
lv_obj_t *ui_card(lv_obj_t *parent, int x, int y, int w, int h);

#define UI_MODAL_W (UI_SCREEN_W - 2 * UI_MARGIN)
#define UI_MODAL_PAD 24
#define UI_MODAL_INNER_W (UI_MODAL_W - 2 * UI_MODAL_PAD)

/* Scrim plus centred card, `h` high.  Returns the scrim; delete it to close.
 * `scrim_cb` may be NULL: then a tap outside does nothing. */
lv_obj_t *ui_modal(lv_obj_t *parent, int h, lv_event_cb_t scrim_cb, void *user,
                   lv_obj_t **card_out);

#endif /* PLAYER_UI_CONTROLS_H */
