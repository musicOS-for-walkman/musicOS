#include "frontends/lvgl/usbdac/internal.h"
#include "shared/i18n.h"

const int BUF_PRESETS[5] = { 10, 20, 40, 80, 160 };
const int SCOPE_PRESETS[6] = { 1, 5, 20, 50, 100, 200 };

/* ------------------------------------------------------------------ */
/* shell                                                               */
/* ------------------------------------------------------------------ */

void usbdac_settings_hide(UsbDacUI *u) {
    if (u && u->settings) ui_set_hidden(u->settings, 1);
}

void usbdac_settings_hide_cb(lv_event_t *e) {
    usbdac_settings_hide((UsbDacUI *)lv_event_get_user_data(e));
}

void usbdac_settings_shade_cb(lv_event_t *e) {
    usbdac_settings_hide((UsbDacUI *)lv_event_get_user_data(e));
}

void usbdac_settings_card_cb(lv_event_t *e) {
    lv_event_stop_bubbling(e);
}

void usbdac_chip_style(lv_obj_t *chip, int selected) {
    if (!chip) return;
    lv_obj_set_style_bg_color(chip, C_ACCENT, 0);
    lv_obj_set_style_bg_opa(chip, selected ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_color(chip, selected ? C_ACCENT : C_LINE, 0);
    lv_obj_t *l = lv_obj_get_child(chip, 0);
    if (l) lv_obj_set_style_text_color(l, selected ? C_BG : C_TEXT, 0);
}

lv_obj_t *make_chip(UsbDacUI *u, lv_obj_t *parent, int x, int y,
                           const char *text, lv_event_cb_t cb) {
    lv_obj_t *b = ui_obj_new(parent, x, y, 124, 40);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(b);
    lv_obj_set_style_radius(b, 4, 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, C_LINE, 0);
    lv_obj_set_style_border_opa(b, LV_OPA_COVER, 0);
    ui_style_pressed(b, C_HOVER);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, u);
    lv_obj_t *l = ui_label_new(b, text, u->fonts->text_sm, C_TEXT, 0, 0);
    lv_obj_center(l);
    return b;
}

void usbdac_settings_refresh(UsbDacUI *u) {
    if (!u) return;
    for (int i = 0; i < 5; i++)
        usbdac_chip_style(u->buf_chips[i], u->buffer_ms == BUF_PRESETS[i]);
    for (int i = 0; i < 6; i++)
        usbdac_chip_style(u->scope_chips[i], u->scope_ms == SCOPE_PRESETS[i]);
}

void usbdac_buf_chip_cb(lv_event_t *e) {
    UsbDacUI *u = (UsbDacUI *)lv_event_get_user_data(e);
    if (!u) return;
    lv_obj_t *target = lv_event_get_target(e);
    for (int i = 0; i < 5; i++) {
        if (target != u->buf_chips[i]) continue;
        int want = BUF_PRESETS[i];
        if (u->hooks.set_buffer_ms) {
            int got = u->hooks.set_buffer_ms(u->hooks.ctx, want);
            if (got > 0) want = got;
        }
        u->buffer_ms = want;
        break;
    }
    usbdac_settings_refresh(u);
}

void usbdac_scope_chip_cb(lv_event_t *e) {
    UsbDacUI *u = (UsbDacUI *)lv_event_get_user_data(e);
    if (!u) return;
    lv_obj_t *target = lv_event_get_target(e);
    for (int i = 0; i < 6; i++) {
        if (target != u->scope_chips[i]) continue;
        u->scope_ms = SCOPE_PRESETS[i];
        if (u->scope) scope_view_set_ms(u->scope, u->scope_ms);
        break;
    }
    usbdac_settings_refresh(u);
}

void usbdac_settings_show(UsbDacUI *u) {
    if (!u || !u->settings) return;
    ui_dialog_hide(&u->dialog);
    usbdac_settings_refresh(u);
    ui_set_hidden(u->settings, 0);
    lv_obj_move_foreground(u->settings);
}

void usbdac_settings_create(UsbDacUI *u, lv_obj_t *ov) {
    lv_obj_t *shade = ui_obj_new(ov, 0, 0, UI_SCREEN_W, UI_CONTENT_H);
    lv_obj_set_style_bg_color(shade, C_SCRIM, 0);
    lv_obj_set_style_bg_opa(shade, LV_OPA_70, 0);
    lv_obj_add_flag(shade, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(shade);
    lv_obj_add_event_cb(shade, usbdac_settings_shade_cb, LV_EVENT_CLICKED, u);
    u->settings = shade;

    lv_obj_t *card = ui_obj_new(shade, 24, 140 + UI_PANEL_EXTRA / 2, 432, 460);
    lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(card);
    lv_obj_add_event_cb(card, usbdac_settings_card_cb, LV_EVENT_CLICKED, u);
    lv_obj_set_style_bg_color(card, C_ELEV, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, C_LINE, 0);
    lv_obj_set_style_border_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 6, 0);

    ui_label_new(card, TR(STR_UAC_SETTINGS_TITLE), u->fonts->text_lg, C_STRONG, 24, 20);
    ui_label_new(card, TR(STR_UAC_BUFFER_SIZE), u->fonts->text_sm, C_DIM, 24, 64);
    ui_label_new(card, TR(STR_UAC_SCOPE_WINDOW), u->fonts->text_sm, C_DIM, 24, 196);

    for (int i = 0; i < 5; i++) {
        int col = i % 3, row = i / 3;
        char buf[24];
        snprintf(buf, sizeof(buf), "%d ms", BUF_PRESETS[i]);
        u->buf_chips[i] = make_chip(u, card, 24 + col * 136,
                                    92 + row * 48, buf, usbdac_buf_chip_cb);
    }
    for (int i = 0; i < 6; i++) {
        int col = i % 3, row = i / 3;
        char buf[24];
        snprintf(buf, sizeof(buf), "%d ms", SCOPE_PRESETS[i]);
        u->scope_chips[i] = make_chip(u, card, 24 + col * 136,
                                      224 + row * 48, buf, usbdac_scope_chip_cb);
    }

    lv_obj_t *note = ui_label_new(card,
        TR(STR_UAC_BUFFER_NOTE),
        u->fonts->text_xs, C_DIM, 24, 324);
    usbdac_label_wrap(note, 384, 28, LV_TEXT_ALIGN_CENTER);

    ui_button(card, 120, 374, 192, 48, TR(STR_UAC_DONE),
              u->fonts->text_base, UI_BTN_OUTLINE, usbdac_settings_hide_cb, u);
    ui_set_hidden(shade, 1);
}

