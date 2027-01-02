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

void usbdac_settings_refresh(UsbDacUI *u) {
    if (!u) return;
    for (int i = 0; i < 5; i++)
        ui_segment_set(u->buf_chips[i], u->buffer_ms == BUF_PRESETS[i]);
    for (int i = 0; i < 6; i++)
        ui_segment_set(u->scope_chips[i], u->scope_ms == SCOPE_PRESETS[i]);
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

/* Presets in rows of three.  Returns the y below them. */
static int add_presets(UsbDacUI *u, lv_obj_t *card, int y, const char *title,
                       const int *ms, int count, lv_obj_t **chips,
                       lv_event_cb_t cb) {
    const int w = (UI_MODAL_INNER_W - 2 * UI_GAP) / 3;
    ui_label_new(card, title, u->fonts->text_sm, C_MUTED, UI_MODAL_PAD, y);
    y += 36;
    for (int i = 0; i < count; i++) {
        char buf[24];
        snprintf(buf, sizeof(buf), "%d ms", ms[i]);
        chips[i] = ui_segment(card, UI_MODAL_PAD + i % 3 * (w + UI_GAP),
                              y + i / 3 * (UI_ROW_S + UI_GAP), w, UI_ROW_S, buf,
                              u->fonts->text_base, cb, u);
    }
    return y + (count + 2) / 3 * (UI_ROW_S + UI_GAP) + UI_GAP;
}

/* The note takes two lines in English. */
#define CARD_H 612

void usbdac_settings_create(UsbDacUI *u, lv_obj_t *ov) {
    lv_obj_t *card;
    u->settings = ui_modal(ov, CARD_H, usbdac_settings_hide_cb, u, &card);
    ui_label_new(card, TR(STR_UAC_SETTINGS_TITLE), u->fonts->text_lg, C_STRONG,
                 UI_MODAL_PAD, UI_MODAL_PAD);

    int y = add_presets(u, card, 76, TR(STR_UAC_BUFFER_SIZE), BUF_PRESETS, 5,
                        u->buf_chips, usbdac_buf_chip_cb);
    y = add_presets(u, card, y, TR(STR_UAC_SCOPE_WINDOW), SCOPE_PRESETS, 6,
                    u->scope_chips, usbdac_scope_chip_cb);

    lv_obj_t *note = ui_label_new(card, TR(STR_UAC_BUFFER_NOTE),
                                  u->fonts->text_xs, C_DIM, UI_MODAL_PAD, y);
    lv_obj_set_width(note, UI_MODAL_INNER_W);
    lv_label_set_long_mode(note, LV_LABEL_LONG_WRAP);
    ui_button(card, UI_MODAL_PAD, CARD_H - UI_MODAL_PAD - UI_BUTTON_H,
              UI_MODAL_INNER_W, UI_BUTTON_H, TR(STR_UAC_DONE),
              u->fonts->text_md, UI_BTN_OUTLINE, usbdac_settings_hide_cb, u);
    ui_set_hidden(u->settings, 1);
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
        .fonts = u->fonts,
        .right_symbol = LV_SYMBOL_SETTINGS,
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
