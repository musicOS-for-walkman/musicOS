/* ui/ui_dialog.h - the two-button modal card.
 *
 * The USB DAC page, the Bluetooth receiver page, Settings and the power page
 * each built the same scrim + elevated card + title + wrapped body + cancel/ok
 * row by hand (btsink/shell.c:84, usbdac/shell.c:199, ...).  They drifted: one
 * copy re-measured the wrapped body and grew the card so a long device name did
 * not clip, the other pinned a 64 px body and clipped it; one click-through the
 * scrim closed the dialog, another did not.
 *
 * The geometry is the shared ui_modal() card: as wide as the page margins, the
 * text wrapped in between, the buttons side by side, or below each other when
 * a text needs the room.  Pages keep their own state: the helper only owns the
 * widgets.
 *
 * ui_choice_open() is the same card for any number of answers, made when it is
 * needed and deleted to close it.
 */
#ifndef PLAYER_UI_UI_DIALOG_H
#define PLAYER_UI_UI_DIALOG_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_controls.h"
#include "frontends/lvgl/ui/ui_fonts.h"

typedef struct {
    const char *title;
    const char *cancel_text;
    const char *ok_text;
    /* 1: the ok button uses the destructive style (C_WARN fill). */
    int ok_danger;
    /* 1: tapping the scrim does not invoke cancel_cb (use when cancel has a
     * destructive side effect such as deleting a pending file). */
    int no_scrim_cancel;
    /* Both receive the click on the button; `cancel_cb` also receives clicks on
     * the scrim unless `no_scrim_cancel` is set. */
    lv_event_cb_t cancel_cb;
    lv_event_cb_t ok_cb;
    void *user;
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

/* Update button captions and ok-button emphasis dynamically (e.g. when one
 * modal serves both install and destructive uninstall prompts). */
void ui_dialog_set_buttons(UiDialog *d, const char *cancel_text,
                           const char *ok_text, int ok_danger);

/* Show with (possibly new) text.  Unhides first, because LVGL skips layout of
 * hidden subtrees and the body height is measured from the wrapped text, then
 * re-centres the card and raises it above the page. */
void ui_dialog_show(UiDialog *d, const char *title, const char *body);

#define UI_CHOICE_MAX 7

typedef struct {
    const char *text;
    UiButtonKind kind;
    lv_event_cb_t cb;
    void *data;          /* user data of the button object */
} UiChoice;

/* Returns the scrim.  `body` and `scrim_cb` may be NULL. */
lv_obj_t *ui_choice_open(lv_obj_t *parent, const UiFonts *fonts,
                         const char *title, const char *body,
                         const UiChoice *choices, int count,
                         lv_event_cb_t scrim_cb, void *user);

#endif /* PLAYER_UI_UI_DIALOG_H */
