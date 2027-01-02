/* settings/page_wifi.c - CONSYS Wi-Fi settings page (ADR-0101).
 *
 * Covers: Wi-Fi power switch, keep_awake toggle, current connection card +
 * detail/disconnect/forget sheet, 2.4 GHz scan results (deduplicated, marking
 * unsupported WPA3-only / 802.1X APs clearly), and UiTextPad password entry.
 */
#include "frontends/lvgl/settings/internal.h"
#include "shared/log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *sec_label(const char *sec) {
    if (!sec || !strcmp(sec, "open")) return TR(STR_WIFI_SEC_OPEN);
    if (!strcmp(sec, "wep")) return "WEP";
    if (!strcmp(sec, "wpa_psk")) return "WPA";
    if (!strcmp(sec, "wpa2_psk")) return "WPA2";
    if (!strcmp(sec, "wpa2_wpa3")) return "WPA2/WPA3";
    if (!strcmp(sec, "wpa3_only")) return TR(STR_WIFI_SEC_WPA3_ONLY);
    if (!strcmp(sec, "eap")) return TR(STR_WIFI_SEC_EAP);
    return sec;
}

static const char *state_label(const SettingsWifiStatus *w, char *buf,
                               size_t cap) {
    if (!w->available) return TR(STR_WIFI_HW_NOT_READY);
    if (!w->powered || !strcmp(w->state, "off")) return TR(STR_DISABLED);
    if (!strcmp(w->state, "starting")) return TR(STR_WIFI_STARTING);
    if (!strcmp(w->state, "connecting")) return TR(STR_WIFI_CONNECTING);
    if (!strcmp(w->state, "obtaining_ip")) return TR(STR_WIFI_OBTAINING_IP);
    if (w->connected && w->ssid[0]) return TR(STR_CONNECTED);
    if (w->scanning || !strcmp(w->state, "scanning")) return TR(STR_WIFI_SCANNING);
    if (!strcmp(w->state, "error") && w->error[0])
        return i18n_localize(w->error, buf, cap);
    return TR(STR_DISCONNECTED);
}

static int wifi_status_equal(const SettingsWifiStatus *a,
                             const SettingsWifiStatus *b) {
    if (!a || !b) return a == b;
    if (a->available != b->available || a->powered != b->powered ||
        a->scanning != b->scanning || a->connected != b->connected ||
        a->keep_awake != b->keep_awake || a->ssh_enabled != b->ssh_enabled ||
        a->ssh_running != b->ssh_running ||
        a->network_count != b->network_count)
        return 0;
    if (strcmp(a->state, b->state) || strcmp(a->ssid, b->ssid) ||
        strcmp(a->ip, b->ip) || strcmp(a->mac, b->mac) ||
        strcmp(a->error, b->error))
        return 0;
    for (int i = 0; i < a->network_count; i++) {
        const SettingsWifiNetwork *x = &a->networks[i];
        const SettingsWifiNetwork *y = &b->networks[i];
        if (strcmp(x->ssid, y->ssid) || strcmp(x->security, y->security) ||
            x->supported != y->supported || x->saved != y->saved ||
            x->connected != y->connected)
            return 0;
    }
    return 1;
}

void wifi_close_modals(SettingsUI *s) {
    if (!s) return;
    if (s->wifi_sheet) {
        lv_obj_delete(s->wifi_sheet);
        s->wifi_sheet = NULL;
    }
    if (s->wifi_pwd_pad) ui_textpad_close(s->wifi_pwd_pad);
}

int wifi_modal_active(const SettingsUI *s) {
    if (!s) return 0;
    return s->wifi_sheet != NULL || ui_textpad_is_open(s->wifi_pwd_pad);
}

int wifi_handle_back(SettingsUI *s) {
    if (!s) return 0;
    if (s->wifi_pwd_pad && ui_textpad_is_open(s->wifi_pwd_pad)) {
        ui_textpad_close(s->wifi_pwd_pad);
        return 1;
    }
    if (s->wifi_sheet) {
        lv_obj_delete(s->wifi_sheet);
        s->wifi_sheet = NULL;
        return 1;
    }
    return 0;
}

static void wifi_sheet_close_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || !s->wifi_sheet) return;
    lv_obj_delete(s->wifi_sheet);
    s->wifi_sheet = NULL;
}

static void wifi_disconnect_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s) return;
    wifi_close_modals(s);
    if (s->hooks.wifi_disconnect) {
        (void)s->hooks.wifi_disconnect(s->hooks.ctx);
        show_toast(s, TR(STR_WIFI_DISCONNECTING));
    }
}

