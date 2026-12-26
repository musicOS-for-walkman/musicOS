/* ui/ui_dialog.c - see ui_dialog.h. */
#include "frontends/lvgl/ui/ui_dialog.h"
#include "shared/i18n.h"

#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#define DIALOG_CARD_W 400
#define DIALOG_TEXT_W 352
#define DIALOG_TEXT_X 24
#define DIALOG_BTN_W 168
#define DIALOG_BTN_H 48
#define DIALOG_BTN_Y_GAP 24

void ui_dialog_stop_cb(lv_event_t *e) {
    lv_event_stop_bubbling(e);
}

static void dialog_relayout(UiDialog *d, int card_y_param, int body_h_param) {
    if (!d || !d->card || !d->body) return;

    lv_obj_update_layout(d->body);
    /* lv_obj_get_height() is physical; the layout constants below are design
     * units and every setter re-applies ui_sz() (P1-06). */
    int body_h = body_h_param > 0 ? body_h_param
                                  : (int)ui_un(lv_obj_get_height(d->body));
    int buttons_y = 70 + body_h + DIALOG_BTN_Y_GAP;
    int card_h = buttons_y + DIALOG_BTN_H + DIALOG_BTN_Y_GAP;

    int card_y;
    if (card_y_param > 0) {
        card_y = card_y_param;
    } else {
        /* Centre on the content area.  UI_PANEL_EXTRA is the WM1A's 54 extra
         * rows; both pages centre against the 800 px profile. */
        int center = 258 + UI_PANEL_EXTRA / 2 + 236 / 2;
        card_y = center - card_h / 2;
    }
    if (card_y < 16) card_y = 16;
    if (card_y + card_h > UI_CONTENT_H - 16) card_y = UI_CONTENT_H - 16 - card_h;
    if (card_y < 16) card_y = 16;

    lv_obj_set_y(d->card, card_y);
    lv_obj_set_height(d->card, card_h);
    lv_obj_set_y(d->cancel, buttons_y);
    lv_obj_set_y(d->ok, buttons_y);
}

void ui_dialog_create(UiDialog *out, lv_obj_t *parent, const UiFonts *fonts,
                      const UiDialogParams *p) {
    if (!out || !parent || !p || !fonts) return;
    *out = (UiDialog){0};

    lv_obj_t *shade = ui_obj_new(parent, 0, 0, UI_SCREEN_W, UI_CONTENT_H);
    lv_obj_set_style_bg_color(shade, C_SCRIM, 0);
    lv_obj_set_style_bg_opa(shade, LV_OPA_70, 0);
    lv_obj_add_flag(shade, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(shade);
    lv_obj_add_event_cb(shade, p->cancel_cb, LV_EVENT_CLICKED, p->user);
    out->shade = shade;

    lv_obj_t *card = ui_obj_new(shade, (UI_SCREEN_W - DIALOG_CARD_W) / 2,
                                p->card_y ? p->card_y : 258 + UI_PANEL_EXTRA / 2,
                                DIALOG_CARD_W, p->card_h ? p->card_h : 236);
    lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(card);
    /* A click on the card must not reach the scrim, or reading the text would
     * close the dialog. */
    lv_obj_add_event_cb(card, ui_dialog_stop_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_set_style_bg_color(card, C_ELEV, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, C_LINE, 0);
    lv_obj_set_style_border_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 6, 0);
    out->card = card;

    out->title = ui_label_new(card, p->title ? p->title : "", fonts->text_lg,
                              C_STRONG, DIALOG_TEXT_X, 24);
    ui_label_dot(out->title, DIALOG_TEXT_W, 34, LV_TEXT_ALIGN_LEFT);

    out->body = ui_label_new(card, "", fonts->text_sm, C_MUTED, DIALOG_TEXT_X, 70);
    lv_label_set_long_mode(out->body, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(out->body, DIALOG_TEXT_W);
    lv_obj_set_height(out->body, p->body_h > 0 ? p->body_h : LV_SIZE_CONTENT);
    lv_obj_set_style_text_align(out->body, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_set_style_text_line_space(out->body, 6, 0);

    out->cancel = ui_button(card, DIALOG_TEXT_X, 160, DIALOG_BTN_W, DIALOG_BTN_H,
                            p->cancel_text ? p->cancel_text : TR(STR_CANCEL),
                            fonts->text_base, UI_BTN_OUTLINE, p->cancel_cb,
                            p->user);
    out->ok = ui_button(card, DIALOG_TEXT_X + DIALOG_BTN_W + 16, 160,
                        DIALOG_BTN_W, DIALOG_BTN_H,
                        p->ok_text ? p->ok_text : TR(STR_OK), fonts->text_base,
                        p->ok_danger ? UI_BTN_DANGER : UI_BTN_ACCENT, p->ok_cb,
                        p->user);

    ui_set_hidden(shade, 1);
}

void ui_dialog_hide(UiDialog *d) {
    if (d && d->shade) ui_set_hidden(d->shade, 1);
}

void ui_dialog_show(UiDialog *d, const char *title, const char *body) {
    if (!d || !d->shade) return;
    ui_set_hidden(d->shade, 0);
    if (title) lv_label_set_text(d->title, title);
    if (body) lv_label_set_text(d->body, body);
    dialog_relayout(d, 0, 0);
    lv_obj_move_foreground(d->shade);
}
