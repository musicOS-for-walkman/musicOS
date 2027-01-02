#include "frontends/lvgl/settings/internal.h"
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
    return (access("/usr/lib/musicos/touch60/touch60.ko", R_OK) == 0 &&
            access("/usr/lib/musicos/touch60/touchinfo", X_OK) == 0 &&
            access("/usr/lib/musicos/touch60/apply.sh", X_OK) == 0) ||
           (access("/data/touch60.ko", R_OK) == 0 &&
            access("/data/touchinfo", X_OK) == 0 &&
            access("/data/touch60-apply.sh", X_OK) == 0);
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

    const UiChoice choices[] = {
        { TR(STR_SET_ADV_REBOOT_NOW), UI_BTN_DANGER, touch60_modal_reboot_cb, NULL },
        { TR(STR_SET_ADV_REBOOT_LATER), UI_BTN_OUTLINE, touch60_modal_later_cb, NULL },
    };
    s->touch60_modal = ui_choice_open(
        s->overlay, s->fonts, TR(STR_SET_ADV_REBOOT_TITLE),
        TR(on ? STR_SET_ADV_TOUCH60_ON_BODY : STR_SET_ADV_TOUCH60_OFF_BODY),
        choices, 2, NULL, s);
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
    int y = 0;
    y = add_section(s, y, TR(STR_SET_ABOUT_SEC_SYS));
    s->pg.about.version = add_row(s, &y, NULL, TR(STR_SET_ABOUT_VERSION), a.version_sub,
                               a.version, 0, about_version_cb, s);
    add_row(s, &y, NULL, TR(STR_SET_ABOUT_MODEL), a.model_sub, a.model, 0, NULL, NULL);
    add_row(s, &y, NULL, TR(STR_SET_ABOUT_SERIAL), a.serial_source, a.serial, 0, NULL, NULL);
    add_row(s, &y, NULL, TR(STR_SET_ABOUT_KERNEL), a.kernel_sub, a.kernel, 0, NULL, NULL);
    add_row(s, &y, NULL, TR(STR_SET_ABOUT_BT_CODECS), a.bt_codecs_sub, a.bt_codecs, 0, NULL, NULL);

    char usage[64];
    y = add_section(s, y, TR(STR_SET_SEC_STORAGE));
    format_usage(usage, sizeof(usage), s->status.internal_used,
                 s->status.internal_total);
    s->pg.about.internal = add_row(s, &y, NULL, TR(STR_INTERNAL_STORAGE), NULL,
                                usage, 0, NULL, NULL);
    if (s->status.sd_mounted)
        format_usage(usage, sizeof(usage), s->status.sd_used,
                     s->status.sd_total);
    else
        snprintf(usage, sizeof(usage), "%s", TR(STR_SET_STOR_UNMOUNTED));
    s->pg.about.sd = add_row(s, &y, NULL, TR(STR_SD_CARD), NULL,
                          usage, 0, NULL, NULL);

    y = add_section(s, y, TR(STR_SET_ABOUT_REGION));
    s->pg.about.region = add_row(s, &y, NULL, TR(STR_SET_ABOUT_REGION), NULL,
                              a.region, 0, NULL, NULL);

    y = add_section(s, y, TR(STR_SET_ABOUT_SEC_LEGAL));
    SettingsRow lic = add_row(s, &y, NULL, TR(STR_SET_PAGE_LICENSES),
                              NULL, NULL, 1, nav_row_cb, s);
    lv_obj_set_user_data(lic.row, (void *)(intptr_t)PAGE_LICENSES);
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
    add_row(s, y, NULL, title, sub, value, 0, NULL, NULL);
}

void build_device_info(SettingsUI *s) {
    SettingsNvpInfo nvp;
    nvp_read_info_full(&nvp);

    int y = 0;
    if (!nvp.available) {
        y = ui_note(s->host, y, s->fonts, TR(STR_SET_DEVINFO_NVP_NA), C_WARN);
    }

    y = add_section(s, y, TR(STR_SET_DEVINFO_SEC_NVP));
    device_info_row(s, &y, TR(STR_SET_ABOUT_SERIAL), nvp.serial, NULL);
    device_info_row(s, &y, TR(STR_SET_DEVINFO_MODEL_ID), nvp.model_id, nvp.model_name);
    device_info_row(s, &y, TR(STR_SET_DEVINFO_PRODUCT), nvp.product, "NVP fpi");
    device_info_row(s, &y, TR(STR_SET_DEVINFO_PCD), nvp.pcd, "NVP pcd");
    device_info_row(s, &y, TR(STR_SET_ABOUT_REGION), nvp.region, "NVP shp");
    device_info_row(s, &y, TR(STR_SET_DEVINFO_COLOR), nvp.color, "NVP clv");

    y = add_section(s, y, TR(STR_SET_DEVINFO_SEC_FACTORY));
    device_info_row(s, &y, TR(STR_SET_DEVINFO_BOARD), nvp.pwb, NULL);
    device_info_row(s, &y, "PDM ID", nvp.pdm, NULL);
    device_info_row(s, &y, TR(STR_SET_DEVINFO_MFG_DATE), nvp.mfg_date, NULL);

    y = add_section(s, y, TR(STR_SET_DEVINFO_SEC_SERVICE));
    device_info_row(s, &y, TR(STR_SET_DEVINFO_KAS), nvp.kas_profile, NULL);
    device_info_row(s, &y, TR(STR_SET_DEVINFO_BT_MAC), nvp.bt_mac, NULL);
    device_info_row(s, &y, TR(STR_SET_DEVINFO_NVP_DRV),
                    TR(nvp.available ? STR_SET_DEVINFO_LOADED : STR_SET_NA),
                    "/dev/icx_nvp/009");

    y = add_section(s, y, TR(STR_SET_DEVINFO_SEC_ENTRY));
    SettingsRow r = add_row(s, &y, NULL, TR(STR_SET_PAGE_ADVANCED),
                            NULL, NULL, 1, nav_row_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_ADVANCED);
}

