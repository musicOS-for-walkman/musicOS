/* settings/page_airplay.c - AirPlay 2 Sender settings page (ADR-0102).
 *
 * Interaction model aligned with Bluetooth (page_bt.c) and Wi-Fi (page_wifi.c):
 *   - Top enable switch + status line (warns when Wi-Fi is disconnected)
 *   - Error card with Retry / Close
 *   - Connected speaker card (codec + sample rate, Disconnect + Details)
 *   - Connection details bottom sheet (address, codec, sample rate, stream state)
 *   - Connecting scrim modal while pairing/RTSP handshake is in flight
 *   - Scan button + scrollable LAN speaker list + optional UiTextPad PIN prompt
 */
#include "frontends/lvgl/settings/internal.h"
#include "frontends/lvgl/ui/assets/airplay_icon.h"
#include "shared/log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *ap_state_label(const SettingsUI *s) {
    const SettingsAirplayStatus *a = &s->airplay;
    if (!a->available) return TR(STR_AP_SVC_NOT_READY);
    if (!a->enabled) return TR(STR_DISABLED);
    if (a->connecting) return TR(STR_AP_CONNECTING_ELLIPSIS);
    if (a->connected)
        return a->streaming ? TR(STR_AP_STREAMING_SUB) : TR(STR_AP_CONNECTED_SUB);
    if (a->scanning) return TR(STR_AP_SCANNING_LAN);
    if (s->wifi.available && !s->wifi.connected) return TR(STR_AP_CONNECT_WIFI_FIRST);
    return TR(STR_AP_ON_IDLE);
}

static int airplay_status_equal(const SettingsAirplayStatus *a,
                                const SettingsAirplayStatus *b) {
    if (!a || !b) return a == b;
    if (a->available != b->available || a->enabled != b->enabled ||
        a->scanning != b->scanning || a->connecting != b->connecting ||
        a->connected != b->connected || a->streaming != b->streaming ||
        a->current_port != b->current_port || a->sample_rate != b->sample_rate ||
        a->device_count != b->device_count)
        return 0;
    if (strcmp(a->state, b->state) || strcmp(a->current_id, b->current_id) ||
        strcmp(a->current_name, b->current_name) ||
        strcmp(a->current_ip, b->current_ip) ||
        strcmp(a->codec, b->codec) || strcmp(a->error, b->error))
        return 0;
    for (int i = 0; i < a->device_count; i++) {
        const SettingsAirplayDevice *x = &a->devices[i];
        const SettingsAirplayDevice *y = &b->devices[i];
        if (strcmp(x->id, y->id) || strcmp(x->name, y->name) ||
            strcmp(x->ip, y->ip) || x->port != y->port ||
            x->acl != y->acl || x->requires_pw != y->requires_pw ||
            x->is_airplay2 != y->is_airplay2 || x->connected != y->connected)
            return 0;
    }
    return 1;
}

void airplay_close_modals(SettingsUI *s) {
    if (!s) return;
    if (s->airplay_sheet) {
        lv_obj_delete(s->airplay_sheet);
        s->airplay_sheet = NULL;
    }
    if (s->airplay_modal) {
        lv_obj_delete(s->airplay_modal);
        s->airplay_modal = NULL;
    }
    if (s->airplay_pin_pad) ui_textpad_close(s->airplay_pin_pad);
}

int airplay_modal_active(const SettingsUI *s) {
    if (!s) return 0;
    return s->airplay_sheet != NULL || s->airplay_modal != NULL ||
           ui_textpad_is_open(s->airplay_pin_pad);
}

int airplay_handle_back(SettingsUI *s) {
    if (!s) return 0;
    if (s->airplay_pin_pad && ui_textpad_is_open(s->airplay_pin_pad)) {
        ui_textpad_close(s->airplay_pin_pad);
        return 1;
    }
    if (s->airplay_sheet) {
        lv_obj_delete(s->airplay_sheet);
        s->airplay_sheet = NULL;
        s->airplay_details = 0;
        return 1;
    }
    if (s->airplay_modal) {
        lv_obj_delete(s->airplay_modal);
        s->airplay_modal = NULL;
        s->airplay_modal_dismissed = 1;
        return 1;
    }
    return 0;
}

/* ---- Callbacks -------------------------------------------------------- */

