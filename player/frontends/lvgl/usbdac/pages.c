#include "frontends/lvgl/usbdac/internal.h"
#include "frontends/lvgl/ui/ui_rows.h"
#include "frontends/lvgl/ui/ui_state.h"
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
    UiStateParams p = {
        .icon = LV_SYMBOL_USB,
        .title = TR(STR_UAC_OFF_TITLE),
        .text = TR(STR_UAC_OFF_DESC),
        .note = TR(STR_UAC_PCM_ONLY),
        .action = TR(STR_UAC_ENABLE_BTN),
        .action_cb = usbdac_activate_cb,
        .user = u,
    };
    ui_state_page(u->body, u->fonts, &p);
}

void usbdac_build_unavailable(UsbDacUI *u) {
    char rloc[160];
    UiStateParams p = {
        .icon = LV_SYMBOL_WARNING,
        .title = TR(STR_UAC_UNAVAILABLE),
        .text = u->unavailable_reason[0]
                    ? i18n_localize(u->unavailable_reason, rloc, sizeof(rloc))
                    : TR(STR_DEVICE_ONLY),
        .close = TR(STR_CLOSE),
        .close_cb = usbdac_close_cb,
        .user = u,
    };
    ui_state_page(u->body, u->fonts, &p);
}

void usbdac_build_connecting(UsbDacUI *u) {
    const char *steps[3] = {
        TR(STR_UAC_STEP_AUDIO), TR(STR_UAC_STEP_GADGET), TR(STR_UAC_STEP_ENUM)
    };
    ui_steps_page(u->body, u->fonts, TR(STR_UAC_CONNECTING_TITLE),
                  TR(STR_UAC_CONNECTING_SUB), steps, 3, 2);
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

    ui_line(u->body, UI_MARGIN, 180, UI_SCREEN_W - 2 * UI_MARGIN);

    lv_obj_t *panel = ui_card(u->body, UI_MARGIN, 192,
                              UI_SCREEN_W - 2 * UI_MARGIN, 190);

    u->scope = scope_view_create(panel, u->fonts, C_ACCENT, C_SCOPE_R);
    if (u->scope) {
        scope_view_set_source(u->scope, usbdac_scope_read, u);
        scope_view_set_demo(u->scope, u->demo);
        scope_view_set_level(u->scope, u->status.level);
        scope_view_set_ms(u->scope, u->scope_ms);
    }

    ui_line(u->body, UI_MARGIN, 396, UI_SCREEN_W - 2 * UI_MARGIN);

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
    ui_line(u->body, UI_MARGIN, row_y, UI_SCREEN_W - 2 * UI_MARGIN);
    UiRowParams details = {
        .title = TR(STR_UAC_DETAILS), .chevron = 1,
        .cb = usbdac_details_cb, .user = u,
    };
    ui_row(u->body, row_y, u->fonts, &details);

    usbdac_update_active_fields(u);
    if (u->scope) {
        if (streaming) scope_view_tick(u->scope);
        else scope_view_flat(u->scope);
    }
}

void usbdac_build_fault(UsbDacUI *u, int error) {
    char eloc[192];
    UiStateParams p = {
        .icon = error ? LV_SYMBOL_WARNING : LV_SYMBOL_USB,
        .warn = error,
        .title = error ? TR(STR_UAC_CONN_FAILED) : TR(STR_UAC_DISCONNECTED),
        .text = error ? TR(STR_UAC_ERR_SUB)
              : u->status.host[0] ? TR(STR_UAC_DISC_HOST_SUB)
                                  : TR(STR_UAC_DISC_SUB),
        .note = u->status.error[0]
                    ? i18n_localize(u->status.error, eloc, sizeof(eloc)) : NULL,
        .action = error ? TR(STR_RETRY) : TR(STR_UAC_RECONNECT),
        .action_cb = usbdac_reconnect_cb,
        .close = TR(STR_CLOSE),
        .close_cb = usbdac_close_cb,
        .user = u,
    };
    ui_state_page(u->body, u->fonts, &p);
}

static int add_fact(UsbDacUI *u, int y, const char *name, const char *value) {
    return y + ui_fact_row(u->body, y, u->fonts, name, value, NULL, NULL).h;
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
    int y = 0;
    y = add_fact(u, y, TR(STR_UAC_DET_HOST),
                   host_raw ? i18n_localize(host_raw, hloc, sizeof(hloc))
                            : TR(STR_UNKNOWN));
    y = add_fact(u, y, TR(STR_UAC_DET_LINK), speed);
    y = add_fact(u, y, TR(STR_UAC_DET_IFACE),
                   st->alt[0] ? i18n_localize(st->alt, aloc, sizeof(aloc))
                              : TR(STR_UNKNOWN));
    y = add_fact(u, y, TR(STR_UAC_DET_ENDPOINT),
                   st->endpoint[0] ? i18n_localize(st->endpoint, eloc, sizeof(eloc))
                                   : TR(STR_UNKNOWN));
    y = add_fact(u, y, TR(STR_UAC_DET_LATENCY), latency);
    y = add_fact(u, y, TR(STR_UAC_STAT_XRUN), xrun);

    char charge[64];
    snprintf(charge, sizeof(charge), "%s",
             st->charging ? TR(STR_UAC_CHARGING) : TR(STR_UAC_NOT_CHARGING));
    y = add_fact(u, y, TR(STR_UAC_DET_POWER), charge);
}
