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
    if (!sec || !strcmp(sec, "open")) return "开放";
    if (!strcmp(sec, "wep")) return "WEP";
    if (!strcmp(sec, "wpa_psk")) return "WPA";
    if (!strcmp(sec, "wpa2_psk")) return "WPA2";
    if (!strcmp(sec, "wpa2_wpa3")) return "WPA2/WPA3";
    if (!strcmp(sec, "wpa3_only")) return "仅 WPA3（不支持）";
    if (!strcmp(sec, "eap")) return "企业网 802.1X（不支持）";
    return sec;
}

static const char *state_label(const SettingsWifiStatus *w) {
    if (!w->available) return "硬件未就绪";
    if (!w->powered || !strcmp(w->state, "off")) return "已关闭";
    if (!strcmp(w->state, "starting")) return "正在开启…";
    if (!strcmp(w->state, "connecting")) return "正在连接…";
    if (!strcmp(w->state, "obtaining_ip")) return "正在获取 IP…";
    if (w->connected && w->ssid[0]) return "已连接";
    if (w->scanning || !strcmp(w->state, "scanning")) return "正在扫描…";
    if (!strcmp(w->state, "error") && w->error[0]) return w->error;
    return "未连接";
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

static void wifi_sheet_shade_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || lv_event_get_target(e) != s->wifi_sheet) return;
    lv_obj_delete(s->wifi_sheet);
    s->wifi_sheet = NULL;
}

static void wifi_disconnect_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s) return;
    wifi_close_modals(s);
    if (s->hooks.wifi_disconnect) {
        (void)s->hooks.wifi_disconnect(s->hooks.ctx);
        show_toast(s, "正在断开 Wi-Fi…");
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
        show_toast(s, "已忘记该网络");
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
        show_toast(s, "正在连接…");
    }
}

static void wifi_show_sheet(SettingsUI *s, const char *ssid, int connected,
                            int saved) {
    if (!s || !ssid || !ssid[0]) return;
    wifi_close_modals(s);
    snprintf(s->wifi_target_ssid, sizeof(s->wifi_target_ssid), "%s", ssid);

    lv_obj_t *ov = ui_obj_new(s->overlay, 0, 0, UI_SCREEN_W, UI_CONTENT_H);
    lv_obj_set_style_bg_color(ov, C_SCRIM, 0);
    lv_obj_set_style_bg_opa(ov, LV_OPA_70, 0);
    lv_obj_add_flag(ov, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(ov, wifi_sheet_shade_cb, LV_EVENT_CLICKED, s);
    s->wifi_sheet = ov;

    const int cw = 412;
    const int ch = connected ? 376 : 292;
    lv_obj_t *card = ui_obj_new(ov, (UI_SCREEN_W - cw) / 2,
                                UI_CENTER_Y(ch), cw, ch);
    lv_obj_set_style_bg_color(card, C_ELEV, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, C_LINE, 0);
    lv_obj_set_style_border_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 8, 0);

    lv_obj_t *t = ui_label_new(card, ssid, s->fonts->text_lg, C_STRONG, 24, 20);
    ui_label_dot(t, cw - 48, 34, LV_TEXT_ALIGN_LEFT);

    int y = 66;
    if (connected) {
        char info[192];
        snprintf(info, sizeof(info),
                 "IP：%s\nMAC：%s\n信号：%d dBm · 速率：%d Mbps",
                 s->wifi.ip[0] ? s->wifi.ip : "获取中",
                 s->wifi.mac[0] ? s->wifi.mac : "--",
                 s->wifi.rssi, s->wifi.link_speed_mbps);
        lv_obj_t *lbl = ui_label_new(card, info, s->fonts->text_sm, C_DIM, 24, y);
        lv_obj_set_width(lbl, cw - 48);
        lv_label_set_long_mode(lbl, LV_LABEL_LONG_WRAP);
        lv_obj_set_style_text_line_space(lbl, 6, 0);
        y += 96;
        ui_button(card, 24, y, cw - 48, 56, "断开连接",
                  s->fonts->text_base, UI_BTN_OUTLINE, wifi_disconnect_cb, s);
        y += 68;
    } else if (saved) {
        ui_button(card, 24, y, cw - 48, 56, "连接此网络",
                  s->fonts->text_base, UI_BTN_ACCENT, wifi_connect_saved_cb, s);
        y += 68;
    }
    if (saved || connected) {
        ui_button(card, 24, y, cw - 48, 56, "忘记网络",
                  s->fonts->text_base, UI_BTN_DANGER, wifi_forget_cb, s);
        y += 68;
    }
    ui_button(card, 24, y, cw - 48, 52, "取消",
              s->fonts->text_base, UI_BTN_OUTLINE, wifi_sheet_close_cb, s);
}