void usbdac_ask_exit(UsbDacUI *u);

void usbdac_left_cb(lv_event_t *e) {
    UsbDacUI *u = (UsbDacUI *)lv_event_get_user_data(e);
    if (!u) return;
    if (u->view == VIEW_DETAILS) {
        u->view = VIEW_MAIN;
        usbdac_build(u);
        return;
    }
    if (u->unavailable || u->state == USB_DAC_OFF ||
        u->state == USB_DAC_DISCONNECTED || u->state == USB_DAC_ERROR) {
        usbdac_close_page(u);
        return;
    }
    usbdac_ask_exit(u);
}

void usbdac_right_cb(lv_event_t *e) {
    UsbDacUI *u = (UsbDacUI *)lv_event_get_user_data(e);
    if (!u || u->unavailable || u->view != VIEW_MAIN) return;
    usbdac_settings_show(u);
}

void usbdac_make_shell(UsbDacUI *u, lv_obj_t *parent) {
    UiShellParams p = {
        .title = "USB DAC",
        .title_font = u->fonts->text_lg,
        .sub_font = u->fonts->text_sm,
        .icon_font = u->fonts->icon_xl,
        /* Same left-aligned header as Settings/Browser. */
        .title_center = 0,
        .subtitle_x = 60,
        .subtitle_hidden = 1,
        .right_symbol = LV_SYMBOL_SETTINGS,
        .right_x = 400,
        .back_cb = usbdac_left_cb,
        .right_cb = usbdac_right_cb,
        .user = u,
    };
    UiShell sh;
    ui_shell_create(&sh, parent, &p);
    lv_obj_t *ov = sh.overlay;
    u->overlay = sh.overlay;
    u->left_btn = sh.back_btn;
    u->right_btn = sh.right_btn;
    u->title = sh.title;
    u->subtitle = sh.subtitle;
    u->body = sh.host;

    /* Modal exit confirmation: the shared card keeps both modes' dialogs in
     * step (geometry, scrim behaviour, button styles). */
    UiDialogParams dp = {
        .title = TR(STR_UAC_EXIT_TITLE),
        .cancel_text = TR(STR_CANCEL),
        .ok_text = TR(STR_UAC_EXIT_BTN),
        .ok_danger = 1,
        .cancel_cb = usbdac_dialog_cancel_cb,
        .ok_cb = usbdac_dialog_ok_cb,
        .user = u,
        .card_h = 236,
        .body_h = 64,
    };
    ui_dialog_create(&u->dialog, ov, u->fonts, &dp);

    usbdac_settings_create(u, ov);
    ui_set_hidden(ov, 1);
}

/* ------------------------------------------------------------------ */
/* dialog                                                              */
/* ------------------------------------------------------------------ */

void usbdac_dialog_cancel_cb(lv_event_t *e) {
    usbdac_dialog_hide((UsbDacUI *)lv_event_get_user_data(e));
}

void usbdac_dialog_ok_cb(lv_event_t *e) {
    UsbDacUI *u = (UsbDacUI *)lv_event_get_user_data(e);
    if (!u) return;
    usbdac_dialog_hide(u);
    if (u->hooks.deactivate && u->state != USB_DAC_OFF) {
        int rc = u->hooks.deactivate(u->hooks.ctx);
        if (rc < 0 && u->hooks.on_toast) {
            u->hooks.on_toast(u->hooks.ctx, TR(STR_UAC_EXIT_FAILED));
        }
    }
    usbdac_close_page(u);
}

void usbdac_dialog_hide(UsbDacUI *u) {
    if (u) ui_dialog_hide(&u->dialog);
}

void usbdac_dialog_show(UsbDacUI *u, const char *title, const char *body) {
    if (u) ui_dialog_show(&u->dialog, title, body);
}

void usbdac_ask_exit(UsbDacUI *u) {
    if (!u) return;
    if (u->state == USB_DAC_CONNECTING) {
        usbdac_dialog_show(u, TR(STR_UAC_CANCEL_SWITCH_TITLE),
                    TR(STR_UAC_CANCEL_SWITCH_BODY));
    } else {
        usbdac_dialog_show(u, TR(STR_UAC_EXIT_TITLE),
                    TR(STR_UAC_EXIT_BODY));
    }
}