static void ap_enable_sw_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || !s->pg.airplay.enable_sw || s->pg.airplay.updating) return;
    int on = lv_obj_has_state(s->pg.airplay.enable_sw, LV_STATE_CHECKED) ? 1 : 0;
    if (s->hooks.pause_gpu) s->hooks.pause_gpu(s->hooks.ctx, 450.0);
    if (!s->hooks.airplay_set_enabled ||
        s->hooks.airplay_set_enabled(s->hooks.ctx, on) < 0) {
        s->pg.airplay.updating = 1;
        lv_obj_set_state(s->pg.airplay.enable_sw, LV_STATE_CHECKED, on ? 0 : 1);
        s->pg.airplay.updating = 0;
        show_toast(s, TR(STR_AP_TOGGLE_ERR));
        return;
    }
    s->airplay_error_dismissed = 0;
    s->airplay_details = 0;
    if (on && s->wifi.available && !s->wifi.connected)
        show_toast(s, TR(STR_AP_ON_NEED_WIFI));
    else
        show_toast(s, on ? TR(STR_AP_SENDER_ON) : TR(STR_AP_SENDER_OFF));
}

static void ap_scan_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || !s->hooks.airplay_scan) return;
    if (s->wifi.available && !s->wifi.connected) {
        show_toast(s, TR(STR_AP_NEED_WIFI_TOAST));
        return;
    }
    if (s->hooks.airplay_scan(s->hooks.ctx) < 0) {
        show_toast(s, TR(STR_AP_SCAN_ERR));
        return;
    }
    s->airplay_error_dismissed = 0;
    show_toast(s, TR(STR_AP_DISCOVERING));
}

static void ap_disconnect_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s) return;
    s->airplay_details = 0;
    airplay_close_modals(s);
    if (s->hooks.airplay_disconnect) {
        (void)s->hooks.airplay_disconnect(s->hooks.ctx);
        show_toast(s, TR(STR_AP_DISCONNECTING));
    }
    s->airplay.connected = 0;
    s->airplay.streaming = 0;
    settings_build_page(s);
}

static void ap_details_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s) return;
    s->airplay_details = !s->airplay_details;
    settings_build_page(s);
}

static void ap_modal_close_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s) return;
    s->airplay_modal_dismissed = 1;
    if (s->airplay_modal) {
        lv_obj_delete(s->airplay_modal);
        s->airplay_modal = NULL;
    }
}

static void ap_error_close_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s) return;
    s->airplay.error[0] = 0;
    s->airplay_error_dismissed = 1;
    settings_build_page(s);
}

static void ap_retry_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || !s->hooks.airplay_connect || !s->airplay_last_id[0]) {
        show_toast(s, TR(STR_AP_RETRY_ERR));
        return;
    }
    if (s->hooks.airplay_connect(s->hooks.ctx, s->airplay_last_id, NULL) >= 0) {
        s->airplay.error[0] = 0;
        s->airplay.connecting = 1;
        s->airplay_error_dismissed = 0;
        s->airplay_modal_dismissed = 0;
        settings_build_page(s);
    } else {
        show_toast(s, TR(STR_AP_RETRY_ERR));
    }
}

static int ap_pin_validate(void *ctx, const char *text, char *err, size_t errn) {
    (void)ctx;
    size_t n = text ? strlen(text) : 0;
    if (n < 1 || n > 31) {
        snprintf(err, errn, "%s", TR(STR_AP_PIN_LEN_ERR));
        return -1;
    }
    return 0;
}

static int ap_pin_confirm(void *ctx, const char *text, char *err, size_t errn) {
    SettingsUI *s = (SettingsUI *)ctx;
    if (!s || !s->hooks.airplay_connect || !s->airplay_last_id[0]) {
        snprintf(err, errn, "%s", TR(STR_AP_BACKEND_NA));
        return -1;
    }
    if (s->hooks.airplay_connect(s->hooks.ctx, s->airplay_last_id, text) < 0) {
        snprintf(err, errn, "%s", TR(STR_AP_CONNECT_ERR));
        return -1;
    }
    s->airplay.connecting = 1;
    s->airplay_error_dismissed = 0;
    s->airplay_modal_dismissed = 0;
    show_toast(s, TR(STR_AP_CONNECTING_ELLIPSIS));
    return 0;
}

