#include "frontends/lvgl/settings/internal.h"
#include "frontends/lvgl/ui/assets/airplay_icon.h"
#include "frontends/lvgl/app/app_runtime.h"
#include "shared/fsutil.h"
#include "shared/log.h"
#include "frontends/lvgl/settings/touch_test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ---- 60 Hz touch opt-in (advanced) --------------------------------- */
/* The preference is a one-line file the player's boot hook reads before it
 * opens /dev/input/event1.  Enabling it requires a reboot because the touch
 * driver is swapped at startup. */
static const char *touch60_conf_path(char *buf, size_t cap) {
    snprintf(buf, cap, "%s/touch60.conf", music_config_dir());
    return buf;
}

static int touch60_available(void) {
#ifdef MUSICOS_HOST
    /* Host dumps can force the row on to review the switch layout. */
    return getenv("MUSICOS_TOUCH60_AVAILABLE") != NULL;
#else
    return access("/data/touch60.ko", R_OK) == 0 &&
           access("/data/touchinfo", X_OK) == 0 &&
           access("/data/touch60-apply.sh", X_OK) == 0;
#endif
}

static int touch60_enabled(void) {
    char path[256], line[64];
    FILE *f = fopen(touch60_conf_path(path, sizeof(path)), "re");
    int on = 0;
    if (!f) return 0;
    while (fgets(line, sizeof(line), f)) {
        if (!strncmp(line, "enabled=1", 9)) { on = 1; break; }
    }
    fclose(f);
    return on;
}

static int touch60_set_enabled(int on) {
    char path[256];
    touch60_conf_path(path, sizeof(path));
    return fsutil_write_atomic_fmt(path, "enabled=%d\n", on ? 1 : 0);
}

static void touch60_modal_close(SettingsUI *s) {
    if (s->touch60_modal) {
        lv_obj_delete(s->touch60_modal);
        s->touch60_modal = NULL;
    }
}

static void touch60_modal_reboot_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s) return;
    touch60_modal_close(s);
    if (s->hooks.request_reboot) s->hooks.request_reboot(s->hooks.ctx);
}

static void touch60_modal_later_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s) return;
    touch60_modal_close(s);
    show_toast(s, "已保存；重启后生效");
}

static void touch60_show_modal(SettingsUI *s, int on) {
    if (!s || s->touch60_modal) touch60_modal_close(s);

    lv_obj_t *ov = ui_obj_new(s->overlay, 0, 0, UI_SCREEN_W, UI_CONTENT_H);
    lv_obj_set_style_bg_color(ov, C_SCRIM, 0);
    lv_obj_set_style_bg_opa(ov, LV_OPA_70, 0);
    lv_obj_add_flag(ov, LV_OBJ_FLAG_CLICKABLE);
    s->touch60_modal = ov;

    const int cw = 400, ch = 320;
    lv_obj_t *card = ui_obj_new(ov, (UI_SCREEN_W - cw) / 2,
                                UI_CENTER_Y(ch), cw, ch);
    lv_obj_set_style_bg_color(card, C_ELEV, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, C_LINE, 0);
    lv_obj_set_style_border_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 6, 0);

    ui_label_new(card, "需要重启", s->fonts->text_lg, C_STRONG, 24, 18);
    lv_obj_t *body = ui_label_new(card,
        on ? "60Hz 触屏输入已开启。\n重启后由新的触摸驱动接管，"
             "选择立即重启或稍后手动重启。"
           : "60Hz 触屏输入已关闭。\n重启后恢复原触摸驱动，"
             "选择立即重启或稍后手动重启。",
        s->fonts->text_sm, C_DIM, 24, 64);
    lv_obj_set_width(body, cw - 48);
    lv_label_set_long_mode(body, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_line_space(body, 6, 0);

    ui_button(card, 24, 156, cw - 48, 64, "立即重启",
              s->fonts->text_base, UI_BTN_DANGER, touch60_modal_reboot_cb, s);
    ui_button(card, 24, 232, cw - 48, 64, "稍后手动重启",
              s->fonts->text_base, UI_BTN_OUTLINE, touch60_modal_later_cb, s);
}

static void touch60_switch_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    int on;
    if (!s || !s->pg.advanced.touch60_switch || s->pg.advanced.touch60_updating) return;
    on = lv_obj_has_state(s->pg.advanced.touch60_switch, LV_STATE_CHECKED) ? 1 : 0;
    if (touch60_set_enabled(on) != 0) {
        s->pg.advanced.touch60_updating = 1;
        lv_obj_set_state(s->pg.advanced.touch60_switch, LV_STATE_CHECKED, on ? 0 : 1);
        s->pg.advanced.touch60_updating = 0;
        show_toast(s, "无法保存设置");
        return;
    }
    s->pg.advanced.touch60_updating = 1;
    lv_obj_set_state(s->pg.advanced.touch60_switch, LV_STATE_CHECKED, on);
    s->pg.advanced.touch60_updating = 0;
    touch60_show_modal(s, on);
}

