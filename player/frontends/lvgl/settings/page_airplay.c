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

static lv_obj_t *ap_card(lv_obj_t *parent, int x, int y, int w, int h) {
    lv_obj_t *o = ui_obj_new(parent, x, y, w, h);
    lv_obj_set_style_bg_color(o, C_ELEV, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(o, 16, 0);
    lv_obj_set_style_border_width(o, 1, 0);
    lv_obj_set_style_border_color(o, C_LINE, 0);
    lv_obj_set_style_border_opa(o, LV_OPA_COVER, 0);
    return o;
}

static lv_obj_t *ap_button(SettingsUI *s, lv_obj_t *parent, int x, int y,
                           int w, int h, const char *text, int filled,
                           lv_event_cb_t cb, void *user) {
    lv_obj_t *b = ui_obj_new(parent, x, y, w, h);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(b);
    lv_obj_set_style_radius(b, 14, 0);
    if (filled) {
        lv_obj_set_style_bg_color(b, C_STRONG, 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    } else {
        lv_obj_set_style_bg_color(b, C_ELEV, 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(b, 1, 0);
        lv_obj_set_style_border_color(b, C_LINE, 0);
        lv_obj_set_style_border_opa(b, LV_OPA_COVER, 0);
    }
    ui_style_pressed(b, C_HOVER);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user);
    lv_obj_t *l = ui_label_new(b, text, s->fonts->text_sm,
                               filled ? C_BG : C_TEXT, 0, 0);
    lv_obj_center(l);
    return b;
}

static const char *ap_state_label(const SettingsUI *s) {
    const SettingsAirplayStatus *a = &s->airplay;
    if (!a->available) return "服务未就绪";
    if (!a->enabled) return "已关闭";
    if (a->connecting) return "正在连接…";
    if (a->connected)
        return a->streaming ? "推流中 · ALAC 44.1 kHz" : "已连接 · ALAC 44.1 kHz";
    if (a->scanning) return "正在扫描局域网设备…";
    if (s->wifi.available && !s->wifi.connected) return "请先连接 Wi-Fi";
    return "已开启 · 未连接";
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
        show_toast(s, "无法切换 AirPlay 开关");
        return;
    }
    s->airplay_error_dismissed = 0;
    s->airplay_details = 0;
    if (on && s->wifi.available && !s->wifi.connected)
        show_toast(s, "AirPlay 已开启，请先连接 Wi-Fi");
    else
        show_toast(s, on ? "AirPlay 发射已开启" : "AirPlay 发射已关闭");
}

static void ap_scan_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || !s->hooks.airplay_scan) return;
    if (s->wifi.available && !s->wifi.connected) {
        show_toast(s, "请先在 Wi-Fi 设置中连接网络");
        return;
    }
    if (s->hooks.airplay_scan(s->hooks.ctx) < 0) {
        show_toast(s, "扫描请求失败");
        return;
    }
    s->airplay_error_dismissed = 0;
    show_toast(s, "正在发现局域网 AirPlay 设备…");
}

static void ap_disconnect_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s) return;
    s->airplay_details = 0;
    airplay_close_modals(s);
    if (s->hooks.airplay_disconnect) {
        (void)s->hooks.airplay_disconnect(s->hooks.ctx);
        show_toast(s, "正在断开 AirPlay…");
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
        show_toast(s, "重试失败");
        return;
    }
    if (s->hooks.airplay_connect(s->hooks.ctx, s->airplay_last_id, NULL) >= 0) {
        s->airplay.error[0] = 0;
        s->airplay.connecting = 1;
        s->airplay_error_dismissed = 0;
        s->airplay_modal_dismissed = 0;
        settings_build_page(s);
    } else {
        show_toast(s, "重试失败");
    }
}

static int ap_pin_validate(void *ctx, const char *text, char *err, size_t errn) {
    (void)ctx;
    size_t n = text ? strlen(text) : 0;
    if (n < 1 || n > 31) {
        snprintf(err, errn, "请输入 1-31 位密码或 PIN");
        return -1;
    }
    return 0;
}

static int ap_pin_confirm(void *ctx, const char *text, char *err, size_t errn) {
    SettingsUI *s = (SettingsUI *)ctx;
    if (!s || !s->hooks.airplay_connect || !s->airplay_last_id[0]) {
        snprintf(err, errn, "AirPlay 后端未就绪");
        return -1;
    }
    if (s->hooks.airplay_connect(s->hooks.ctx, s->airplay_last_id, text) < 0) {
        snprintf(err, errn, "发起连接失败");
        return -1;
    }
    s->airplay.connecting = 1;
    s->airplay_error_dismissed = 0;
    s->airplay_modal_dismissed = 0;
    show_toast(s, "正在连接…");
    return 0;
}