static void wifi_forget_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || !s->wifi_target_ssid[0]) return;
    char target[SETTINGS_WIFI_SSID];
    snprintf(target, sizeof(target), "%s", s->wifi_target_ssid);
    wifi_close_modals(s);
    if (s->hooks.wifi_forget) {
        (void)s->hooks.wifi_forget(s->hooks.ctx, target);
        show_toast(s, TR(STR_WIFI_FORGOTTEN));
    }
}

static void wifi_connect_saved_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || !s->wifi_target_ssid[0]) return;
    char target[SETTINGS_WIFI_SSID];
    snprintf(target, sizeof(target), "%s", s->wifi_target_ssid);
    wifi_close_modals(s);
    if (s->hooks.wifi_connect) {
        (void)s->hooks.wifi_connect(s->hooks.ctx, target, NULL);
        show_toast(s, TR(STR_WIFI_CONNECTING));
    }
}

static void wifi_show_sheet(SettingsUI *s, const char *ssid, int connected,
                            int saved) {
    if (!s || !ssid || !ssid[0]) return;
    wifi_close_modals(s);
    snprintf(s->wifi_target_ssid, sizeof(s->wifi_target_ssid), "%s", ssid);

    char info[192];
    UiChoice choices[3];
    int n = 0;
    if (connected) {
        snprintf(info, sizeof(info), TR(STR_WIFI_INFO_FMT),
                 s->wifi.ip[0] ? s->wifi.ip : TR(STR_WIFI_OBTAINING),
                 s->wifi.mac[0] ? s->wifi.mac : "--",
                 s->wifi.rssi, s->wifi.link_speed_mbps);
        choices[n++] = (UiChoice){ TR(STR_WIFI_DISCONNECT_BTN), UI_BTN_OUTLINE,
                                   wifi_disconnect_cb, NULL };
    } else if (saved) {
        choices[n++] = (UiChoice){ TR(STR_WIFI_CONNECT_NET), UI_BTN_ACCENT,
                                   wifi_connect_saved_cb, NULL };
    }
    if (saved || connected)
        choices[n++] = (UiChoice){ TR(STR_WIFI_FORGET_NET), UI_BTN_DANGER,
                                   wifi_forget_cb, NULL };
    choices[n++] = (UiChoice){ TR(STR_CANCEL), UI_BTN_OUTLINE,
                               wifi_sheet_close_cb, NULL };
    s->wifi_sheet = ui_choice_open(s->overlay, s->fonts, ssid,
                                   connected ? info : NULL, choices, n,
                                   wifi_sheet_close_cb, s);
}

static int wifi_pwd_validate(void *ctx, const char *text, char *err,
                             size_t errn) {
    (void)ctx;
    size_t n = text ? strlen(text) : 0;
    if (n < 8 || n > 63) {
        snprintf(err, errn, "%s", TR(STR_WIFI_PWD_LEN_ERR));
        return -1;
    }
    return 0;
}

static int wifi_pwd_confirm(void *ctx, const char *text, char *err,
                            size_t errn) {
    SettingsUI *s = (SettingsUI *)ctx;
    if (!s || !s->hooks.wifi_connect || !s->wifi_target_ssid[0]) {
        snprintf(err, errn, "%s", TR(STR_WIFI_BACKEND_NA));
        return -1;
    }
    if (s->hooks.wifi_connect(s->hooks.ctx, s->wifi_target_ssid, text) < 0) {
        snprintf(err, errn, "%s", TR(STR_WIFI_CONNECT_ERR));
        return -1;
    }
    show_toast(s, TR(STR_WIFI_CONNECTING));
    return 0;
}

static void wifi_open_pwd_pad(SettingsUI *s, const char *ssid) {
    if (!s || !ssid || !ssid[0]) return;
    if (!s->wifi_pwd_pad)
        s->wifi_pwd_pad = ui_textpad_create(s->overlay, s->fonts);
    if (!s->wifi_pwd_pad) return;
    snprintf(s->wifi_target_ssid, sizeof(s->wifi_target_ssid), "%s", ssid);
    UiTextPadConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.title = s->wifi_target_ssid;
    cfg.placeholder = TR(STR_WIFI_PWD_PLACEHOLDER);
    cfg.hint = TR(STR_WIFI_PWD_HINT);
    cfg.confirm_label = TR(STR_CONNECT);
    cfg.max_len = 63;
    cfg.password_mode = 1;
    cfg.no_trim = 1;
    cfg.validate = wifi_pwd_validate;
    cfg.on_confirm = wifi_pwd_confirm;
    cfg.ctx = s;
    ui_textpad_open(s->wifi_pwd_pad, &cfg);
}