static void ssh_switch_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || !s->pg.advanced.ssh_switch || s->pg.advanced.ssh_updating) return;
    int on = lv_obj_has_state(s->pg.advanced.ssh_switch, LV_STATE_CHECKED) ? 1 : 0;
    if (s->hooks.pause_gpu) s->hooks.pause_gpu(s->hooks.ctx, 450.0);
    if (!s->hooks.wifi_set_ssh || s->hooks.wifi_set_ssh(s->hooks.ctx, on) < 0) {
        s->pg.advanced.ssh_updating = 1;
        lv_obj_set_state(s->pg.advanced.ssh_switch, LV_STATE_CHECKED, on ? 0 : 1);
        s->pg.advanced.ssh_updating = 0;
        show_toast(s, "无法保存 SSH 设置");
        return;
    }
    show_toast(s, on ? "已启用无线 SSH（需配置公钥并开启 Wi-Fi）"
                     : "已关闭无线 SSH");
}

static void ssh_format_sub(const SettingsWifiStatus *w, char *buf, size_t cap) {
    if (w->ssh_running && w->ip[0])
        snprintf(buf, cap, "运行中 · ssh root@%s", w->ip);
    else if (w->ssh_enabled && !w->ssh_has_keys)
        snprintf(buf, cap, "未配置 authorized_keys");
    else if (w->ssh_enabled && !w->powered)
        snprintf(buf, cap, "已启用 · 开启 Wi-Fi 后生效");
    else
        snprintf(buf, cap, "仅公钥认证");
}

void build_root(SettingsUI *s) {
    int y = 12;
    const int rh = 84;
    y = add_section(s, y, "系统");
    SettingsRow r;

    r = add_row(s, y, rh, LV_SYMBOL_SETTINGS, "关于本机",
                NULL, NULL, 1, nav_row_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_ABOUT);
    y += rh;

    r = add_row(s, y, 92, LV_SYMBOL_DRIVE, "存储与音乐库",
                "内部 0 · SD 0", "0 首", 1, nav_row_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_STORAGE);
    s->pg.root.storage = r;
    y += 92;

    r = add_row(s, y, rh, LV_SYMBOL_GPS, "区域与时间",
                NULL, NULL, 1, nav_row_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_REGION);
    y += rh;

    r = add_row(s, y, rh, LV_SYMBOL_IMAGE, "显示",
                NULL, NULL, 1, nav_row_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_DISPLAY);
    y += rh;

    r = add_row(s, y, rh, LV_SYMBOL_POWER, "电源管理",
                NULL, NULL, 1, nav_row_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_POWER);
    s->pg.root.power = r;
    y += rh;

    r = add_row(s, y, rh, LV_SYMBOL_PLAY, "播放",
                NULL, NULL, 1, nav_row_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_PLAYBACK);
    y += rh;

    r = add_row(s, y, rh, LV_SYMBOL_AUDIO, "声音",
                NULL, NULL, 1, nav_row_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_SOUND);
    y += rh;

    y = add_section(s, y + 16, "连接");
    r = add_row(s, y, rh, LV_SYMBOL_USB, "USB 模式",
                NULL,
#ifdef MUSICOS_HOST
                "预览模式",
#else
                NULL,
#endif
                1, nav_row_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_USB);
    y += rh;

    r = add_row(s, y, rh, LV_SYMBOL_BLUETOOTH, "蓝牙",
                NULL,
#ifdef MUSICOS_HOST
                "仅设备可用",
#else
                NULL,
#endif
                1, nav_row_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_BLUETOOTH);
    y += rh;

    const char *wsub = s->wifi.connected && s->wifi.ssid[0] ? s->wifi.ssid
                     : s->wifi.powered ? "未连接" : "已关闭";
    r = add_row(s, y, 92, LV_SYMBOL_WIFI, "Wi-Fi", wsub,
                s->wifi.connected ? "已连接" : (s->wifi.powered ? "已开启" : "已关闭"),
                1, nav_row_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_WIFI);
    s->pg.root.wifi = r;
    y += 92;

    const char *apsub = s->airplay.connected && s->airplay.current_name[0]
                            ? s->airplay.current_name
                            : (s->airplay.enabled ? "未连接" : "已关闭");
    const char *apval = s->airplay.connected ? "已连接"
                      : (s->airplay.enabled ? "已开启" : "已关闭");
    r = add_row(s, y, 92, UI_ICON_AIRPLAY, "AirPlay", apsub, apval,
                1, nav_row_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_AIRPLAY);
    s->pg.root.airplay = r;
    y += 92;

    const char *websub = !strcmp(s->web.mode, "lan")
                             ? (s->web.running && s->web.url[0] ? s->web.url : "局域网模式")
                       : !strcmp(s->web.mode, "tunnel") ? "仅 SSH 隧道" : "已关闭";
    const char *webval = !strcmp(s->web.mode, "lan") ? "局域网"
                       : !strcmp(s->web.mode, "tunnel") ? "隧道" : "已关闭";
    r = add_row(s, y, 92, LV_SYMBOL_REFRESH, "Web 与同步服务", websub, webval,
                1, nav_row_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_WEB);
    s->pg.root.web = r;
}