static void ap_open_pin_pad(SettingsUI *s, const char *name) {
    if (!s) return;
    if (!s->airplay_pin_pad) {
        lv_obj_t *layer = ui_obj_new(s->overlay, 0, UI_HEADER_H,
                                     UI_SCREEN_W, UI_BODY_H);
        lv_obj_clear_flag(layer, LV_OBJ_FLAG_CLICKABLE);
        s->airplay_pin_pad = ui_textpad_create(layer, s->fonts);
    }
    if (!s->airplay_pin_pad) return;
    UiTextPadConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.title = (name && name[0]) ? name : "AirPlay 设备";
    cfg.placeholder = "输入 AirPlay 密码";
    cfg.hint = "用于需密码验证的 AirPlay 接收端";
    cfg.confirm_label = "连接";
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
        show_toast(s, "连接启动失败");
        return;
    }
    s->airplay.connecting = 1;
    s->airplay_error_dismissed = 0;
    s->airplay_modal_dismissed = 0;
    settings_build_page(s);
}

/* ---- Modals & Details Sheet (mirroring page_bt.c) --------------------- */

static void ap_details_panel(SettingsUI *s) {
    lv_obj_t *sheet = s->airplay_sheet =
        ui_obj_new(s->overlay, 0, UI_FROM_BOTTOM(452), UI_SCREEN_W, 452);
    lv_obj_set_style_bg_color(sheet, C_ELEV, 0);
    lv_obj_set_style_bg_opa(sheet, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(sheet, 18, 0);
    lv_obj_set_style_border_width(sheet, 1, 0);
    lv_obj_set_style_border_color(sheet, C_LINE, 0);
    lv_obj_set_style_border_opa(sheet, LV_OPA_COVER, 0);

    lv_obj_t *handle = ui_obj_new(sheet, 222, 10, 36, 4);
    lv_obj_set_style_bg_color(handle, C_TRACK, 0);
    lv_obj_set_style_bg_opa(handle, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(handle, LV_RADIUS_CIRCLE, 0);

    ui_label_new(sheet, "连接详情", s->fonts->text_lg, C_STRONG, 24, 28);
    lv_obj_t *sub = ui_label_new(
        sheet,
        s->airplay.current_name[0] ? s->airplay.current_name : "AirPlay 设备",
        s->fonts->text_sm, C_DIM, 24, 62);
    ui_label_dot(sub, 432, 26, LV_TEXT_ALIGN_LEFT);

    ui_label_new(sheet, "音频编码", s->fonts->text_base, C_DIM, 24, 104);
    ui_label_new(sheet, s->airplay.codec[0] ? s->airplay.codec : "ALAC",
                 s->fonts->text_base, C_TEXT, 200, 104);

    ui_label_new(sheet, "采样率", s->fonts->text_base, C_DIM, 24, 144);
    lv_obj_t *rate = ui_label_new(sheet, "", s->fonts->text_base, C_TEXT, 200, 144);
    lv_label_set_text_fmt(rate, "%d Hz / 16 bit",
                          s->airplay.sample_rate ? s->airplay.sample_rate : 44100);

    ui_label_new(sheet, "设备地址", s->fonts->text_base, C_DIM, 24, 184);
    char addr[64];
    if (s->airplay.current_ip[0])
        snprintf(addr, sizeof(addr), "%s:%d", s->airplay.current_ip,
                 s->airplay.current_port ? s->airplay.current_port : 7000);
    else
        snprintf(addr, sizeof(addr), "--");
    ui_label_new(sheet, addr, s->fonts->text_base, C_TEXT, 200, 184);

    ui_label_new(sheet, "传输状态", s->fonts->text_base, C_DIM, 24, 224);
    ui_label_new(sheet, s->airplay.streaming ? "实时音频推流中" : "已连接（待机）",
                 s->fonts->text_base, C_TEXT, 200, 224);

    ap_button(s, sheet, 24, 330, 204, 48, "断开连接", 0, ap_disconnect_cb, s);
    ap_button(s, sheet, 252, 330, 204, 48, "完成", 1, ap_details_cb, s);
}

static void ap_connecting_modal(SettingsUI *s) {
    lv_obj_t *ov = s->airplay_modal =
        ui_obj_new(s->overlay, 0, 0, UI_SCREEN_W, UI_CONTENT_H);
    lv_obj_set_style_bg_color(ov, C_SCRIM, 0);
    lv_obj_set_style_bg_opa(ov, LV_OPA_70, 0);
    lv_obj_t *panel = ap_card(ov, 60, 220 + UI_PANEL_EXTRA / 2, 360, 260);

    (void)ui_airplay_icon_new(panel, 36, C_ACCENT, (360 - 36) / 2, 26);

    lv_obj_t *t = ui_label_new(panel, "正在连接", s->fonts->text_lg,
                               C_STRONG, 0, 86);
    lv_obj_set_width(t, 360);
    lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);

    const char *who = s->airplay_target_name[0] ? s->airplay_target_name
                    : (s->airplay.current_name[0] ? s->airplay.current_name
                                                  : "AirPlay 设备");
    lv_obj_t *dn = ui_label_new(panel, who, s->fonts->text_base, C_TEXT, 20, 126);
    ui_label_dot(dn, 320, 30, LV_TEXT_ALIGN_CENTER);

    ap_button(s, panel, 24, 196, 312, 44, "关闭", 0, ap_modal_close_cb, s);
}

/* ---- Page Builder & Refresh ------------------------------------------- */

void build_airplay(SettingsUI *s) {
    const SettingsAirplayStatus *a = &s->airplay;
    s->airplay_rendered = *a;
    int y = 12;

    y = add_section(s, y, "AirPlay 发射（实验）");
    SettingsRow sw_row = add_row(s, y, 96, UI_ICON_AIRPLAY, "AirPlay 发射",
                                 ap_state_label(s), NULL, 0, NULL, NULL);
    ui_label_dot(sw_row.title, 260, 34, LV_TEXT_ALIGN_LEFT);
    ui_label_dot(sw_row.sub, 300, 26, LV_TEXT_ALIGN_LEFT);
    s->pg.airplay.enable_sw = settings_make_switch(s, &sw_row, a->enabled,
                                                   ap_enable_sw_cb);
    if (!a->available)
        lv_obj_add_state(s->pg.airplay.enable_sw, LV_STATE_DISABLED);
    y += 104;

    if (a->error[0] && !s->airplay_error_dismissed) {
        lv_obj_t *err = ap_card(s->host, 24, y, 432, 92);
        ui_label_new(err, "连接失败", s->fonts->text_base, C_WARN, 16, 12);
        lv_obj_t *txt = ui_label_new(err, a->error, s->fonts->text_xs, C_DIM,
                                     16, 44);
        ui_label_dot(txt, 210, 36, LV_TEXT_ALIGN_LEFT);
        ap_button(s, err, 238, 24, 80, 42, "关闭", 0, ap_error_close_cb, s);
        ap_button(s, err, 326, 24, 90, 42, "重试", 1, ap_retry_cb, s);
        y += 108;
    }

    if (a->enabled && a->connected) {
        lv_obj_t *card = ap_card(s->host, 24, y, 432, 160);
        ui_airplay_icon_new(card, 32, C_ACCENT, 22, 22);
        lv_obj_t *n = ui_label_new(
            card, a->current_name[0] ? a->current_name : "AirPlay 设备",
            s->fonts->text_lg, C_STRONG, 76, 16);
        ui_label_dot(n, 336, 32, LV_TEXT_ALIGN_LEFT);
        lv_obj_t *line = ui_label_new(card, "", s->fonts->text_sm, C_DIM, 76, 52);
        lv_label_set_text_fmt(line, "AirPlay 2 · %s %d Hz",
                              a->codec[0] ? a->codec : "ALAC",
                              a->sample_rate ? a->sample_rate : 44100);
        ap_button(s, card, 20, 94, 194, 50, "断开", 0, ap_disconnect_cb, s);
        ap_button(s, card, 222, 94, 194, 50, "连接详情", 0, ap_details_cb, s);
        y += 176;
    }

    if (a->enabled) {
        y = add_section(s, y, "可用设备");
        add_row(s, y, 80, LV_SYMBOL_REFRESH,
                a->scanning ? "正在扫描…" : "扫描附近的设备",
                NULL, NULL, 0, ap_scan_cb, s);
        y += 88;

        if (a->device_count == 0) {
            const char *empty_msg = a->scanning
                                        ? "正在搜索局域网 AirPlay 设备…"
                                        : ((s->wifi.available && !s->wifi.connected)
                                               ? "请先连接 Wi-Fi 后扫描"
                                               : "未发现设备，轻触上方扫描");
            SettingsRow er = add_row(s, y, 80, NULL, empty_msg, NULL, NULL, 0, NULL, NULL);
            lv_obj_set_style_text_color(er.title, C_DIM, 0);
        } else {
            for (int i = 0; i < a->device_count && i < SETTINGS_AIRPLAY_MAX; i++) {
                const SettingsAirplayDevice *d = &a->devices[i];
                char dsub[96];
                if (d->requires_pw)
                    snprintf(dsub, sizeof(dsub), "%s · 需要密码", d->ip);
                else if (d->acl >= 2)
                    snprintf(dsub, sizeof(dsub), "%s · 仅家庭成员", d->ip);
                else
                    snprintf(dsub, sizeof(dsub), "%s", d->ip);

                const char *val = d->connected ? "已连接"
                                : d->is_airplay2 ? "AirPlay 2" : "AirPlay";
                SettingsRow dr = add_row(s, y, 88, UI_ICON_AIRPLAY,
                                         d->name[0] ? d->name : d->id,
                                         dsub, val, 1, ap_dev_row_cb, s);
                lv_obj_set_user_data(dr.row, (void *)(intptr_t)i);
                if (d->connected) {
                    lv_obj_set_style_image_recolor(dr.icon, C_ACCENT, 0);
                    lv_obj_set_style_text_color(dr.value, C_ACCENT, 0);
                }
                y += 88;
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