static void ap_open_pin_pad(SettingsUI *s, const char *name) {
    if (!s) return;
    if (!s->airplay_pin_pad)
        s->airplay_pin_pad = ui_textpad_create(s->overlay, s->fonts);
    if (!s->airplay_pin_pad) return;
    UiTextPadConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.title = (name && name[0]) ? name : TR(STR_AP_DEVICE_FALLBACK);
    cfg.placeholder = TR(STR_AP_PIN_PLACEHOLDER);
    cfg.hint = TR(STR_AP_PIN_HINT);
    cfg.confirm_label = TR(STR_CONNECT);
    cfg.max_len = 31;
    cfg.password_mode = 1;
    cfg.no_trim = 1;
    cfg.validate = ap_pin_validate;
    cfg.on_confirm = ap_pin_confirm;
    cfg.ctx = s;
    ui_textpad_open(s->airplay_pin_pad, &cfg);
}

static void ap_dev_row_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    lv_obj_t *row = lv_event_get_current_target_obj(e);
    if (!s || !row) return;
    int idx = (int)(intptr_t)lv_obj_get_user_data(row);
    if (idx < 0 || idx >= s->airplay.device_count) return;
    const SettingsAirplayDevice *d = &s->airplay.devices[idx];
    snprintf(s->airplay_last_id, sizeof(s->airplay_last_id), "%s", d->id);
    snprintf(s->airplay_target_name, sizeof(s->airplay_target_name), "%s",
             d->name[0] ? d->name : d->id);

    if (s->airplay.connected && !strcmp(d->id, s->airplay.current_id)) {
        s->airplay_details = 1;
        settings_build_page(s);
        return;
    }
    if (d->requires_pw) {
        ap_open_pin_pad(s, s->airplay_target_name);
        return;
    }
    if (!s->hooks.airplay_connect ||
        s->hooks.airplay_connect(s->hooks.ctx, d->id, NULL) < 0) {
        show_toast(s, TR(STR_AP_CONN_START_ERR));
        return;
    }
    s->airplay.connecting = 1;
    s->airplay_error_dismissed = 0;
    s->airplay_modal_dismissed = 0;
    settings_build_page(s);
}

/* ---- Modals & Details Sheet (mirroring page_bt.c) --------------------- */

static void ap_details_panel(SettingsUI *s) {
    char rate[32], addr[64];
    snprintf(rate, sizeof(rate), "%d Hz / 16 bit",
             s->airplay.sample_rate ? s->airplay.sample_rate : 44100);
    if (s->airplay.current_ip[0])
        snprintf(addr, sizeof(addr), "%s:%d", s->airplay.current_ip,
                 s->airplay.current_port ? s->airplay.current_port : 7000);
    else
        snprintf(addr, sizeof(addr), "--");
    const UiFact facts[] = {
        { TR(STR_AP_AUDIO_CODEC), s->airplay.codec[0] ? s->airplay.codec : "ALAC", NULL },
        { TR(STR_AP_SAMPLE_RATE), rate, NULL },
        { TR(STR_AP_DEVICE_ADDR), addr, NULL },
        { TR(STR_AP_STREAM_STATE), TR(s->airplay.streaming ? STR_AP_STATE_STREAMING
                                                           : STR_AP_STATE_STANDBY), NULL },
    };
    s->airplay_sheet = ui_facts_sheet(
        s->overlay, s->fonts, TR(STR_AP_CONN_DETAILS),
        s->airplay.current_name[0] ? s->airplay.current_name : TR(STR_AP_DEVICE_FALLBACK),
        facts, 4, TR(STR_AP_DISCONNECT_BTN), ap_disconnect_cb,
        TR(STR_AP_DONE), ap_details_cb, s);
}

static void ap_connecting_modal(SettingsUI *s) {
    const char *who = s->airplay_target_name[0] ? s->airplay_target_name
                    : (s->airplay.current_name[0] ? s->airplay.current_name
                                                  : TR(STR_AP_DEVICE_FALLBACK));
    const UiChoice close = { TR(STR_CLOSE), UI_BTN_OUTLINE, ap_modal_close_cb, NULL };
    s->airplay_modal = ui_choice_open(s->overlay, s->fonts,
                                      TR(STR_AP_CONNECTING_TITLE), who, &close, 1,
                                      NULL, s);
}

/* ---- Page Builder & Refresh ------------------------------------------- */

