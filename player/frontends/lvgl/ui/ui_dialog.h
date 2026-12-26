/* ui/ui_dialog.h - the two-button modal card.
 *
 * The USB DAC page, the Bluetooth receiver page, Settings and the power page
 * each built the same scrim + elevated card + title + wrapped body + cancel/ok
 * row by hand (btsink/shell.c:84, usbdac/shell.c:199, ...).  They drifted: one
 * copy re-measured the wrapped body and grew the card so a long device name did
 * not clip, the other pinned a 64 px body and clipped it; one click-through the
 * scrim closed the dialog, another did not.
 *
 * The geometry below is the shared one (400 px card, 352 px text column,
 * 168x48 buttons), which is what both pages ended up with after their last
 * tune-up.  Pages keep their own state: the helper only owns the widgets.
 *
 * Layout produced:
 *
 *   shade  (0, 0, UI_SCREEN_W x UI_CONTENT_H)  C_SCRIM 70%, clickable
 *     card (x, y, 400 x auto|card_h)           C_ELEV, 1 px C_LINE, r6
 *       title (24, 24, 352)                    text_lg, C_STRONG
 *       body  (24, 70, 352 x auto|body_h)      text_sm, C_MUTED, wrapped
 *       cancel (24, y, 168x48)                 UI_BTN_OUTLINE
 *       ok     (208, y, 168x48)                UI_BTN_ACCENT / UI_BTN_DANGER
 */
#ifndef PLAYER_UI_UI_DIALOG_H
#define PLAYER_UI_UI_DIALOG_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"

typedef struct {
    const char *title;
    const char *cancel_text;
    const char *ok_text;
    /* 1: the ok button uses the destructive style (C_WARN fill). */
    int ok_danger;
    /* Both receive the click on the button; `cancel_cb` also receives clicks on
     * the scrim, so tapping outside closes the dialog. */
    lv_event_cb_t cancel_cb;
    lv_event_cb_t ok_cb;
    void *user;

    int card_y;      /* design units; 0 = vertically centred on the content area */
    int card_h;      /* 0 = grow around the wrapped body */
    int body_h;      /* 0 = size to the wrapped text */
} UiDialogParams;

typedef struct {
    lv_obj_t *shade;
    lv_obj_t *card;
    lv_obj_t *title;
    lv_obj_t *body;
    lv_obj_t *cancel;
    lv_obj_t *ok;
} UiDialog;

void ui_dialog_create(UiDialog *out, lv_obj_t *parent, const UiFonts *fonts,
                      const UiDialogParams *p);

/* Click handler that swallows the event: the card uses it so a tap on the text
 * does not bubble to the scrim and close the dialog. */
void ui_dialog_stop_cb(lv_event_t *e);

void ui_dialog_hide(UiDialog *d);

/* Show with (possibly new) text.  Unhides first, because LVGL skips layout of
 * hidden subtrees and the body height is measured from the wrapped text, then
 * re-centres the card and raises it above the page. */
void ui_dialog_show(UiDialog *d, const char *title, const char *body);

#endif /* PLAYER_UI_UI_DIALOG_H */
