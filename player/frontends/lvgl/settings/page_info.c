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
    show_toast(s, TR(STR_SET_ADV_REBOOT_LATER_TOAST));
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

    ui_label_new(card, TR(STR_SET_ADV_REBOOT_TITLE), s->fonts->text_lg, C_STRONG, 24, 18);
    lv_obj_t *body = ui_label_new(card,
        TR(on ? STR_SET_ADV_TOUCH60_ON_BODY : STR_SET_ADV_TOUCH60_OFF_BODY),
        s->fonts->text_sm, C_DIM, 24, 64);
    lv_obj_set_width(body, cw - 48);
    lv_label_set_long_mode(body, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_line_space(body, 6, 0);

    ui_button(card, 24, 156, cw - 48, 64, TR(STR_SET_ADV_REBOOT_NOW),
              s->fonts->text_base, UI_BTN_DANGER, touch60_modal_reboot_cb, s);
    ui_button(card, 24, 232, cw - 48, 64, TR(STR_SET_ADV_REBOOT_LATER),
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
        show_toast(s, TR(STR_SET_SAVE_ERR));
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
        show_toast(s, TR(STR_SET_ADV_SSH_ERR));
        return;
    }
    show_toast(s, TR(on ? STR_SET_ADV_SSH_ON : STR_SET_ADV_SSH_OFF));
}

static void ssh_format_sub(const SettingsWifiStatus *w, char *buf, size_t cap) {
    if (w->ssh_running && w->ip[0])
        snprintf(buf, cap, TR(STR_SET_ADV_SSH_RUNNING_FMT), w->ip);
    else if (w->ssh_enabled && !w->ssh_has_keys)
        snprintf(buf, cap, "%s", TR(STR_SET_ADV_SSH_NO_KEYS));
    else if (w->ssh_enabled && !w->powered)
        snprintf(buf, cap, "%s", TR(STR_SET_ADV_SSH_WAIT_WIFI));
    else
        snprintf(buf, cap, "%s", TR(STR_SET_ADV_SSH_KEY_ONLY));
}