void build_airplay(SettingsUI *s) {
    const SettingsAirplayStatus *a = &s->airplay;
    s->airplay_rendered = *a;
    int y = 0;

    y = add_section(s, y, TR(STR_AP_SEC_HEADER));
    SettingsRow sw_row = add_row(s, &y, NULL, TR(STR_AP_SENDER),
                                 ap_state_label(s), NULL, 0, NULL, NULL);
    s->pg.airplay.enable_sw = settings_make_switch(s, &sw_row, a->enabled,
                                                   ap_enable_sw_cb);
    if (!a->available)
        lv_obj_add_state(s->pg.airplay.enable_sw, LV_STATE_DISABLED);

    if (a->error[0] && !s->airplay_error_dismissed) {
        char err_buf[256];
        UiSummary c = ui_summary(s->host, y + UI_GAP, s->fonts, NULL,
                                 TR(STR_AP_CONN_FAILED),
                                 i18n_localize(a->error, err_buf, sizeof(err_buf)));
        lv_obj_set_style_text_color(c.title, C_WARN, 0);
        ui_summary_actions(&c, s->fonts, TR(STR_CLOSE), ap_error_close_cb,
                           TR(STR_RETRY), ap_retry_cb, s);
        y += c.h + UI_GAP;
    }

    if (a->enabled && a->connected) {
        char line[96];
        snprintf(line, sizeof(line), "AirPlay 2 · %s %d Hz",
                 a->codec[0] ? a->codec : "ALAC",
                 a->sample_rate ? a->sample_rate : 44100);
        UiSummary c = ui_summary(
            s->host, y + UI_GAP, s->fonts, UI_ICON_AIRPLAY,
            a->current_name[0] ? a->current_name : TR(STR_AP_DEVICE_FALLBACK), line);
        ui_summary_actions(&c, s->fonts, TR(STR_DISCONNECT), ap_disconnect_cb,
                           TR(STR_AP_DETAILS_BTN), ap_details_cb, s);
        y += c.h + UI_GAP;
    }

    if (a->enabled) {
        y = add_section(s, y, TR(STR_AP_AVAIL_DEVICES));
        add_row(s, &y, LV_SYMBOL_REFRESH,
                a->scanning ? TR(STR_AP_SCANNING) : TR(STR_AP_SCAN_NEARBY),
                NULL, NULL, 0, ap_scan_cb, s);

        if (a->device_count == 0) {
            const char *empty_msg = a->scanning
                                        ? TR(STR_AP_EMPTY_SCANNING)
                                        : ((s->wifi.available && !s->wifi.connected)
                                               ? TR(STR_AP_EMPTY_NO_WIFI)
                                               : TR(STR_AP_EMPTY_NONE));
            SettingsRow er = add_row(s, &y, NULL, empty_msg, NULL, NULL, 0, NULL, NULL);
            lv_obj_set_style_text_color(er.title, C_DIM, 0);
        } else {
            for (int i = 0; i < a->device_count && i < SETTINGS_AIRPLAY_MAX; i++) {
                const SettingsAirplayDevice *d = &a->devices[i];
                char dsub[96];
                if (d->requires_pw)
                    snprintf(dsub, sizeof(dsub), TR(STR_AP_DEV_NEEDS_PW_FMT), d->ip);
                else if (d->acl >= 2)
                    snprintf(dsub, sizeof(dsub), TR(STR_AP_DEV_HOME_ONLY_FMT), d->ip);
                else
                    snprintf(dsub, sizeof(dsub), "%s", d->ip);

                const char *val = d->connected ? TR(STR_CONNECTED)
                                : d->is_airplay2 ? "AirPlay 2" : "AirPlay";
                SettingsRow dr = add_row(s, &y, UI_ICON_AIRPLAY,
                                         d->name[0] ? d->name : d->id,
                                         dsub, val, 1, ap_dev_row_cb, s);
                lv_obj_set_user_data(dr.row, (void *)(intptr_t)i);
                if (d->connected) {
                    lv_obj_set_style_image_recolor(dr.icon, C_ACCENT, 0);
                    lv_obj_set_style_text_color(dr.value, C_ACCENT, 0);
                }
            }
        }
    }

    if (a->connecting && !s->airplay_modal_dismissed)
        ap_connecting_modal(s);
    if (s->airplay_details && a->connected)
        ap_details_panel(s);
}

void refresh_airplay(SettingsUI *s) {
    if (!s || s->page != PAGE_AIRPLAY) return;
    if (ui_textpad_is_open(s->airplay_pin_pad)) return;
    if (airplay_status_equal(&s->airplay_rendered, &s->airplay)) return;
    if (!s->airplay.connected) s->airplay_details = 0;
    s->pending_scroll = -1;
    settings_build_page(s);
}