static void wifi_power_sw_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    lv_obj_t *sw = lv_event_get_current_target_obj(e);
    if (!s || !sw) return;
    int on = lv_obj_has_state(sw, LV_STATE_CHECKED) ? 1 : 0;
    if (s->hooks.pause_gpu) s->hooks.pause_gpu(s->hooks.ctx, 450.0);
    if (!s->hooks.wifi_set_powered ||
        s->hooks.wifi_set_powered(s->hooks.ctx, on) < 0) {
        lv_obj_set_state(sw, LV_STATE_CHECKED, on ? 0 : 1);
        show_toast(s, TR(STR_WIFI_TOGGLE_ERR));
        return;
    }
    show_toast(s, on ? TR(STR_WIFI_TURNING_ON) : TR(STR_WIFI_TURNING_OFF));
}

static void wifi_keep_awake_sw_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || !s->pg.wifi.keep_awake_sw || s->pg.wifi.updating) return;
    int on = lv_obj_has_state(s->pg.wifi.keep_awake_sw, LV_STATE_CHECKED) ? 1 : 0;
    if (s->hooks.pause_gpu) s->hooks.pause_gpu(s->hooks.ctx, 450.0);
    if (!s->hooks.wifi_set_keep_awake ||
        s->hooks.wifi_set_keep_awake(s->hooks.ctx, on) < 0) {
        s->pg.wifi.updating = 1;
        lv_obj_set_state(s->pg.wifi.keep_awake_sw, LV_STATE_CHECKED, on ? 0 : 1);
        s->pg.wifi.updating = 0;
        show_toast(s, TR(STR_WIFI_SAVE_ERR));
        return;
    }
}

static void wifi_scan_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || !s->hooks.wifi_scan) return;
    if (s->hooks.wifi_scan(s->hooks.ctx) < 0) {
        show_toast(s, TR(STR_WIFI_SCAN_ERR));
        return;
    }
    show_toast(s, TR(STR_WIFI_SCANNING_24G));
}

static void wifi_cur_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || !s->wifi.ssid[0]) return;
    wifi_show_sheet(s, s->wifi.ssid, 1, 1);
}

static void wifi_net_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    lv_obj_t *row = lv_event_get_current_target_obj(e);
    if (!s || !row) return;
    int idx = (int)(intptr_t)lv_obj_get_user_data(row);
    if (idx < 0 || idx >= s->wifi.network_count) return;
    const SettingsWifiNetwork *n = &s->wifi.networks[idx];
    if (!n->supported) {
        show_toast(s, TR(STR_WIFI_UNSUP_TOAST));
        return;
    }
    if (n->connected) {
        wifi_show_sheet(s, n->ssid, 1, 1);
        return;
    }
    if (n->saved) {
        wifi_show_sheet(s, n->ssid, 0, 1);
        return;
    }
    if (!strcmp(n->security, "open")) {
        if (s->hooks.wifi_connect) {
            (void)s->hooks.wifi_connect(s->hooks.ctx, n->ssid, NULL);
            show_toast(s, TR(STR_WIFI_CONN_OPEN));
        }
        return;
    }
    wifi_open_pwd_pad(s, n->ssid);
}

int wifi_add_quick_rows(SettingsUI *s, int y) {
    const SettingsWifiStatus *w = &s->wifi;
    s->wifi_rendered = *w;
    char buf[128];
    const char *sub = w->powered && w->connected && w->ssid[0]
                          ? w->ssid : state_label(w, buf, sizeof(buf));
    /* A failed start leaves the radio off: say why, not just "Off". */
    if (!w->powered && w->available && w->error[0]) sub = w->error;
    SettingsRow r = add_row(s, &y, NULL, "Wi-Fi", sub, NULL, 0,
                            NULL, NULL);
    lv_obj_t *sw = settings_make_switch(s, &r, w->powered, wifi_power_sw_cb);
    settings_switch_whole_row(&r, sw);
    if (!w->available) lv_obj_add_state(sw, LV_STATE_DISABLED);
    if (w->powered) {
        r = add_row(s, &y, NULL, TR(STR_WIFI_CHOOSE), NULL, NULL, 1,
                    nav_row_cb, s);
        lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_WIFI);
    }
    return y;
}