void build_root(SettingsUI *s) {
    int y = 12;
    const int rh = 84;
    y = add_section(s, y, TR(STR_SET_SEC_SYSTEM));
    SettingsRow r;

    r = add_row(s, y, rh, LV_SYMBOL_SETTINGS, TR(STR_SET_PAGE_ABOUT),
                NULL, NULL, 1, nav_row_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_ABOUT);
    y += rh;

    r = add_row(s, y, 92, LV_SYMBOL_DRIVE, TR(STR_SET_PAGE_STORAGE),
                TR(STR_SET_ROOT_STOR_SUB_INIT), TR(STR_SET_ROOT_STOR_VAL_INIT),
                1, nav_row_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_STORAGE);
    s->pg.root.storage = r;
    y += 92;

    r = add_row(s, y, rh, LV_SYMBOL_GPS, TR(STR_SET_PAGE_REGION),
                NULL, NULL, 1, nav_row_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_REGION);
    y += rh;

    r = add_row(s, y, rh, LV_SYMBOL_IMAGE, TR(STR_SET_PAGE_DISPLAY),
                NULL, NULL, 1, nav_row_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_DISPLAY);
    y += rh;

    r = add_row(s, y, rh, LV_SYMBOL_POWER, TR(STR_SET_PAGE_POWER),
                NULL, NULL, 1, nav_row_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_POWER);
    s->pg.root.power = r;
    y += rh;

    r = add_row(s, y, rh, LV_SYMBOL_PLAY, TR(STR_SET_PAGE_PLAYBACK),
                NULL, NULL, 1, nav_row_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_PLAYBACK);
    y += rh;

    r = add_row(s, y, rh, LV_SYMBOL_AUDIO, TR(STR_SET_PAGE_SOUND),
                NULL, NULL, 1, nav_row_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_SOUND);
    y += rh;

    y = add_section(s, y + 16, TR(STR_SET_SEC_CONNECTIVITY));
    r = add_row(s, y, rh, LV_SYMBOL_USB, TR(STR_SET_PAGE_USB),
                NULL,
#ifdef MUSICOS_HOST
                TR(STR_PREVIEW_MODE),
#else
                NULL,
#endif
                1, nav_row_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_USB);
    y += rh;

    r = add_row(s, y, rh, LV_SYMBOL_BLUETOOTH, TR(STR_SET_PAGE_BLUETOOTH),
                NULL,
#ifdef MUSICOS_HOST
                TR(STR_DEVICE_ONLY),
#else
                NULL,
#endif
                1, nav_row_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_BLUETOOTH);
    y += rh;

    const char *wsub = s->wifi.connected && s->wifi.ssid[0] ? s->wifi.ssid
                     : TR(s->wifi.powered ? STR_DISCONNECTED : STR_DISABLED);
    r = add_row(s, y, 92, LV_SYMBOL_WIFI, TR(STR_SET_PAGE_WIFI), wsub,
                TR(s->wifi.connected ? STR_CONNECTED
                                     : (s->wifi.powered ? STR_ENABLED : STR_DISABLED)),
                1, nav_row_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_WIFI);
    s->pg.root.wifi = r;
    y += 92;

    const char *apsub = s->airplay.connected && s->airplay.current_name[0]
                            ? s->airplay.current_name
                            : TR(s->airplay.enabled ? STR_DISCONNECTED : STR_DISABLED);
    const char *apval = TR(s->airplay.connected ? STR_CONNECTED
                         : (s->airplay.enabled ? STR_ENABLED : STR_DISABLED));
    r = add_row(s, y, 92, UI_ICON_AIRPLAY, TR(STR_SET_PAGE_AIRPLAY), apsub, apval,
                1, nav_row_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_AIRPLAY);
    s->pg.root.airplay = r;
    y += 92;

    const char *websub = !strcmp(s->web.mode, "lan")
                             ? (s->web.running && s->web.url[0] ? s->web.url
                                                                : TR(STR_SET_ROOT_WEB_LAN_SUB))
                       : TR(!strcmp(s->web.mode, "tunnel") ? STR_SET_ROOT_WEB_TUNNEL_SUB
                                                           : STR_DISABLED);
    const char *webval = TR(!strcmp(s->web.mode, "lan") ? STR_SET_ROOT_WEB_LAN
                       : !strcmp(s->web.mode, "tunnel") ? STR_SET_ROOT_WEB_TUNNEL
                                                        : STR_DISABLED);
    r = add_row(s, y, 92, LV_SYMBOL_REFRESH, TR(STR_SET_PAGE_WEB), websub, webval,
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
    y = add_section(s, y, TR(STR_SET_ABOUT_SEC_SYS));
    s->pg.about.version = add_row(s, y, 104, NULL, TR(STR_SET_ABOUT_VERSION), a.version_sub,
                               a.version, 0, about_version_cb, s);
    y += 104;
    add_row(s, y, 100, NULL, TR(STR_SET_ABOUT_MODEL), a.model_sub, a.model, 0, NULL, NULL);
    y += 100;
    add_row(s, y, 100, NULL, TR(STR_SET_ABOUT_SERIAL), a.serial_source, a.serial, 0, NULL, NULL);
    y += 100;
    add_row(s, y, 100, NULL, TR(STR_SET_ABOUT_KERNEL), a.kernel_sub, a.kernel, 0, NULL, NULL);
    y += 100;

    char usage[64];
    y = add_section(s, y + 12, TR(STR_SET_SEC_STORAGE));
    format_usage(usage, sizeof(usage), s->status.internal_used,
                 s->status.internal_total);
    s->pg.about.internal = add_row(s, y, 84, NULL, TR(STR_INTERNAL_STORAGE), NULL,
                                usage, 0, NULL, NULL);
    y += 84;
    if (s->status.sd_mounted)
        format_usage(usage, sizeof(usage), s->status.sd_used,
                     s->status.sd_total);
    else
        snprintf(usage, sizeof(usage), "%s", TR(STR_SET_STOR_UNMOUNTED));
    s->pg.about.sd = add_row(s, y, 84, NULL, TR(STR_SD_CARD), NULL,
                          usage, 0, NULL, NULL);
    y += 84;

    y = add_section(s, y + 12, TR(STR_SET_ABOUT_REGION));
    s->pg.about.region = add_row(s, y, 84, NULL, TR(STR_SET_ABOUT_REGION), NULL,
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
            snprintf(buf, sizeof(buf), "%s", TR(STR_SET_STOR_UNMOUNTED));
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
        lv_obj_t *note = ui_label_new(s->host, TR(STR_SET_DEVINFO_NVP_NA),
            s->fonts->text_sm, C_WARN, 24, y);
        lv_obj_set_width(note, 432);
        y += 40;
    }

    y = add_section(s, y, TR(STR_SET_DEVINFO_SEC_NVP));
    device_info_row(s, &y, TR(STR_SET_ABOUT_SERIAL), nvp.serial, NULL);
    device_info_row(s, &y, TR(STR_SET_DEVINFO_MODEL_ID), nvp.model_id, nvp.model_name);
    device_info_row(s, &y, TR(STR_SET_DEVINFO_PRODUCT), nvp.product, "NVP fpi");
    device_info_row(s, &y, TR(STR_SET_DEVINFO_PCD), nvp.pcd, "NVP pcd");
    device_info_row(s, &y, TR(STR_SET_ABOUT_REGION), nvp.region, "NVP shp");
    device_info_row(s, &y, TR(STR_SET_DEVINFO_COLOR), nvp.color, "NVP clv");

    y = add_section(s, y + 8, TR(STR_SET_DEVINFO_SEC_FACTORY));
    device_info_row(s, &y, TR(STR_SET_DEVINFO_BOARD), nvp.pwb, NULL);
    device_info_row(s, &y, "PDM ID", nvp.pdm, NULL);
    device_info_row(s, &y, TR(STR_SET_DEVINFO_MFG_DATE), nvp.mfg_date, NULL);

    y = add_section(s, y + 8, TR(STR_SET_DEVINFO_SEC_SERVICE));
    device_info_row(s, &y, TR(STR_SET_DEVINFO_KAS), nvp.kas_profile, NULL);
    device_info_row(s, &y, TR(STR_SET_DEVINFO_BT_MAC), nvp.bt_mac, NULL);
    device_info_row(s, &y, TR(STR_SET_DEVINFO_NVP_DRV),
                    TR(nvp.available ? STR_SET_DEVINFO_LOADED : STR_SET_NA),
                    "/dev/icx_nvp/009");

    y = add_section(s, y + 12, TR(STR_SET_DEVINFO_SEC_ENTRY));
    SettingsRow r = add_row(s, y, 84, LV_SYMBOL_SETTINGS, TR(STR_SET_PAGE_ADVANCED),
                            NULL, NULL, 1, nav_row_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_ADVANCED);
}

/* Advanced settings exposes diagnostics, tuning, and experimental toggles. */
void build_advanced(SettingsUI *s) {
    load_power(s);
    int y = 12;
    y = add_section(s, y, TR(STR_SET_SEC_PERF));
    const PowerOptionTable *perf = &OPTION_TABLES[OPT_PERF_MODE];
    SettingsRow r = add_row(s, y, 84, LV_SYMBOL_POWER, TR(STR_SET_OPT_PERF_MODE),
                            NULL,
                            option_label(perf, s->power.perf_mode), 1,
                            option_nav_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)OPT_PERF_MODE);
    y += 100;

    y = add_section(s, y, TR(STR_SET_ADV_SEC_WIRELESS));
    char ssh_sub[96];
    ssh_format_sub(&s->wifi, ssh_sub, sizeof(ssh_sub));
    SettingsRow sr = add_row(s, y, 108, LV_SYMBOL_WIFI, TR(STR_SET_ADV_SSH),
                             ssh_sub, NULL, 0, NULL, NULL);
    ui_label_dot(sr.title, 260, 34, LV_TEXT_ALIGN_LEFT);
    ui_label_dot(sr.sub, 300, 28, LV_TEXT_ALIGN_LEFT);
    s->pg.advanced.ssh_row = sr;
    s->pg.advanced.ssh_switch = settings_make_switch(s, &sr, s->wifi.ssh_enabled,
                                                     ssh_switch_cb);
    y += 124;

    y = add_section(s, y, TR(STR_SET_ADV_SEC_CAPS));
    add_row(s, y, 84, LV_SYMBOL_SD_CARD, TR(STR_SET_ADV_EXT4),
            NULL, TR(STR_SET_ADV_UNIMPL), 0, NULL, NULL);
    y += 84;
    add_row(s, y, 84, LV_SYMBOL_FILE, "MTP",
            NULL, TR(STR_SET_ADV_UNIMPL), 0, NULL, NULL);
    y += 84;
    add_row(s, y, 84, LV_SYMBOL_WIFI, TR(STR_SET_ADV_USB_NET),
            NULL, TR(STR_SET_ADV_UNIMPL), 0, NULL, NULL);

    y += 108;
    y = add_section(s, y, TR(STR_SET_ADV_SEC_INPUT));
    if (touch60_available()) {
        SettingsRow t = add_row(s, y, 108, LV_SYMBOL_EDIT, TR(STR_SET_ADV_TOUCH60),
                                TR(STR_SET_ADV_TOUCH60_SUB), NULL, 0, NULL, NULL);
        ui_label_dot(t.title, 280, 34, LV_TEXT_ALIGN_LEFT);
        ui_label_dot(t.sub, 300, 28, LV_TEXT_ALIGN_LEFT);
        s->pg.advanced.touch60_switch = settings_make_switch(s, &t, touch60_enabled(),
                                                 touch60_switch_cb);
    } else {
        add_row(s, y, 84, LV_SYMBOL_EDIT, TR(STR_SET_ADV_TOUCH60),
                NULL, TR(STR_SET_ADV_NOT_INSTALLED), 0, NULL, NULL);
    }
    y += 116;

    SettingsRow tt = add_row(s, y, 84, LV_SYMBOL_EDIT, TR(STR_SET_PAGE_TOUCH_TEST),
                             NULL, NULL, 1,
                             nav_row_cb, s);
    lv_obj_set_user_data(tt.row, (void *)(intptr_t)PAGE_TOUCH_TEST);
    y += 96;

    /* The split shell has no DAC volume-table RPC yet: the calibration page
     * only toasted "硬件音量表不可用".  Hide the entry instead of offering a
     * dead page (device 2026-12-14). */
    if (ui_audio_cal_hw_available()) {
        y = add_section(s, y, TR(STR_SET_ADV_SEC_CAL));
        char cal_value[16];
        snprintf(cal_value, sizeof(cal_value), "%d/%d",
                 ui_volume_cal_saved_count(), VOLUME_CAL_ROUTE_COUNT);
        s->pg.sound.advanced_cal = add_row(
            s, y, 84, LV_SYMBOL_AUDIO, TR(STR_SET_PAGE_CAL),
            NULL, cal_value, 1,
            nav_row_cb, s);
        lv_obj_set_user_data(s->pg.sound.advanced_cal.row,
                             (void *)(intptr_t)PAGE_CAL);
        y += 96;
    }

    y = add_section(s, y, TR(STR_SET_ADV_SEC_DIAG));
    SettingsRow logs = add_row(s, y, 84, LV_SYMBOL_FILE, TR(STR_SET_ADV_LOG_VIEWER),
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

    snprintf(buf, sizeof(buf), TR(STR_SET_TRACKS_FMT), total);
    if (s->pg.root.storage.value)
        lv_label_set_text(s->pg.root.storage.value, buf);
    snprintf(buf, sizeof(buf), TR(STR_SET_ROOT_STOR_SUB_FMT),
             st->internal_tracks, st->sd_tracks,
             st->scanning ? TR(STR_SET_ROOT_STOR_SCAN_SFX) : "");
    if (s->pg.root.storage.sub)
        lv_label_set_text(s->pg.root.storage.sub, buf);
    if (s->pg.root.wifi.row) {
        const char *wsub = s->wifi.connected && s->wifi.ssid[0] ? s->wifi.ssid
                         : TR(s->wifi.powered ? STR_DISCONNECTED : STR_DISABLED);
        const char *wval = TR(s->wifi.connected ? STR_CONNECTED
                         : (s->wifi.powered ? STR_ENABLED : STR_DISABLED));
        ui_label_set_if_changed(s->pg.root.wifi.sub, wsub);
        ui_label_set_if_changed(s->pg.root.wifi.value, wval);
    }
    if (s->pg.root.airplay.row) {
        const char *apsub = s->airplay.connected && s->airplay.current_name[0]
                                ? s->airplay.current_name
                                : TR(s->airplay.enabled ? STR_DISCONNECTED : STR_DISABLED);
        const char *apval = TR(s->airplay.connected ? STR_CONNECTED
                          : (s->airplay.enabled ? STR_ENABLED : STR_DISABLED));
        ui_label_set_if_changed(s->pg.root.airplay.sub, apsub);
        ui_label_set_if_changed(s->pg.root.airplay.value, apval);
    }
    if (s->pg.root.web.row) {
        const char *websub = !strcmp(s->web.mode, "lan")
                                 ? (s->web.running && s->web.url[0] ? s->web.url
                                                                    : TR(STR_SET_ROOT_WEB_LAN_SUB))
                           : TR(!strcmp(s->web.mode, "tunnel") ? STR_SET_ROOT_WEB_TUNNEL_SUB
                                                               : STR_DISABLED);
        const char *webval = TR(!strcmp(s->web.mode, "lan") ? STR_SET_ROOT_WEB_LAN
                           : !strcmp(s->web.mode, "tunnel") ? STR_SET_ROOT_WEB_TUNNEL
                                                            : STR_DISABLED);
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
