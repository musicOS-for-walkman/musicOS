/* ui/ui_dialog.c - see ui_dialog.h. */
#include "frontends/lvgl/ui/ui_dialog.h"
#include "shared/i18n.h"

#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#define TITLE_GAP 10
#define BTN_W     ((UI_MODAL_INNER_W - UI_GAP) / 2)
#define BTN_PAD   12

void ui_dialog_stop_cb(lv_event_t *e) {
    lv_event_stop_bubbling(e);
}

static lv_obj_t *wrapped(lv_obj_t *card, const char *text,
                         const lv_font_t *font, lv_color_t color) {
    lv_obj_t *l = ui_label_new(card, text, font, color, UI_MODAL_PAD, 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, UI_MODAL_INNER_W);
    return l;
}

static int height_of(lv_obj_t *o) {
    lv_obj_update_layout(o);
    return ui_un((int)lv_obj_get_height(o));
}

/* Two answers sit side by side unless one of the texts needs more room. */
static int side_by_side(lv_obj_t *const *btn, int count) {
    if (count != 2) return 0;
    for (int i = 0; i < count; i++) {
        lv_obj_t *l = lv_obj_get_child(btn[i], 0);
        lv_obj_update_layout(l);
        if (ui_un((int)lv_obj_get_width(l)) > BTN_W - 2 * BTN_PAD) return 0;
    }
    return 1;
}

/* Place title, text and buttons under each other and centre the card. */
static void layout(lv_obj_t *card, lv_obj_t *title, lv_obj_t *body,
                   lv_obj_t *const *btn, int count) {
    int y = UI_MODAL_PAD;
    lv_obj_set_y(title, y);
    y += height_of(title);
    if (body && lv_label_get_text(body)[0]) {
        lv_obj_set_y(body, y + TITLE_GAP);
        y += TITLE_GAP + height_of(body);
    }
    y += UI_MODAL_PAD;

    if (side_by_side(btn, count)) {
        for (int i = 0; i < count; i++) {
            lv_obj_set_size(btn[i], BTN_W, UI_BUTTON_H);
            lv_obj_set_pos(btn[i], UI_MODAL_PAD + i * (BTN_W + UI_GAP), y);
        }
        y += UI_BUTTON_H;
    } else {
        for (int i = 0; i < count; i++) {
            lv_obj_set_size(btn[i], UI_MODAL_INNER_W, UI_TOUCH);
            lv_obj_set_pos(btn[i], UI_MODAL_PAD, y);
            y += UI_TOUCH + (i + 1 < count ? UI_GAP : 0);
        }
    }
    y += UI_MODAL_PAD;
    lv_obj_set_height(card, y);
    lv_obj_set_y(card, UI_CENTER_Y(y));
}

void ui_dialog_create(UiDialog *out, lv_obj_t *parent, const UiFonts *fonts,
                      const UiDialogParams *p) {
    if (!out || !parent || !p || !fonts) return;
    *out = (UiDialog){0};
    out->shade = ui_modal(parent, 300, p->no_scrim_cancel ? NULL : p->cancel_cb,
                          p->user, &out->card);
    out->title = wrapped(out->card, p->title ? p->title : "", fonts->text_lg,
                         C_STRONG);
    out->body = wrapped(out->card, "", fonts->text_base, C_MUTED);
    lv_obj_set_style_text_line_space(out->body, 4, 0);
    out->cancel = ui_button(out->card, 0, 0, BTN_W, UI_BUTTON_H,
                            p->cancel_text ? p->cancel_text : TR(STR_CANCEL),
                            fonts->text_md, UI_BTN_OUTLINE, p->cancel_cb,
                            p->user);
    out->ok = ui_button(out->card, 0, 0, BTN_W, UI_BUTTON_H,
                        p->ok_text ? p->ok_text : TR(STR_OK), fonts->text_md,
                        p->ok_danger ? UI_BTN_DANGER : UI_BTN_ACCENT, p->ok_cb,
                        p->user);
    ui_set_hidden(out->shade, 1);
}

void ui_dialog_set_buttons(UiDialog *d, const char *cancel_text,
                           const char *ok_text, int ok_danger) {
    if (!d) return;
    ui_button_set(d->cancel, cancel_text, UI_BTN_OUTLINE, 0);
    ui_button_set(d->ok, ok_text, ok_danger ? UI_BTN_DANGER : UI_BTN_ACCENT, 0);
}

void ui_dialog_hide(UiDialog *d) {
    if (d && d->shade) ui_set_hidden(d->shade, 1);
}

void ui_dialog_show(UiDialog *d, const char *title, const char *body) {
    if (!d || !d->shade) return;
    ui_set_hidden(d->shade, 0);
    if (title) lv_label_set_text(d->title, title);
    if (body) lv_label_set_text(d->body, body);
    lv_obj_t *btn[2] = { d->cancel, d->ok };
    layout(d->card, d->title, d->body, btn, 2);
    lv_obj_move_foreground(d->shade);
}

lv_obj_t *ui_choice_open(lv_obj_t *parent, const UiFonts *fonts,
                         const char *title, const char *body,
                         const UiChoice *choices, int count,
                         lv_event_cb_t scrim_cb, void *user) {
    lv_obj_t *card, *btn[UI_CHOICE_MAX];
    if (count > UI_CHOICE_MAX) count = UI_CHOICE_MAX;
    lv_obj_t *shade = ui_modal(parent, 300, scrim_cb, user, &card);
    lv_obj_t *t = wrapped(card, title, fonts->text_lg, C_STRONG);
    lv_obj_t *b = body ? wrapped(card, body, fonts->text_base, C_MUTED) : NULL;
    if (b) lv_obj_set_style_text_line_space(b, 4, 0);
    for (int i = 0; i < count; i++) {
        btn[i] = ui_button(card, 0, 0, UI_MODAL_INNER_W, UI_TOUCH,
                           choices[i].text, fonts->text_md, choices[i].kind,
                           choices[i].cb, user);
        lv_obj_set_user_data(btn[i], choices[i].data);
    }
    layout(card, t, b, btn, count);
    return shade;
}