static int wifi_pwd_validate(void *ctx, const char *text, char *err,
                             size_t errn) {
    (void)ctx;
    size_t n = text ? strlen(text) : 0;
    if (n < 8 || n > 63) {
        snprintf(err, errn, "WPA2 密码需为 8-63 位字符");
        return -1;
    }
    return 0;
}

static int wifi_pwd_confirm(void *ctx, const char *text, char *err,
                            size_t errn) {
    SettingsUI *s = (SettingsUI *)ctx;
    if (!s || !s->hooks.wifi_connect || !s->wifi_target_ssid[0]) {
        snprintf(err, errn, "Wi-Fi 后端未就绪");
        return -1;
    }
    if (s->hooks.wifi_connect(s->hooks.ctx, s->wifi_target_ssid, text) < 0) {
        snprintf(err, errn, "发起连接失败");
        return -1;
    }
    show_toast(s, "正在连接…");
    return 0;
}

static void wifi_open_pwd_pad(SettingsUI *s, const char *ssid) {
    if (!s || !ssid || !ssid[0]) return;
    if (!s->wifi_pwd_pad) {
        lv_obj_t *layer = ui_obj_new(s->overlay, 0, UI_HEADER_H,
                                     UI_SCREEN_W, UI_BODY_H);
        lv_obj_clear_flag(layer, LV_OBJ_FLAG_CLICKABLE);
        s->wifi_pwd_pad = ui_textpad_create(layer, s->fonts);
    }
    if (!s->wifi_pwd_pad) return;
    snprintf(s->wifi_target_ssid, sizeof(s->wifi_target_ssid), "%s", ssid);
    UiTextPadConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.title = s->wifi_target_ssid;
    cfg.placeholder = "输入 Wi-Fi 密码";
    cfg.hint = "WPA/WPA2 密码（8-63 位 ASCII）";
    cfg.confirm_label = "连接";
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
    if (!s || !s->pg.wifi.power_sw || s->pg.wifi.updating) return;
    int on = lv_obj_has_state(s->pg.wifi.power_sw, LV_STATE_CHECKED) ? 1 : 0;
    if (s->hooks.pause_gpu) s->hooks.pause_gpu(s->hooks.ctx, 450.0);
    if (!s->hooks.wifi_set_powered ||
        s->hooks.wifi_set_powered(s->hooks.ctx, on) < 0) {
        s->pg.wifi.updating = 1;
        lv_obj_set_state(s->pg.wifi.power_sw, LV_STATE_CHECKED, on ? 0 : 1);
        s->pg.wifi.updating = 0;
        show_toast(s, "无法切换 Wi-Fi 开关");
        return;
    }
    show_toast(s, on ? "正在开启 Wi-Fi…" : "正在关闭 Wi-Fi…");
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
        show_toast(s, "保存失败");
        return;
    }
}

static void wifi_scan_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || !s->hooks.wifi_scan) return;
    if (s->hooks.wifi_scan(s->hooks.ctx) < 0) {
        show_toast(s, "扫描请求失败");
        return;
    }
    show_toast(s, "正在扫描 2.4 GHz 网络…");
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
        show_toast(s, "当前硬件仅支持 WPA/WPA2-PSK 与开放网络");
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
            show_toast(s, "正在连接开放网络…");
        }
        return;
    }
    wifi_open_pwd_pad(s, n->ssid);
}