/* Advanced settings exposes diagnostics, tuning, and experimental toggles. */
void build_advanced(SettingsUI *s) {
    load_power(s);
    int y = 0;
    y = add_section(s, y, TR(STR_SET_SEC_PERF));
    const PowerOptionTable *perf = &OPTION_TABLES[OPT_PERF_MODE];
    SettingsRow r = add_row(s, &y, NULL, TR(STR_SET_OPT_PERF_MODE),
                            NULL,
                            option_label(perf, s->power.perf_mode), 1,
                            option_nav_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)OPT_PERF_MODE);

    y = add_section(s, y, TR(STR_SET_ADV_SEC_WIRELESS));
    char ssh_sub[96];
    ssh_format_sub(&s->wifi, ssh_sub, sizeof(ssh_sub));
    SettingsRow sr = add_row(s, &y, NULL, TR(STR_SET_ADV_SSH),
                             ssh_sub, NULL, 0, NULL, NULL);
    s->pg.advanced.ssh_row = sr;
    s->pg.advanced.ssh_switch = settings_make_switch(s, &sr, s->wifi.ssh_enabled,
                                                     ssh_switch_cb);

    y = add_section(s, y, TR(STR_SET_ADV_SEC_CAPS));
    add_row(s, &y, NULL, TR(STR_SET_ADV_EXT4),
            NULL, TR(STR_SET_ADV_UNIMPL), 0, NULL, NULL);
    add_row(s, &y, NULL, "MTP",
            NULL, TR(STR_SET_ADV_UNIMPL), 0, NULL, NULL);
    add_row(s, &y, NULL, TR(STR_SET_ADV_USB_NET),
            NULL, TR(STR_SET_ADV_UNIMPL), 0, NULL, NULL);

    y = add_section(s, y, TR(STR_SET_ADV_SEC_INPUT));
    if (touch60_available()) {
        SettingsRow t = add_row(s, &y, NULL, TR(STR_SET_ADV_TOUCH60),
                                TR(STR_SET_ADV_TOUCH60_SUB), NULL, 0, NULL, NULL);
        s->pg.advanced.touch60_switch = settings_make_switch(s, &t, touch60_enabled(),
                                                 touch60_switch_cb);
    } else {
        add_row(s, &y, NULL, TR(STR_SET_ADV_TOUCH60),
                NULL, TR(STR_SET_ADV_NOT_INSTALLED), 0, NULL, NULL);
    }

    SettingsRow tt = add_row(s, &y, NULL, TR(STR_SET_PAGE_TOUCH_TEST),
                             NULL, NULL, 1,
                             nav_row_cb, s);
    lv_obj_set_user_data(tt.row, (void *)(intptr_t)PAGE_TOUCH_TEST);

    /* The split shell has no DAC volume-table RPC yet: the calibration page
     * only toasted "硬件音量表不可用".  Hide the entry instead of offering a
     * dead page (device 2026-12-14). */
    if (ui_audio_cal_hw_available()) {
        y = add_section(s, y, TR(STR_SET_ADV_SEC_CAL));
        char cal_value[16];
        snprintf(cal_value, sizeof(cal_value), "%d/%d",
                 ui_volume_cal_saved_count(), VOLUME_CAL_ROUTE_COUNT);
        s->pg.sound.advanced_cal = add_row(
            s, &y, LV_SYMBOL_AUDIO, TR(STR_SET_PAGE_CAL),
            NULL, cal_value, 1,
            nav_row_cb, s);
        lv_obj_set_user_data(s->pg.sound.advanced_cal.row,
                             (void *)(intptr_t)PAGE_CAL);
    }

    y = add_section(s, y, TR(STR_SET_ADV_SEC_DIAG));
    SettingsRow logs = add_row(s, &y, NULL, TR(STR_SET_ADV_LOG_VIEWER),
                               NULL, NULL, 1,
                               nav_row_cb, s);
    lv_obj_set_user_data(logs.row, (void *)(intptr_t)PAGE_LOGS);
    SettingsRow opt = add_row(s, &y, NULL, TR(STR_SET_PAGE_OPT_STORAGE),
                              TR(STR_SET_ADV_OPT_SUB), NULL, 1,
                              nav_row_cb, s);
    lv_obj_set_user_data(opt.row, (void *)(intptr_t)PAGE_OPT_STORAGE);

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