static void about_version_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s) return;
    uint32_t now = lv_tick_get();
    if (s->version_taps > 0 && now - s->version_last_ms > 2000)
        s->version_taps = 0;
    s->version_last_ms = now;
    s->version_taps++;
    if (s->version_taps < 7) return;

    s->version_taps = 0;
    if (s->depth >= STACK_MAX) return;
    settings_push_current(s, PAGE_DEVICE_INFO);
    LOG_I("settings", "device info entry (7 taps) depth=%d\n", s->depth);
    settings_build_page(s);
}

void build_about(SettingsUI *s) {
    SettingsAbout a;
    read_release(&a);
    int y = 12;
    y = add_section(s, y, "设备与系统");
    s->pg.about.version = add_row(s, y, 104, NULL, "系统版本", a.version_sub,
                               a.version, 0, about_version_cb, s);
    y += 104;
    add_row(s, y, 100, NULL, "设备型号", a.model_sub, a.model, 0, NULL, NULL);
    y += 100;
    add_row(s, y, 100, NULL, "序列号", a.serial_source, a.serial, 0, NULL, NULL);
    y += 100;
    add_row(s, y, 100, NULL, "内核", a.kernel_sub, a.kernel, 0, NULL, NULL);
    y += 100;

    char usage[64];
    y = add_section(s, y + 12, "存储");
    format_usage(usage, sizeof(usage), s->status.internal_used,
                 s->status.internal_total);
    s->pg.about.internal = add_row(s, y, 84, NULL, "内部存储", NULL,
                                usage, 0, NULL, NULL);
    y += 84;
    if (s->status.sd_mounted)
        format_usage(usage, sizeof(usage), s->status.sd_used,
                     s->status.sd_total);
    else
        snprintf(usage, sizeof(usage), "%s", "未挂载");
    s->pg.about.sd = add_row(s, y, 84, NULL, "SD 卡", NULL,
                          usage, 0, NULL, NULL);
    y += 84;

    y = add_section(s, y + 12, "区域");
    s->pg.about.region = add_row(s, y, 84, NULL, "区域", NULL,
                              a.region, 0, NULL, NULL);
}

void refresh_about(SettingsUI *s) {
    char buf[64];
    if (s->pg.about.internal.value) {
        format_usage(buf, sizeof(buf), s->status.internal_used,
                     s->status.internal_total);
        lv_label_set_text(s->pg.about.internal.value, buf);
    }
    if (s->pg.about.sd.value) {
        if (s->status.sd_mounted) {
            format_usage(buf, sizeof(buf), s->status.sd_used,
                         s->status.sd_total);
        } else {
            snprintf(buf, sizeof(buf), "%s", "未挂载");
        }
        lv_label_set_text(s->pg.about.sd.value, buf);
    }
}

static void device_info_row(SettingsUI *s, int *y, const char *title,
                            const char *value, const char *sub) {
    add_row(s, *y, 92, NULL, title, sub, value, 0, NULL, NULL);
    *y += 92;
}