void build_wifi(SettingsUI *s) {
    const SettingsWifiStatus *w = &s->wifi;
    s->wifi_rendered = *w;
    int y = 12;

    y = add_section(s, y, "无线网络（2.4 GHz）");
    char sub[96];
    if (!w->available)
        snprintf(sub, sizeof(sub), "硬件不可用");
    else if (w->mac[0])
        snprintf(sub, sizeof(sub), "%s · %s", state_label(w), w->mac);
    else
        snprintf(sub, sizeof(sub), "%s", state_label(w));

    SettingsRow pwr = add_row(s, y, 96, LV_SYMBOL_WIFI, "Wi-Fi", sub, NULL, 0,
                              NULL, NULL);
    ui_label_dot(pwr.title, 260, 34, LV_TEXT_ALIGN_LEFT);
    ui_label_dot(pwr.sub, 300, 26, LV_TEXT_ALIGN_LEFT);
    s->pg.wifi.power_sw = settings_make_switch(s, &pwr, w->powered,
                                               wifi_power_sw_cb);
    if (!w->available) lv_obj_add_state(s->pg.wifi.power_sw, LV_STATE_DISABLED);
    y += 96;

    SettingsRow ka = add_row(s, y, 108, LV_SYMBOL_POWER, "休眠时保持 Wi-Fi",
                             "息屏不进入深度休眠", NULL, 0,
                             NULL, NULL);
    ui_label_dot(ka.title, 260, 34, LV_TEXT_ALIGN_LEFT);
    ui_label_dot(ka.sub, 300, 26, LV_TEXT_ALIGN_LEFT);
    s->pg.wifi.keep_awake_sw = settings_make_switch(s, &ka, w->keep_awake,
                                                    wifi_keep_awake_sw_cb);
    y += 116;

    if (w->error[0]) {
        add_row(s, y, 88, LV_SYMBOL_WARNING, "连接提示", w->error, NULL, 0,
                NULL, NULL);
        y += 96;
    }

    if (w->powered && w->connected && w->ssid[0]) {
        y = add_section(s, y, "当前连接");
        char csub[128];
        snprintf(csub, sizeof(csub), "%s · %d dBm · %d Mbps",
                 w->ip[0] ? w->ip : "获取 IP 中", w->rssi, w->link_speed_mbps);
        add_row(s, y, 96, LV_SYMBOL_OK, w->ssid, csub, "详情", 1,
                wifi_cur_cb, s);
        y += 104;
    }

    if (w->powered) {
        y = add_section(s, y, "附近网络");
        add_row(s, y, 80, LV_SYMBOL_REFRESH,
                w->scanning ? "正在扫描…" : "重新扫描",
                NULL, NULL, 0, wifi_scan_cb, s);
        y += 88;

        if (w->network_count == 0) {
            add_row(s, y, 80, NULL, "暂无网络",
                    NULL, NULL, 0,
                    NULL, NULL);
        } else {
            for (int i = 0; i < w->network_count && i < SETTINGS_WIFI_MAX; i++) {
                const SettingsWifiNetwork *n = &w->networks[i];
                char nsub[96];
                snprintf(nsub, sizeof(nsub), "%s · %d dBm",
                         sec_label(n->security), n->rssi);
                const char *val = n->connected ? "已连接"
                                : !n->supported ? "不支持"
                                : n->saved ? "已保存" : NULL;
                const char *ico = n->connected ? LV_SYMBOL_OK
                                : !n->supported ? LV_SYMBOL_CLOSE
                                : LV_SYMBOL_WIFI;
                SettingsRow nr = add_row(s, y, 88, ico, n->ssid, nsub, val,
                                         n->supported ? 1 : 0, wifi_net_cb, s);
                lv_obj_set_user_data(nr.row, (void *)(intptr_t)i);
                if (!n->supported) {
                    lv_obj_set_style_text_color(nr.title, C_DIM, 0);
                    lv_obj_set_style_text_color(nr.icon, C_DIM, 0);
                }
                y += 88;
            }
        }
    }
}

void refresh_wifi(SettingsUI *s) {
    if (!s || s->page != PAGE_WIFI) return;
    if (wifi_modal_active(s)) return;
    if (wifi_status_equal(&s->wifi_rendered, &s->wifi)) return;
    s->pending_scroll = -1;
    settings_build_page(s);
}
