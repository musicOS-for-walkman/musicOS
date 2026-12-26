#include "frontends/lvgl/usbdac/internal.h"
#include "shared/i18n.h"

/* body pages                                                          */
/* ------------------------------------------------------------------ */

void usbdac_activate_cb(lv_event_t *e) {
    UsbDacUI *u = (UsbDacUI *)lv_event_get_user_data(e);
    if (!u) return;
    if (!u->hooks.activate) {
        if (u->hooks.on_toast)
            u->hooks.on_toast(u->hooks.ctx, TR(STR_UAC_UNAVAILABLE));
        return;
    }
    int rc = u->hooks.activate(u->hooks.ctx);
    if (rc == 1) {
        usbdac_set_status(u, USB_DAC_CONNECTING);
        usbdac_build(u);
    } else if (rc == 0) {
        if (u->hooks.on_toast) u->hooks.on_toast(u->hooks.ctx, TR(STR_UAC_SWITCHING_TOAST));
    } else {
        if (u->hooks.on_toast) u->hooks.on_toast(u->hooks.ctx, TR(STR_UAC_ENABLE_FAILED));
    }
}

void usbdac_reconnect_cb(lv_event_t *e) {
    UsbDacUI *u = (UsbDacUI *)lv_event_get_user_data(e);
    if (!u) return;
    if (!u->hooks.reconnect) {
        if (u->hooks.on_toast)
            u->hooks.on_toast(u->hooks.ctx, TR(STR_UAC_UNAVAILABLE));
        return;
    }
    int rc = u->hooks.reconnect(u->hooks.ctx);
    if (rc == 1) {
        usbdac_set_status(u, USB_DAC_CONNECTING);
        usbdac_build(u);
    } else if (u->hooks.on_toast) {
        u->hooks.on_toast(u->hooks.ctx, TR(STR_UAC_RECONNECT_FAILED));
    }
}

void usbdac_close_cb(lv_event_t *e) {
    usbdac_close_page((UsbDacUI *)lv_event_get_user_data(e));
}

void usbdac_details_cb(lv_event_t *e) {
    UsbDacUI *u = (UsbDacUI *)lv_event_get_user_data(e);
    if (!u) return;
    u->view = VIEW_DETAILS;
    usbdac_build(u);
}