void build_device_info(SettingsUI *s) {
    SettingsNvpInfo nvp;
    nvp_read_info_full(&nvp);

    int y = 12;
    if (!nvp.available) {
        lv_obj_t *note = ui_label_new(s->host, "NVP 驱动不可用",
            s->fonts->text_sm, C_WARN, 24, y);
        lv_obj_set_width(note, 432);
        y += 40;
    }

    y = add_section(s, y, "NVP 记录");
    device_info_row(s, &y, "序列号", nvp.serial, NULL);
    device_info_row(s, &y, "型号 ID", nvp.model_id, nvp.model_name);
    device_info_row(s, &y, "产品串", nvp.product, "NVP fpi");
    device_info_row(s, &y, "产品代码", nvp.pcd, "NVP pcd");
    device_info_row(s, &y, "区域", nvp.region, "NVP shp");
    device_info_row(s, &y, "颜色", nvp.color, "NVP clv");

    y = add_section(s, y + 8, "工厂信息");
    device_info_row(s, &y, "主板", nvp.pwb, NULL);
    device_info_row(s, &y, "PDM ID", nvp.pdm, NULL);
    device_info_row(s, &y, "生产日期", nvp.mfg_date, NULL);

    y = add_section(s, y + 8, "服务信息");
    device_info_row(s, &y, "签名配置", nvp.kas_profile, NULL);
    device_info_row(s, &y, "蓝牙 MAC", nvp.bt_mac, NULL);
    device_info_row(s, &y, "NVP 驱动", nvp.available ? "已加载" : "不可用",
                    "/dev/icx_nvp/009");

    y = add_section(s, y + 12, "入口");
    SettingsRow r = add_row(s, y, 84, LV_SYMBOL_SETTINGS, "高级设置",
                            NULL, NULL, 1, nav_row_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_ADVANCED);
}

/* Advanced settings exposes diagnostics, tuning, and experimental toggles. */
void build_advanced(SettingsUI *s) {
    load_power(s);
    int y = 12;
    y = add_section(s, y, "性能");
    const PowerOptionTable *perf = &OPTION_TABLES[OPT_PERF_MODE];
    SettingsRow r = add_row(s, y, 84, LV_SYMBOL_POWER, "高性能模式",
                            NULL,
                            option_label(perf, s->power.perf_mode), 1,
                            option_nav_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)OPT_PERF_MODE);
    y += 100;

    y = add_section(s, y, "无线调试");
    char ssh_sub[96];
    ssh_format_sub(&s->wifi, ssh_sub, sizeof(ssh_sub));
    SettingsRow sr = add_row(s, y, 108, LV_SYMBOL_WIFI, "无线 SSH 调试",
                             ssh_sub, NULL, 0, NULL, NULL);
    ui_label_dot(sr.title, 260, 34, LV_TEXT_ALIGN_LEFT);
    ui_label_dot(sr.sub, 300, 28, LV_TEXT_ALIGN_LEFT);
    s->pg.advanced.ssh_row = sr;
    s->pg.advanced.ssh_switch = settings_make_switch(s, &sr, s->wifi.ssh_enabled,
                                                     ssh_switch_cb);
    y += 124;

    y = add_section(s, y, "能力开关");
    add_row(s, y, 84, LV_SYMBOL_SD_CARD, "ext4 介质",
            NULL, "未实现", 0, NULL, NULL);
    y += 84;
    add_row(s, y, 84, LV_SYMBOL_FILE, "MTP",
            NULL, "未实现", 0, NULL, NULL);
    y += 84;
    add_row(s, y, 84, LV_SYMBOL_WIFI, "USB 网络 + SSH",
            NULL, "未实现", 0, NULL, NULL);

    y += 108;
    y = add_section(s, y, "输入");
    if (touch60_available()) {
        SettingsRow t = add_row(s, y, 108, LV_SYMBOL_EDIT, "60Hz 触屏输入",
                                "实验 · 重启后生效", NULL, 0, NULL, NULL);
        ui_label_dot(t.title, 280, 34, LV_TEXT_ALIGN_LEFT);
        ui_label_dot(t.sub, 300, 28, LV_TEXT_ALIGN_LEFT);
        s->pg.advanced.touch60_switch = settings_make_switch(s, &t, touch60_enabled(),
                                                 touch60_switch_cb);
    } else {
        add_row(s, y, 84, LV_SYMBOL_EDIT, "60Hz 触屏输入",
                NULL, "未安装", 0, NULL, NULL);
    }
    y += 116;

    SettingsRow tt = add_row(s, y, 84, LV_SYMBOL_EDIT, "触屏测试",
                             NULL, NULL, 1,
                             nav_row_cb, s);
    lv_obj_set_user_data(tt.row, (void *)(intptr_t)PAGE_TOUCH_TEST);
    y += 96;

    /* The split shell has no DAC volume-table RPC yet: the calibration page
     * only toasted "硬件音量表不可用".  Hide the entry instead of offering a
     * dead page (device 2026-12-14). */
    if (ui_audio_cal_hw_available()) {
        y = add_section(s, y, "校准");
        char cal_value[16];
        snprintf(cal_value, sizeof(cal_value), "%d/%d",
                 ui_volume_cal_saved_count(), VOLUME_CAL_ROUTE_COUNT);
        s->pg.sound.advanced_cal = add_row(
            s, y, 84, LV_SYMBOL_AUDIO, "音量步进校准",
            NULL, cal_value, 1,
            nav_row_cb, s);
        lv_obj_set_user_data(s->pg.sound.advanced_cal.row,
                             (void *)(intptr_t)PAGE_CAL);
        y += 96;
    }

    y = add_section(s, y, "诊断");
    SettingsRow logs = add_row(s, y, 84, LV_SYMBOL_FILE, "日志查看器",
                               NULL, NULL, 1,
                               nav_row_cb, s);
    lv_obj_set_user_data(logs.row, (void *)(intptr_t)PAGE_LOGS);