int wifi_quick_changed(const SettingsUI *s) {
    const SettingsWifiStatus *a = &s->wifi, *b = &s->wifi_rendered;
    return a->available != b->available || a->powered != b->powered ||
           a->connected != b->connected || a->scanning != b->scanning ||
           strcmp(a->state, b->state) || strcmp(a->ssid, b->ssid) ||
           strcmp(a->error, b->error);
}

void build_wifi(SettingsUI *s) {
    const SettingsWifiStatus *w = &s->wifi;
    s->wifi_rendered = *w;
    int y = 0;

    y = add_section(s, y, TR(STR_WIFI_SEC_HEADER));
    char sub[96], st_buf[128];
    if (!w->available)
        snprintf(sub, sizeof(sub), "%s", TR(STR_WIFI_HW_UNAVAIL));
    else if (w->mac[0])
        snprintf(sub, sizeof(sub), "%s · %s", state_label(w, st_buf, sizeof(st_buf)), w->mac);
    else
        snprintf(sub, sizeof(sub), "%s", state_label(w, st_buf, sizeof(st_buf)));

    SettingsRow pwr = add_row(s, &y, NULL, "Wi-Fi", sub, NULL, 0,
                              NULL, NULL);
    s->pg.wifi.power_sw = settings_make_switch(s, &pwr, w->powered,
                                               wifi_power_sw_cb);
    if (!w->available) lv_obj_add_state(s->pg.wifi.power_sw, LV_STATE_DISABLED);
    settings_switch_whole_row(&pwr, s->pg.wifi.power_sw);

    SettingsRow ka = add_row(s, &y, NULL, TR(STR_WIFI_KEEP_AWAKE),
                             TR(STR_WIFI_KEEP_AWAKE_SUB), NULL, 0,
                             NULL, NULL);
    s->pg.wifi.keep_awake_sw = settings_make_switch(s, &ka, w->keep_awake,
                                                    wifi_keep_awake_sw_cb);

    if (w->error[0]) {
        char err_buf[256];
        add_row(s, &y, LV_SYMBOL_WARNING, TR(STR_WIFI_CONN_NOTICE),
                i18n_localize(w->error, err_buf, sizeof(err_buf)), NULL, 0,
                NULL, NULL);
    }

    if (w->powered && w->connected && w->ssid[0]) {
        y = add_section(s, y, TR(STR_WIFI_CURRENT_SEC));
        char csub[128];
        snprintf(csub, sizeof(csub), "%s · %d dBm · %d Mbps",
                 w->ip[0] ? w->ip : TR(STR_WIFI_GETTING_IP), w->rssi, w->link_speed_mbps);
        add_row(s, &y, LV_SYMBOL_OK, w->ssid, csub, TR(STR_WIFI_DETAILS), 1,
                wifi_cur_cb, s);
    }

    if (w->powered) {
        y = add_section(s, y, TR(STR_WIFI_NEARBY_SEC));
        add_row(s, &y, LV_SYMBOL_REFRESH,
                w->scanning ? TR(STR_WIFI_SCANNING) : TR(STR_WIFI_RESCAN),
                NULL, NULL, 0, wifi_scan_cb, s);

        if (w->network_count == 0) {
            add_row(s, &y, NULL, TR(STR_WIFI_NO_NETWORKS),
                    NULL, NULL, 0,
                    NULL, NULL);
        } else {
            for (int i = 0; i < w->network_count && i < SETTINGS_WIFI_MAX; i++) {
                const SettingsWifiNetwork *n = &w->networks[i];
                char nsub[96];
                snprintf(nsub, sizeof(nsub), "%s · %d dBm",
                         sec_label(n->security), n->rssi);
                const char *val = n->connected ? TR(STR_CONNECTED)
                                : !n->supported ? TR(STR_NOT_SUPPORTED)
                                : n->saved ? TR(STR_WIFI_SAVED) : NULL;
                const char *ico = n->connected ? LV_SYMBOL_OK
                                : !n->supported ? LV_SYMBOL_CLOSE
                                : LV_SYMBOL_WIFI;
                SettingsRow nr = add_row(s, &y, ico, n->ssid, nsub, val,
                                         n->supported ? 1 : 0, wifi_net_cb, s);
                lv_obj_set_user_data(nr.row, (void *)(intptr_t)i);
                ui_row_set_dim(&nr, !n->supported);
            }
        }
    }
}

void refresh_wifi(SettingsUI *s) {
    if (!s || s->page != PAGE_WIFI) return;
    if (wifi_modal_active(s)) return;
    if (wifi_status_equal(&s->wifi_rendered, &s->wifi)) return;
    if (settings_touch_down()) return;   /* the next tick catches up */
    s->pending_scroll = -1;
    settings_build_page(s);
}
