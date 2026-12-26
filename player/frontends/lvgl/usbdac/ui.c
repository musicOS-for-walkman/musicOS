#include "frontends/lvgl/usbdac/internal.h"
#include "shared/i18n.h"
#include "shared/log.h"
#include "frontends/lvgl/ui/ui_transition.h"
#include "frontends/lvgl/app/display_lvgl.h"

static void usbdac_scope_timer_cb(lv_timer_t *t);

void usbdac_label_wrap(lv_obj_t *l, int w, int h, lv_text_align_t align) {
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_size(l, w, h);
    lv_obj_set_style_text_align(l, align, 0);
    lv_obj_set_style_text_line_space(l, 6, 0);
}

void usbdac_add_line(lv_obj_t *parent, int y) {
    lv_obj_t *line = ui_obj_new(parent, 24, y, 432, 1);
    lv_obj_set_style_bg_color(line, C_LINE_SOFT, 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
}



void usbdac_set_status(UsbDacUI *u, UsbDacState state) {
    if (!u) return;
    u->status.state = state;
    u->state = state;
}

/* Widgets are rebuilt on every state change; drop the pointers before the
 * body is cleaned so a tick cannot touch a deleted label.  The scope view also
 * owns a heap struct, hence the explicit free (its widgets die with the body). */
void usbdac_clear_dynamic(UsbDacUI *u) {
    scope_view_free(u->scope);
    u->scope = NULL;
    u->rate_label = NULL;
    u->format_info = NULL;
    u->format_sub = NULL;
    u->badge_box = NULL;
    u->badge_label = NULL;
    u->stat_time = NULL;
    u->stat_data = NULL;
    u->stat_errors = NULL;
}

void usbdac_update_active_fields(UsbDacUI *u) {
    UsbDacStatus *st = &u->status;
    char buf[96], rate[32], data[32], uptime[32];
    int streaming = (u->state == USB_DAC_STREAMING);

    usbdac_fmt_rate(st, rate, sizeof(rate));
    if (u->rate_label) {
        if (streaming) lv_label_set_text(u->rate_label, rate);
        else lv_label_set_text(u->rate_label, TR(STR_UAC_READY));
    }

    if (u->badge_label) {
        char floc[48];
        if (streaming && st->format[0])
            lv_label_set_text(u->badge_label, i18n_localize(st->format, floc, sizeof(floc)));
        else
            lv_label_set_text(u->badge_label, TR(STR_UAC_IDLE));
        lv_obj_set_style_border_color(u->badge_box,
            (streaming && st->format[0]) ? C_ACCENT : C_LINE, 0);
        lv_obj_set_style_text_color(u->badge_label,
            (streaming && st->format[0]) ? C_ACCENT : C_DIM, 0);
    }

    if (u->format_info) {
        if (!streaming) {
            lv_label_set_text(u->format_info, TR(STR_UAC_WAIT_PLAY));
        } else {
            const char *ch = st->channels == 1 ? TR(STR_UAC_MONO)
                           : st->channels >= 2 ? TR(STR_UAC_STEREO) : "";
            double mbps = (double)st->bytes_per_sec * 8.0 / 1000000.0;
            if (st->bits > 0 && ch[0])
                snprintf(buf, sizeof(buf), "%d bit · %s · %.1f Mbps",
                         st->bits, ch, mbps);
            else if (st->bits > 0)
                snprintf(buf, sizeof(buf), "%d bit · %.1f Mbps", st->bits, mbps);
            else
                snprintf(buf, sizeof(buf), "%.1f Mbps", mbps);
            lv_label_set_text(u->format_info, buf);
        }
    }

    if (u->format_sub) {
        if (!streaming) {
            lv_label_set_text(u->format_sub, TR(STR_UAC_WAIT_RATE));
        } else if (st->buffer_ms > 0) {
            snprintf(buf, sizeof(buf), TR(STR_UAC_BUF_LAT_FMT),
                     st->buffer_ms, st->latency_ms);
            lv_label_set_text(u->format_sub, buf);
        } else {
            snprintf(buf, sizeof(buf), TR(STR_UAC_LAT_FMT), st->latency_ms);
            lv_label_set_text(u->format_sub, buf);
        }
    }

    usbdac_fmt_uptime(st->uptime_s, uptime, sizeof(uptime));
    if (u->stat_time) lv_label_set_text(u->stat_time, uptime);
    usbdac_fmt_data(st->data_mb, data, sizeof(data));
    if (u->stat_data) lv_label_set_text(u->stat_data, data);
    if (u->stat_errors) {
        snprintf(buf, sizeof(buf), TR(STR_UAC_XRUN_FMT), st->xrun);
        lv_label_set_text(u->stat_errors, buf);
    }
}

/* ------------------------------------------------------------------ */
/* formatting                                                          */
/* ------------------------------------------------------------------ */

void usbdac_fmt_rate(const UsbDacStatus *st, char *buf, size_t n) {
    if (!st || st->rate <= 0) {
        snprintf(buf, n, "—");
        return;
    }
    if (!strncmp(st->format, "DSD", 3)) {
        int mult = st->rate / 44100;
        if (mult >= 32) snprintf(buf, n, "DSD%d", mult);
        else snprintf(buf, n, "%.1f MHz", (double)st->rate / 1000000.0);
    } else if (st->rate % 1000 == 0) {
        snprintf(buf, n, "%d.0 kHz", st->rate / 1000);
    } else {
        snprintf(buf, n, "%.1f kHz", (double)st->rate / 1000.0);
    }
}

void usbdac_fmt_uptime(int seconds, char *buf, size_t n) {
    if (seconds < 0) seconds = 0;
    int h = seconds / 3600;
    int m = (seconds % 3600) / 60;
    int s = seconds % 60;
    snprintf(buf, n, "%02d:%02d:%02d", h, m, s);
}

void usbdac_fmt_data(int mb, char *buf, size_t n) {
    if (mb < 1000) snprintf(buf, n, "%d MB", mb);
    else snprintf(buf, n, "%.1f GB", (double)mb / 1000.0);
}

void usbdac_ui_status_line(const UsbDacUI *u, char *buf, size_t size) {
    if (!u || !u->visible || size == 0) {
        if (size) buf[0] = 0;
        return;
    }
    snprintf(buf, size, "%s", u->unavailable ? TR(STR_UAC_UNAVAILABLE) : "USB DAC");
}

/* build / refresh                                                     */
/* ------------------------------------------------------------------ */

void usbdac_update_header(UsbDacUI *u) {
    if (u->view == VIEW_DETAILS) {
        lv_label_set_text(u->title, TR(STR_UAC_DETAILS));
        ui_set_hidden(u->subtitle, 1);
        ui_set_hidden(u->left_btn, 0);
        ui_set_hidden(u->right_btn, 1);
        return;
    }

    lv_label_set_text(u->title, "USB DAC");
    ui_set_hidden(u->subtitle, 1);
    ui_set_hidden(u->left_btn, 0);
    ui_set_hidden(u->right_btn, u->unavailable ? 1 : 0);
}
void usbdac_build_unavailable(UsbDacUI *u) {
    lv_obj_t *box = ui_obj_new(u->body, 192, 86, 96, 96);
    lv_obj_set_style_bg_color(box, C_ELEV, 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(box, 1, 0);
    lv_obj_set_style_border_color(box, C_LINE, 0);
    lv_obj_set_style_border_opa(box, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(box, 8, 0);
    lv_obj_t *icon = ui_label_new(box, LV_SYMBOL_WARNING, u->fonts->icon_3xl,
                               C_DIM, 0, 0);
    lv_obj_center(icon);

    lv_obj_t *title = ui_label_new(u->body, TR(STR_UAC_UNAVAILABLE), u->fonts->text_lg,
                                C_STRONG, 24, 218);
    lv_obj_set_width(title, 432);
    lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, 0);

    char rloc[160];
    const char *reason = u->unavailable_reason[0]
                             ? i18n_localize(u->unavailable_reason, rloc, sizeof(rloc))
                             : TR(STR_DEVICE_ONLY);
    lv_obj_t *why = ui_label_new(u->body, reason, u->fonts->text_sm, C_DIM, 40, 266);
    usbdac_label_wrap(why, 400, 72, LV_TEXT_ALIGN_CENTER);

    ui_button(u->body, 120, 380, 240, 48, TR(STR_CLOSE),
              u->fonts->text_base, UI_BTN_OUTLINE, usbdac_close_cb, u);
}

void usbdac_build(UsbDacUI *u) {
    if (!u) return;
    usbdac_clear_dynamic(u);
    usbdac_update_header(u);
    lv_obj_clean(u->body);
    lv_obj_scroll_to_y(u->body, 0, LV_ANIM_OFF);

    if (u->view == VIEW_DETAILS) {
        usbdac_build_details(u);
        return;
    }
    if (u->unavailable) {
        usbdac_build_unavailable(u);
        return;
    }

    switch (u->state) {
    case USB_DAC_OFF:
        usbdac_build_off(u);
        break;
    case USB_DAC_CONNECTING:
        usbdac_build_connecting(u);
        break;
    case USB_DAC_READY:
        usbdac_build_active(u, 0);
        break;
    case USB_DAC_STREAMING:
        usbdac_build_active(u, 1);
        break;
    case USB_DAC_DISCONNECTED:
        usbdac_build_fault(u, 0);
        break;
    case USB_DAC_ERROR:
    default:
        usbdac_build_fault(u, 1);
        break;
    }
}

/* ------------------------------------------------------------------ */
/* public API                                                          */
/* ------------------------------------------------------------------ */

UsbDacUI *usbdac_ui_create(lv_obj_t *parent, const UiFonts *fonts,
                           const UsbDacHooks *hooks) {
    if (!parent) return NULL;
    UsbDacUI *u = calloc(1, sizeof(*u));
    if (!u) return NULL;
    u->fonts = fonts;
    if (hooks) u->hooks = *hooks;


    u->scope_ms = 20;
    u->buffer_ms = 100;

    usbdac_make_shell(u, parent);
    u->scope_timer = lv_timer_create(usbdac_scope_timer_cb, 33, u);
    u->view = VIEW_MAIN;
    u->state = USB_DAC_OFF;
    u->status.state = USB_DAC_OFF;
    return u;
}

void usbdac_demo_active(UsbDacStatus *st) {
    memset(st, 0, sizeof(*st));
    st->state = USB_DAC_STREAMING;
    snprintf(st->host, sizeof(st->host), "Windows 11");
    st->usb_speed = 2;
    st->uptime_s = 754;
    st->charging = 1;
    st->rate = 96000;
    st->bits = 24;
    st->channels = 2;
    snprintf(st->format, sizeof(st->format), "PCM");
    st->bytes_per_sec = 576000;
    st->buffer_ms = 100;
    st->latency_ms = 200;
    st->xrun = 0;
    st->data_mb = 312;
    st->level = 62;
    snprintf(st->host_detail, sizeof(st->host_detail), "Windows 11 23H2");
    snprintf(st->alt, sizeof(st->alt), "UAC2 · alt 1");
    snprintf(st->endpoint, sizeof(st->endpoint), "OUT 0x01 · IN 0x82");
}

void usbdac_ui_set_unavailable(UsbDacUI *u, const char *reason) {
    if (!u) return;
    u->unavailable = 1;
    if (reason && reason[0])
        snprintf(u->unavailable_reason, sizeof(u->unavailable_reason), "%s", reason);
    if (u->visible) usbdac_build(u);
}

void usbdac_ui_set_demo(UsbDacUI *u, const char *which) {
    if (!u) return;
    if (!which || !*which) which = "streaming";
    u->demo = 1;
    u->demo_view = VIEW_MAIN;
    u->demo_settings = 0;
    usbdac_demo_active(&u->demo_status);

    if (!strcmp(which, "settings") || !strcmp(which, "gear")) {
        u->demo_settings = 1;
    } else if (!strcmp(which, "off") || !strcmp(which, "disabled")) {
        memset(&u->demo_status, 0, sizeof(u->demo_status));
        u->demo_status.state = USB_DAC_OFF;
        snprintf(u->demo_status.error, sizeof(u->demo_status.error),
                 "%s", TR(STR_UAC_DEMO_OFF));
    } else if (!strcmp(which, "connecting")) {
        u->demo_status.state = USB_DAC_CONNECTING;
    } else if (!strcmp(which, "ready") || !strcmp(which, "idle")) {
        memset(&u->demo_status, 0, sizeof(u->demo_status));
        u->demo_status.state = USB_DAC_READY;
        snprintf(u->demo_status.host, sizeof(u->demo_status.host), "MacBook Pro");
        u->demo_status.usb_speed = 2;
        u->demo_status.uptime_s = 42;
        u->demo_status.charging = 1;
        snprintf(u->demo_status.host_detail, sizeof(u->demo_status.host_detail),
                 "macOS 15.1");
        snprintf(u->demo_status.alt, sizeof(u->demo_status.alt), "UAC2 · alt 0");
        snprintf(u->demo_status.endpoint, sizeof(u->demo_status.endpoint),
                 "OUT 0x01 · IN 0x82");
    } else if (!strcmp(which, "disconnected")) {
        memset(&u->demo_status, 0, sizeof(u->demo_status));
        u->demo_status.state = USB_DAC_DISCONNECTED;
        snprintf(u->demo_status.host, sizeof(u->demo_status.host), "Windows 11");
        u->demo_status.uptime_s = 128;
        snprintf(u->demo_status.error, sizeof(u->demo_status.error),
                 "%s", TR(STR_UAC_DEMO_DISC));
    } else if (!strcmp(which, "error")) {
        memset(&u->demo_status, 0, sizeof(u->demo_status));
        u->demo_status.state = USB_DAC_ERROR;
        snprintf(u->demo_status.error, sizeof(u->demo_status.error),
                 "%s", TR(STR_UAC_DEMO_ERR));
    } else if (!strcmp(which, "details")) {
        u->demo_view = VIEW_DETAILS;
    } else if (!strcmp(which, "exit") || !strcmp(which, "confirm")) {
        u->demo_view = VIEW_DIALOG;
    }
}

void usbdac_ui_open(UsbDacUI *u) {
    if (!u) return;
    usbdac_settings_hide(u);
    u->visible = 1;
    ui_set_hidden(u->overlay, 0);
    lv_obj_move_foreground(u->overlay);

    if (u->demo) {
        u->status = u->demo_status;
        u->state = u->status.state;
        u->view = u->demo_view;
    } else {
        u->view = VIEW_MAIN;
        if (u->hooks.get_status) u->hooks.get_status(u->hooks.ctx, &u->status);
        u->state = u->status.state;
    }

    usbdac_build(u);
    ui_dialog_hide(&u->dialog);
    if (u->demo_settings) usbdac_settings_show(u);
    if (u->view == VIEW_DIALOG) {
        ui_dialog_show(&u->dialog, NULL, NULL);
        usbdac_ask_exit(u);
    }
    ui_transition_slide_in(u->overlay);
    LOG_I("usbdac", "open state=%d view=%d demo=%d\n",
            (int)u->state, u->view, u->demo);
}

void usbdac_ui_close(UsbDacUI *u) {
    if (!u || !u->visible) return;
    usbdac_settings_hide(u);
    u->visible = 0;
    u->view = VIEW_MAIN;
    ui_dialog_hide(&u->dialog);
    ui_set_hidden(u->overlay, 1);
    LOG_I("usbdac", "close\n");
    if (u->hooks.on_close) u->hooks.on_close(u->hooks.ctx);
}

int usbdac_ui_is_open(const UsbDacUI *u) {
    return u && u->visible;
}

void usbdac_ui_tick(UsbDacUI *u) {
    if (!u || !u->visible) return;
    UsbDacState before = u->state;

    if (u->demo) {
        u->status = u->demo_status;
        u->status.state = u->state;
    } else if (u->hooks.get_status) {
        u->hooks.get_status(u->hooks.ctx, &u->status);
        u->state = u->status.state;
    }

    /* Keep the settings chips in sync with the daemon's active buffer; the
     * board value is the view's buffer_ms, not the UI-local last request. */
    if (u->status.buffer_ms > 0) u->buffer_ms = u->status.buffer_ms;
    if (u->state != before) {
        usbdac_build(u);
        return;
    }
    if (u->scope) {
        scope_view_set_demo(u->scope, u->demo);
        scope_view_set_level(u->scope, u->status.level);
    }
    if (u->view == VIEW_MAIN && u->rate_label) usbdac_update_active_fields(u);
}

static void usbdac_scope_timer_cb(lv_timer_t *t) {
    UsbDacUI *u = (UsbDacUI *)lv_timer_get_user_data(t);
    if (!u || !u->visible || u->state != USB_DAC_STREAMING) return;
    /* Panel off: the UAC bridge keeps streaming, but the scope must not keep
     * copying PCM and recomputing levels at 30 Hz. */
    if (display_is_paused()) return;
    scope_view_tick(u->scope);
}

void usbdac_ui_destroy(UsbDacUI *u) {
    if (!u) return;
    if (u->scope_timer) {
        lv_timer_delete(u->scope_timer);
        u->scope_timer = NULL;
    }
    scope_view_free(u->scope);
    u->scope = NULL;
    if (u->overlay) lv_obj_delete(u->overlay);
    free(u);
}

static void usbdac_close_now(void *ctx) {
    usbdac_ui_close((UsbDacUI *)ctx);
}

void usbdac_close_page(UsbDacUI *u) {
    if (!u || !u->visible) return;
    if (!ui_transition_close(u->overlay, usbdac_close_now, u))
        usbdac_ui_close(u);
}