void usbdac_build_off(UsbDacUI *u) {
    lv_obj_t *box = ui_obj_new(u->body, 192, 96, 96, 96);
    lv_obj_set_style_bg_color(box, C_ELEV, 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(box, 1, 0);
    lv_obj_set_style_border_color(box, C_LINE, 0);
    lv_obj_set_style_border_opa(box, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(box, 8, 0);
    lv_obj_t *icon = ui_label_new(box, LV_SYMBOL_USB, u->fonts->icon_3xl, C_ACCENT, 0, 0);
    lv_obj_center(icon);

    lv_obj_t *title = ui_label_new(u->body, TR(STR_UAC_OFF_TITLE), u->fonts->text_lg,
                                C_STRONG, 0, 228);
    lv_obj_set_width(title, 432);
    lv_obj_set_pos(title, 24, 228);
    lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, 0);

    lv_obj_t *desc = ui_label_new(u->body, TR(STR_UAC_OFF_DESC),
        u->fonts->text_sm, C_DIM, 24, 276);
    usbdac_label_wrap(desc, 432, 36, LV_TEXT_ALIGN_CENTER);

    ui_button(u->body, 120, 356, 240, 56, TR(STR_UAC_ENABLE_BTN),
              u->fonts->text_base, UI_BTN_ACCENT, usbdac_activate_cb, u);

    lv_obj_t *warn = ui_label_new(u->body, TR(STR_UAC_PCM_ONLY),
        u->fonts->text_xs, C_DIM, 24, 434);
    usbdac_label_wrap(warn, 432, 28, LV_TEXT_ALIGN_CENTER);
}

void usbdac_build_connecting(UsbDacUI *u) {
    lv_obj_t *sp = lv_spinner_create(u->body);
    lv_obj_set_pos(sp, 204, 78);
    lv_obj_set_size(sp, 72, 72);
    lv_spinner_set_anim_params(sp, 1200, 90);
    lv_obj_set_style_arc_width(sp, 3, LV_PART_MAIN);
    lv_obj_set_style_arc_color(sp, C_TRACK, LV_PART_MAIN);
    lv_obj_set_style_arc_opa(sp, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_arc_width(sp, 3, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(sp, C_ACCENT, LV_PART_INDICATOR);
    lv_obj_set_style_arc_opa(sp, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(sp, LV_OPA_TRANSP, LV_PART_MAIN);

    lv_obj_t *title = ui_label_new(u->body, TR(STR_UAC_CONNECTING_TITLE),
                                u->fonts->text_lg, C_STRONG, 24, 188);
    lv_obj_set_width(title, 432);
    lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, 0);

    lv_obj_t *sub = ui_label_new(u->body, TR(STR_UAC_CONNECTING_SUB),
                              u->fonts->text_sm, C_DIM, 24, 226);
    lv_obj_set_width(sub, 432);
    lv_obj_set_style_text_align(sub, LV_TEXT_ALIGN_CENTER, 0);

    const UiStrId steps[3] = {
        STR_UAC_STEP_AUDIO,
        STR_UAC_STEP_GADGET,
        STR_UAC_STEP_ENUM
    };
    int ys[3] = { 306, 358, 410 };
    for (int i = 0; i < 3; i++) {
        lv_obj_t *dot = ui_obj_new(u->body, 60, ys[i] + 12, 8, 8);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(dot, i < 2 ? C_ACCENT : C_TRACK, 0);
        lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
        lv_obj_t *l = ui_label_new(u->body, TR(steps[i]), u->fonts->text_base,
                                i < 2 ? C_TEXT : C_DIM, 84, ys[i]);
        lv_obj_set_width(l, 360);
    }
}


/* Adapter from UsbDacHooks.get_scope to the shared scope widget. */
static int usbdac_scope_read(void *ctx, int32_t *dst, int max_frames,
                             int *rate, int *channels) {
    UsbDacUI *u = (UsbDacUI *)ctx;
    if (!u || !u->hooks.get_scope) return 0;
    return u->hooks.get_scope(u->hooks.ctx, dst, max_frames, rate, channels);
}

void usbdac_build_active(UsbDacUI *u, int streaming) {
    (void)streaming;

    lv_obj_t *section = ui_label_new(u->body, TR(STR_UAC_INPUT_FORMAT), u->fonts->text_sm,
                                  C_DIM, 24, 24);
    (void)section;

    u->badge_box = ui_obj_new(u->body, 376, 22, 80, 26);
    lv_obj_set_style_border_width(u->badge_box, 1, 0);
    lv_obj_set_style_border_color(u->badge_box, C_ACCENT, 0);
    lv_obj_set_style_border_opa(u->badge_box, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(u->badge_box, 3, 0);
    u->badge_label = ui_label_new(u->badge_box, "PCM", u->fonts->text_xs, C_ACCENT, 0, 0);
    lv_obj_center(u->badge_label);

    u->rate_label = ui_label_new(u->body, "—", u->fonts->text_xl, C_STRONG, 24, 52);
    ui_label_dot(u->rate_label, 432, 52, LV_TEXT_ALIGN_LEFT);

    u->format_info = ui_label_new(u->body, "", u->fonts->text_base, C_TEXT, 24, 116);
    ui_label_dot(u->format_info, 432, 30, LV_TEXT_ALIGN_LEFT);

    u->format_sub = ui_label_new(u->body, "", u->fonts->text_xs, C_DIM, 24, 146);
    ui_label_dot(u->format_sub, 432, 22, LV_TEXT_ALIGN_LEFT);

    usbdac_add_line(u->body, 180);

    lv_obj_t *panel = ui_obj_new(u->body, 24, 192, 432, 190);
    lv_obj_set_style_bg_color(panel, C_ELEV, 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(panel, 1, 0);
    lv_obj_set_style_border_color(panel, C_LINE, 0);
    lv_obj_set_style_border_opa(panel, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(panel, 6, 0);

    u->scope = scope_view_create(panel, u->fonts, C_ACCENT, C_SCOPE_R);
    if (u->scope) {
        scope_view_set_source(u->scope, usbdac_scope_read, u);
        scope_view_set_demo(u->scope, u->demo);
        scope_view_set_level(u->scope, u->status.level);
        scope_view_set_ms(u->scope, u->scope_ms);
    }

    usbdac_add_line(u->body, 396);

    lv_obj_t *session = ui_label_new(u->body, TR(STR_UAC_SESSION), u->fonts->text_sm,
                                  C_DIM, 24, 410);
    (void)session;

    const UiStrId labels[3] = { STR_UAC_STAT_UPTIME, STR_UAC_STAT_DATA, STR_UAC_STAT_XRUN };
    for (int i = 0; i < 3; i++) {
        int x = 24 + i * 144;
        lv_obj_t *v = ui_label_new(u->body, "—", u->fonts->text_lg, C_STRONG, x, 442);
        lv_obj_set_width(v, 132);
        lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_LEFT, 0);
        lv_obj_t *l = ui_label_new(u->body, TR(labels[i]), u->fonts->text_xs, C_DIM, x, 478);
        lv_obj_set_width(l, 132);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_LEFT, 0);
        if (i == 0) u->stat_time = v;
        else if (i == 1) u->stat_data = v;
        else u->stat_errors = v;
    }

    int row_y = UI_BODY_H - 150;
    usbdac_add_line(u->body, row_y - 8);

    lv_obj_t *row = ui_obj_new(u->body, 0, row_y, UI_SCREEN_W, 72);
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(row);
    ui_style_pressed(row, C_HOVER);
    lv_obj_add_event_cb(row, usbdac_details_cb, LV_EVENT_CLICKED, u);

    lv_obj_t *rt = ui_label_new(row, TR(STR_UAC_DETAILS), u->fonts->text_base, C_TEXT, 24, 22);
    ui_label_dot(rt, 360, 30, LV_TEXT_ALIGN_LEFT);
    lv_obj_t *chev = ui_label_new(row, LV_SYMBOL_RIGHT, u->fonts->icon_md,
                               C_CHEVRON, 440, 24);
    (void)chev;

    usbdac_update_active_fields(u);
    if (u->scope) {
        if (streaming) scope_view_tick(u->scope);
        else scope_view_flat(u->scope);
    }
}

void usbdac_build_fault(UsbDacUI *u, int error) {
    lv_obj_t *box = ui_obj_new(u->body, 192, 86, 96, 96);
    lv_obj_set_style_bg_color(box, C_ELEV, 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(box, 1, 0);
    lv_obj_set_style_border_color(box, C_LINE, 0);
    lv_obj_set_style_border_opa(box, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(box, 8, 0);
    lv_obj_t *icon = ui_label_new(box, error ? LV_SYMBOL_WARNING : LV_SYMBOL_USB,
                               u->fonts->icon_3xl, error ? C_WARN : C_DIM, 0, 0);
    lv_obj_center(icon);

    lv_obj_t *title = ui_label_new(u->body,
        error ? TR(STR_UAC_CONN_FAILED) : TR(STR_UAC_DISCONNECTED),
        u->fonts->text_lg, C_STRONG, 24, 218);
    lv_obj_set_width(title, 432);
    lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, 0);

    lv_obj_t *sub = ui_label_new(u->body,
        error ? TR(STR_UAC_ERR_SUB)
              : (u->status.host[0] ? TR(STR_UAC_DISC_HOST_SUB)
                                   : TR(STR_UAC_DISC_SUB)),
        u->fonts->text_sm, C_DIM, 24, 258);
    lv_obj_set_width(sub, 432);
    lv_obj_set_style_text_align(sub, LV_TEXT_ALIGN_CENTER, 0);

    if (u->status.error[0]) {
        char eloc[192];
        lv_obj_t *reason = ui_label_new(u->body,
                                     i18n_localize(u->status.error, eloc, sizeof(eloc)),
                                     u->fonts->text_xs, C_DIM, 40, 296);
        usbdac_label_wrap(reason, 400, 56, LV_TEXT_ALIGN_CENTER);
    }

    ui_button(u->body, 120, 376, 240, 56, error ? TR(STR_RETRY) : TR(STR_UAC_RECONNECT),
              u->fonts->text_base, UI_BTN_ACCENT, usbdac_reconnect_cb, u);
    ui_button(u->body, 120, 448, 240, 48, TR(STR_CLOSE),
              u->fonts->text_base, UI_BTN_OUTLINE, usbdac_close_cb, u);
}

void add_detail_row(UsbDacUI *u, int y, const char *title,
                           const char *value) {
    lv_obj_t *row = ui_obj_new(u->body, 0, y, 480, 80);
    lv_obj_t *t = ui_label_new(row, title, u->fonts->text_base, C_TEXT, 24, 24);
    ui_label_dot(t, 150, 30, LV_TEXT_ALIGN_LEFT);
    lv_obj_t *v = ui_label_new(row, value, u->fonts->text_sm, C_MUTED, 180, 28);
    ui_label_dot(v, 276, 24, LV_TEXT_ALIGN_RIGHT);
    usbdac_add_line(u->body, y + 79);
}

void usbdac_build_details(UsbDacUI *u) {
    UsbDacStatus *st = &u->status;
    char speed[48];
    if (st->usb_speed == 2) snprintf(speed, sizeof(speed), "%s", TR(STR_UAC_SPEED_HS));
    else if (st->usb_speed == 1) snprintf(speed, sizeof(speed), "USB 1.1");
    else snprintf(speed, sizeof(speed), "%s", TR(STR_UNKNOWN));

    char latency[48], xrun[32], hloc[128], aloc[96], eloc[96];
    if (st->latency_ms > 0 && st->buffer_ms > 0)
        snprintf(latency, sizeof(latency), "%d / %d ms",
                 st->buffer_ms, st->latency_ms);
    else if (st->buffer_ms > 0)
        snprintf(latency, sizeof(latency), "%d ms", st->buffer_ms);
    else if (st->latency_ms > 0)
        snprintf(latency, sizeof(latency), "%d ms", st->latency_ms);
    else
        snprintf(latency, sizeof(latency), "%s", TR(STR_UNKNOWN));
    snprintf(xrun, sizeof(xrun), TR(STR_UAC_XRUN_FMT), st->xrun);

    const char *host_raw = st->host_detail[0] ? st->host_detail
                         : (st->host[0] ? st->host : NULL);
    int y = 12;
    add_detail_row(u, y, TR(STR_UAC_DET_HOST),
                   host_raw ? i18n_localize(host_raw, hloc, sizeof(hloc))
                            : TR(STR_UNKNOWN)); y += 80;
    add_detail_row(u, y, TR(STR_UAC_DET_LINK), speed); y += 80;
    add_detail_row(u, y, TR(STR_UAC_DET_IFACE),
                   st->alt[0] ? i18n_localize(st->alt, aloc, sizeof(aloc))
                              : TR(STR_UNKNOWN)); y += 80;
    add_detail_row(u, y, TR(STR_UAC_DET_ENDPOINT),
                   st->endpoint[0] ? i18n_localize(st->endpoint, eloc, sizeof(eloc))
                                   : TR(STR_UNKNOWN)); y += 80;
    add_detail_row(u, y, TR(STR_UAC_DET_LATENCY), latency); y += 80;
    add_detail_row(u, y, TR(STR_UAC_STAT_XRUN), xrun); y += 80;

    char charge[64];
    snprintf(charge, sizeof(charge), "%s",
             st->charging ? TR(STR_UAC_CHARGING) : TR(STR_UAC_NOT_CHARGING));
    add_detail_row(u, y, TR(STR_UAC_DET_POWER), charge);
}