#ifdef MUSICOS_HOST
    /* Host-only: render the reboot modal for visual review. */
    if (getenv("MUSICOS_TOUCH60_MODAL")) touch60_show_modal(s, 1);
#endif
}

static void touch_test_close_cb(void *ctx) {
    settings_ui_back((SettingsUI *)ctx);
}

void build_touch_test(SettingsUI *s) {
    if (!s) return;
    if (s->touch_test) {
        touch_test_destroy(s->touch_test);
        s->touch_test = NULL;
    }
    s->touch_test = touch_test_create(s->overlay, s->fonts,
                                      touch_test_close_cb, s);
    if (s->touch_test) lv_obj_move_foreground(touch_test_obj(s->touch_test));
}

/* Live update for the root list: library counts and scan state. */
void refresh_root(SettingsUI *s) {
    if (!s->pg.root.storage.row) return;
    SettingsStatus *st = &s->status;
    int total = st->internal_tracks + st->sd_tracks;
    char buf[96];

    snprintf(buf, sizeof(buf), "%d 首", total);
    if (s->pg.root.storage.value)
        lv_label_set_text(s->pg.root.storage.value, buf);
    snprintf(buf, sizeof(buf), "内部 %d · SD %d%s",
             st->internal_tracks, st->sd_tracks,
             st->scanning ? " · 扫描中" : "");
    if (s->pg.root.storage.sub)
        lv_label_set_text(s->pg.root.storage.sub, buf);
    if (s->pg.root.wifi.row) {
        const char *wsub = s->wifi.connected && s->wifi.ssid[0] ? s->wifi.ssid
                         : s->wifi.powered ? "未连接" : "已关闭";
        const char *wval = s->wifi.connected ? "已连接"
                         : (s->wifi.powered ? "已开启" : "已关闭");
        ui_label_set_if_changed(s->pg.root.wifi.sub, wsub);
        ui_label_set_if_changed(s->pg.root.wifi.value, wval);
    }
    if (s->pg.root.airplay.row) {
        const char *apsub = s->airplay.connected && s->airplay.current_name[0]
                                ? s->airplay.current_name
                                : (s->airplay.enabled ? "未连接" : "已关闭");
        const char *apval = s->airplay.connected ? "已连接"
                          : (s->airplay.enabled ? "已开启" : "已关闭");
        ui_label_set_if_changed(s->pg.root.airplay.sub, apsub);
        ui_label_set_if_changed(s->pg.root.airplay.value, apval);
    }
    if (s->pg.root.web.row) {
        const char *websub = !strcmp(s->web.mode, "lan")
                                 ? (s->web.running && s->web.url[0] ? s->web.url : "局域网模式")
                           : !strcmp(s->web.mode, "tunnel") ? "仅 SSH 隧道" : "已关闭";
        const char *webval = !strcmp(s->web.mode, "lan") ? "局域网"
                           : !strcmp(s->web.mode, "tunnel") ? "隧道" : "已关闭";
        ui_label_set_if_changed(s->pg.root.web.sub, websub);
        ui_label_set_if_changed(s->pg.root.web.value, webval);
    }
}

void refresh_advanced(SettingsUI *s) {
    if (!s) return;
    if (s->pg.sound.advanced_cal.value) {
        char cal[16];
        snprintf(cal, sizeof(cal), "%d/%d", ui_volume_cal_saved_count(),
                 VOLUME_CAL_ROUTE_COUNT);
        ui_label_set_if_changed(s->pg.sound.advanced_cal.value, cal);
    }
    if (s->pg.advanced.ssh_row.sub) {
        char ssh_sub[96];
        ssh_format_sub(&s->wifi, ssh_sub, sizeof(ssh_sub));
        ui_label_set_if_changed(s->pg.advanced.ssh_row.sub, ssh_sub);
    }
}
