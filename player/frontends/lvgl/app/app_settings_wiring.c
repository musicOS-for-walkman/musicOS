/* app_settings_wiring.c - see frontends/lvgl/app/app_ports_internal.h (ADR-0100 Phase 3 review D6). */
#include "shared/fsutil.h"
#include <unistd.h>
#include <sys/wait.h>
#include "frontends/lvgl/app/display_lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"
#include "frontends/lvgl/ui/ui_view.h"
#include "frontends/lvgl/usbdac/usbdac.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "stdio.h"
#include "frontends/lvgl/ui/ui_internal.h"
#include "frontends/lvgl/browser/browser.h"
#include "frontends/lvgl/page/playlist.h"
#include "frontends/lvgl/page/statusbar.h"
#include "musicos_frontend/mf.h"
#include "musicos_frontend/mf_commands.h"
#include "string.h"

#include "frontends/lvgl/app/app_ports_internal.h"
#include "frontends/lvgl/app/app_peripherals.h"
#include "frontends/lvgl/app/app_runtime.h"
#include "frontends/lvgl/settings/settings.h"
#include "frontends/lvgl/ui/ui.h"
#include "shared/pathcfg.h"
#include "shared/display_config.h"
#include "shared/power.h"

static void settings_clear_track_view(PlayerUI *ui) {
    /* One core call: stop the engine, clear playback/metadata, reset the queue
     * and notify the shell (which clears the art and title rows).  The daemon
     * owns that transaction in the split stack. */
    playlist_view_refresh(ui->playlist);
}

static int settings_start_scan_cb(void *ctx) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (!ui) return -1;
    if (ui_lib_scanning()) return 0;
    player_ui_rescan(ui);
    return ui_lib_scanning() ? 1 : -1;
}

static int settings_rebuild_db_cb(void *ctx) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (!ui) return -1;
    if (ui_lib_scanning()) return 0;
    int rc = ui_lib_rebuild();
    if (rc == 1) {
        settings_clear_track_view(ui);
        statusbar_scan_begin(ui->statusbar);
    }
    return rc;
}

static int settings_mount_sd_cb(void *ctx) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (!ui) return -1;
    if (ui_storage_sd_mounted()) return 1;
    if (ui_lib_scanning()) return 0;
    if (ui_storage_sd_mount() != 1) return -1;
    player_ui_rescan(ui);
    return ui_lib_scanning() ? 1 : -1;
}

/* Settings read/write go through the committed schema in every frontend
 * build; the split shell's daemon owns the rows (ADR-0100 Phase 3e). */
static int settings_read(PlayerUI *ui, const char *key, int *out) {
    const MfSettingsSchema *schema = ui && ui->mf ? mf_settings_schema(ui->mf) : NULL;
    if (schema) {
        for (int i = 0; i < schema->count; i++)
            if (!strcmp(schema->items[i].key, key)) {
                *out = schema->items[i].value;
                return 1;
            }
    }
    return 0;
}

static int settings_write(PlayerUI *ui, const char *key, int value) {
    if (ui && ui->mf) {
        MfOpId op = 0;
        return mf_cmd_settings_set(ui->mf, key, value, &op) == MF_OK ? 1 : 0;
    }
    return 0;
}

static int settings_get_auto_mount_cb(void *ctx) {
    int v = 0;
    return settings_read((PlayerUI *)ctx, "storage.auto_mount", &v) == 1 ? v : 0;
}

/* ADR-0098 Phase 1: the plain settings are declared once in
 * core/settings_defaults.c; the pages go through the registry so the native UI
 * and a future RPC frontend cannot drift apart. */
static int settings_get_persist_playback_cb(void *ctx) {
    int v = 0;
    return settings_read((PlayerUI *)ctx, "playback.persist", &v) == 1 ? v : 0;
}

static int settings_set_persist_playback_cb(void *ctx, int on) {
    return settings_write((PlayerUI *)ctx, "playback.persist", on);
}

static int settings_get_volume_step_cb(void *ctx) {
    int v = 0;
    return settings_read((PlayerUI *)ctx, "sound.volume_step", &v) == 1 ? v : ui_volume_state_step();
}

static int settings_set_volume_step_cb(void *ctx, int step) {
    return settings_write((PlayerUI *)ctx, "sound.volume_step", step);
}

static int settings_get_high_gain_cb(void *ctx) {
    int v = 0;
    return settings_read((PlayerUI *)ctx, "sound.high_gain", &v) == 1 ? v : 0;
}

static int settings_set_high_gain_cb(void *ctx, int on) {
    /* The registry row owns the volume-halving / rollback rule; see
     * core/settings_defaults.c. */
    return settings_write((PlayerUI *)ctx, "sound.high_gain", on);
}

static int settings_get_loudness_cb(void *ctx) {
    int v = 0;
    return settings_read((PlayerUI *)ctx, "sound.loudness", &v) == 1 ? v : 0;
}

static int settings_set_loudness_cb(void *ctx, int on) {
    return settings_write((PlayerUI *)ctx, "sound.loudness", on);
}

/* Loudness targets are enum rows (-16/-14/-12/off), one per route. */
static const char *loudness_target_key(int route) {
    switch (route) {
    case UI_LOUDNESS_ROUTE_PLAYBACK: return "sound.loudness_target.player";
    case UI_LOUDNESS_ROUTE_USBDAC: return "sound.loudness_target.usbdac";
    case UI_LOUDNESS_ROUTE_SINK: return "sound.loudness_target.sink";
    default: return NULL;
    }
}

static int settings_get_loudness_target_cb(void *ctx, int route) {
    const char *key = loudness_target_key(route);
    int v = UI_LOUDNESS_TARGET_OFF;
    if (key && settings_read((PlayerUI *)ctx, key, &v) == 1) return v;
    return ui_audio_loudness_target((int)route);
}

static int settings_set_loudness_target_cb(void *ctx, int route, int lufs) {
    const char *key = loudness_target_key(route);
    if (!key) return -1;
    return settings_write((PlayerUI *)ctx, key, lufs);
}

static int settings_get_balance_cb(void *ctx) {
    int v = 0;
    return settings_read((PlayerUI *)ctx, "sound.balance", &v) == 1 ? v : 0;
}

static int settings_set_balance_cb(void *ctx, int balance) {
    return settings_write((PlayerUI *)ctx, "sound.balance", balance) == 1 ? 0 : -1;
}

static int settings_get_mono_cb(void *ctx) {
    int v = 0;
    return settings_read((PlayerUI *)ctx, "sound.mono", &v) == 1 ? v : 0;
}

static int settings_set_mono_cb(void *ctx, int on) {
    return settings_write((PlayerUI *)ctx, "sound.mono", on ? 1 : 0) == 1 ? 0 : -1;
}

static int settings_set_auto_mount_cb(void *ctx, int on) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (settings_write((PlayerUI *)ctx, "storage.auto_mount", on) != 1) return -1;
    if (!on || ui_storage_sd_mounted() || ui_lib_scanning()) return 1;
    if (ui_storage_sd_mount() == 1) {
        if (ui) player_ui_rescan(ui);
        return 1;
    }
    return 1;  /* saved; the 1 s poll retries when a card appears */
}

static int settings_unmount_sd_cb(void *ctx) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (!ui) return -1;
    if (ui_lib_scanning()) return 0;
    if (!ui_storage_sd_mounted()) return -1;

    char cur[512];
    cur[0] = 0;
    const MfView *pv = ui_view(ui);
    int was_playing = pv ? pv->playback.playing : 0;
    if (pv && pv->playback.song >= 0) {
        const MfTrackInfo *t = ui_lib_borrow(pv->playback.song);
        if (t) snprintf(cur, sizeof(cur), "%s", t->path);
    }
    int cur_sd = cur[0] && music_path_is_sd(cur);
    ui_audio_stop();
    if (ui_storage_sd_unmount() != 0) {
        int idx = cur[0] ? ui_lib_find_path(cur) : -1;
        if (idx >= 0) ui_select_index(ui, idx, was_playing && !cur_sd);
        return -1;
    }
    /* A manual unmount must not be undone by the auto-mount poll five seconds
     * later; the user can re-enable the switch explicitly. */
    if (ui_storage_auto_mount_get()) ui_storage_auto_mount_set(0);
    if (ui_lib_drop_root(music_sd_root()) < 0) return -1;

    int n = ui_lib_count();
    int idx = cur[0] ? ui_lib_find_path(cur) : -1;
    if (idx >= 0)
        ui_select_index(ui, idx, was_playing && !cur_sd);
    else if (n > 0)
        ui_select_index(ui, 0, 0);
    else
        settings_clear_track_view(ui);
    ui_refresh_status(ui);
    return 1;
}

/* Live status for the settings pages.  Counts come from the in-memory library
 * snapshot, so this is safe to call on the UI thread once per second. */
static void settings_get_status_cb(void *ctx, SettingsStatus *st) {
    (void)ctx;
    memset(st, 0, sizeof(*st));
    snprintf(st->db_path, sizeof(st->db_path), "%s", music_db_path());
    int n = ui_lib_count();
    for (int i = 0; i < n; i++) {
        const MfTrackInfo *t = ui_lib_borrow(i);
        if (!t) continue;
        if (music_path_is_sd(t->path)) st->sd_tracks++;
        else st->internal_tracks++;
    }
    st->scanning = ui_lib_scanning();
    ui_lib_scan_progress(&st->scan_done, &st->scan_total);
    st->sd_mounted = ui_storage_sd_mounted();
    st->sd_present = ui_storage_sd_present();
    st->usb_present = ui_storage_usb_present();
    st->ums_supported = ui_storage_ums_supported();
    st->ums_active = ui_storage_ums_active();
    st->adbd_running = ui_storage_adbd_running();
    ui_storage_usage(0, &st->internal_used, &st->internal_total);
    ui_storage_usage(1, &st->sd_used, &st->sd_total);
}

static void settings_get_bt_cb(void *ctx, SettingsBtStatus *st) { periph_bt_status((PlayerUI *)ctx, st); }
static int settings_bt_start_cb(void *ctx) { return periph_bt_cmd((PlayerUI *)ctx, 0, NULL, 0); }
static int settings_bt_scan_cb(void *ctx) { return periph_bt_cmd((PlayerUI *)ctx, 2, NULL, 12); }
static int settings_bt_scan_stop_cb(void *ctx) { return periph_bt_cmd((PlayerUI *)ctx, 2, NULL, 0); }
static int settings_bt_pair_cb(void *ctx, const char *address) { return periph_bt_cmd((PlayerUI *)ctx, 3, address, 0); }
static int settings_bt_connect_cb(void *ctx, const char *address) { return periph_bt_cmd((PlayerUI *)ctx, 4, address, 0); }
static int settings_bt_disconnect_cb(void *ctx) { return periph_bt_cmd((PlayerUI *)ctx, 5, NULL, 0); }
static int settings_bt_set_powered_cb(void *ctx, int on) { return periph_bt_cmd((PlayerUI *)ctx, on ? 0 : 1, NULL, 0); }
static int settings_bt_forget_cb(void *ctx, const char *address) { return periph_bt_cmd((PlayerUI *)ctx, 6, address, 0); }
static int settings_bt_set_auto_off_cb(void *ctx, int seconds) { return periph_bt_cmd((PlayerUI *)ctx, 7, NULL, seconds); }
static int settings_bt_set_codec_cb(void *ctx, const char *codec, const char *ldac_quality) { return periph_bt_set_codec((PlayerUI *)ctx, codec, ldac_quality); }
static void settings_get_opt_usage_cb(void *ctx, SettingsOptUsage *out) { periph_opt_usage((PlayerUI *)ctx, out); }
static int settings_refresh_opt_usage_cb(void *ctx) { return periph_opt_usage_refresh((PlayerUI *)ctx); }
static int settings_opt_reset_cb(void *ctx, unsigned mask) { return periph_opt_reset((PlayerUI *)ctx, mask); }

static int settings_set_adbd_cb(void *ctx, int on) {
    (void)ctx;
#ifdef MUSICOS_HOST
    (void)on;
    return -1; /* no adbd service in the desktop build */
#else
    on = on ? 1 : 0;
    if (ui_storage_adbd_running() == on) return 0;
    const char *cmd = on ? "/etc/init.d/S91adbd start"
                         : "/etc/init.d/S91adbd stop";
    int rc = proc_system(cmd);
    if (rc == -1 || !WIFEXITED(rc) || WEXITSTATUS(rc) != 0) return -1;
    usleep(300000);
    return ui_storage_adbd_running() == on ? 1 : -1;
#endif
}

/* USB mass storage: the backend only touches the gadget.  The UI side has to
 * release the card first: stop playback, unmount the FUSE/exFAT mount and drop
 * the SD library root.  On close, mount the card again and rescan. */
static int settings_ums_start_cb(void *ctx, char *note, size_t notelen) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (!ui) return -1;
    /* Split stack: the daemon owns the whole transaction (stop playback,
     * unmount, drop the library root, gadget, rollback).  The page must not
     * pre-unmount, otherwise the daemon's scan/UMS gate rejects the request
     * (2026-12-03 third-round review). */
    if (ui_storage_ums_active()) return 1;
    char err[128] = "";
    if (ui_storage_ums_start(err, sizeof(err)) != 0) return -1;
    if (note && notelen) snprintf(note, notelen, "%s", err);
    return 1;
}

static int settings_ums_stop_cb(void *ctx) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (!ui) return -1;
    char err[128] = "";
    if (ui_storage_ums_stop(err, sizeof(err)) != 0) return -1;
    /* The daemon remounts and rescans as part of storage.ums off. */
    return 1;
}

static void settings_get_power_cb(void *ctx, PowerConfig *out);
static int settings_set_power_cb(void *ctx, const PowerConfig *cfg);
static void settings_get_display_cb(void *ctx, DisplayConfig *out);
static int settings_set_display_cb(void *ctx, const DisplayConfig *cfg);
static void settings_pause_gpu_cb(void *ctx, double ms);
static int settings_get_theme_cb(void *ctx);
static int settings_set_theme_cb(void *ctx, int light);
static int settings_get_font_oem_cb(void *ctx);
static int settings_set_font_oem_cb(void *ctx, int on);

static void settings_on_close(void *ctx) {
    ui_page_leave((PlayerUI *)ctx);
}

/* The button lives inside the settings overlay; closing Settings from its own
 * event handler would delete the widget mid-dispatch, so leave the page from
 * the next event-loop turn. */
static void settings_open_btsink_async(void *ctx) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (ui) player_ui_open_bt_sink(ui);
}

static void settings_open_btsink_cb(void *ctx) {
    if (!ctx) return;
    lv_async_call_cancel(settings_open_btsink_async, ctx);
    lv_async_call(settings_open_btsink_async, ctx);
}

static void settings_get_wifi_cb(void *ctx, SettingsWifiStatus *st) { periph_wifi_status((PlayerUI *)ctx, st); }
static int settings_wifi_power_cb(void *ctx, int on) { return periph_wifi_cmd((PlayerUI *)ctx, 0, NULL, NULL, on); }
static int settings_wifi_scan_cb(void *ctx) { return periph_wifi_cmd((PlayerUI *)ctx, 1, NULL, NULL, 0); }
static int settings_wifi_connect_cb(void *ctx, const char *ssid, const char *psk) { return periph_wifi_cmd((PlayerUI *)ctx, 2, ssid, psk, 0); }
static int settings_wifi_disconnect_cb(void *ctx) { return periph_wifi_cmd((PlayerUI *)ctx, 3, NULL, NULL, 0); }
static int settings_wifi_forget_cb(void *ctx, const char *ssid) { return periph_wifi_cmd((PlayerUI *)ctx, 4, ssid, NULL, 0); }
static int settings_wifi_keep_awake_cb(void *ctx, int on) { return periph_wifi_cmd((PlayerUI *)ctx, 5, NULL, NULL, on); }
static int settings_wifi_ssh_cb(void *ctx, int on) { return periph_wifi_cmd((PlayerUI *)ctx, 6, NULL, NULL, on); }
static void settings_get_airplay_cb(void *ctx, SettingsAirplayStatus *st) { periph_airplay_status((PlayerUI *)ctx, st); }
static int settings_airplay_enable_cb(void *ctx, int on) { return periph_airplay_cmd((PlayerUI *)ctx, 0, NULL, NULL, on); }
static int settings_airplay_scan_cb(void *ctx) { return periph_airplay_cmd((PlayerUI *)ctx, 1, NULL, NULL, 0); }
static int settings_airplay_connect_cb(void *ctx, const char *id, const char *pin) { return periph_airplay_cmd((PlayerUI *)ctx, 2, id, pin, 0); }
static int settings_airplay_disconnect_cb(void *ctx) { return periph_airplay_cmd((PlayerUI *)ctx, 3, NULL, NULL, 0); }
static void settings_get_web_cb(void *ctx, SettingsWebStatus *st) { periph_web_status((PlayerUI *)ctx, st); }
static int settings_web_set_mode_cb(void *ctx, const char *mode) { return periph_web_cmd((PlayerUI *)ctx, 0, mode, 0); }
static int settings_web_set_high_sec_cb(void *ctx, int on) { return periph_web_cmd((PlayerUI *)ctx, 1, NULL, on); }
static int settings_web_pair_start_cb(void *ctx) { return periph_web_cmd((PlayerUI *)ctx, 2, NULL, 0); }
static int settings_web_pair_stop_cb(void *ctx) { return periph_web_cmd((PlayerUI *)ctx, 3, NULL, 0); }
static int settings_web_revoke_all_cb(void *ctx) { return periph_web_cmd((PlayerUI *)ctx, 4, NULL, 0); }
static void settings_get_region_cb(void *ctx, SettingsRegionStatus *st) { periph_region_status((PlayerUI *)ctx, st); }
static int settings_region_set_cb(void *ctx, const char *tz, int c24, int ntp) { return periph_region_set((PlayerUI *)ctx, tz, c24, ntp); }
static int settings_region_set_sb_clock_cb(void *ctx, int on) { return periph_region_set_statusbar_clock((PlayerUI *)ctx, on); }
static int settings_region_set_locale_cb(void *ctx, const char *locale) {
    int rc = periph_region_set_locale((PlayerUI *)ctx, locale);
    if (rc > 0) ui_app_request_restart();
    return rc;
}
static int settings_region_set_time_cb(void *ctx, long long epoch_s) { return periph_region_set_time((PlayerUI *)ctx, epoch_s); }
static int settings_region_ntp_sync_cb(void *ctx) { return periph_region_ntp_sync((PlayerUI *)ctx); }
static int settings_get_lockscreen_cb(void *ctx) { return periph_lockscreen_get((PlayerUI *)ctx); }
static int settings_set_lockscreen_cb(void *ctx, int on) { return periph_lockscreen_set((PlayerUI *)ctx, on); }
static int settings_get_batt_pct_cb(void *ctx) { return periph_battery_pct_get((PlayerUI *)ctx); }
static int settings_set_batt_pct_cb(void *ctx, int on) { return periph_battery_pct_set((PlayerUI *)ctx, on); }

static void settings_request_reboot_cb(void *ctx) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (ui && ui->power_on_shutdown) ui->power_on_shutdown(ui->power_ctx, 1);
}

static int settings_switch_frontend_cb(void *ctx, const char *id) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (!ui || !ui->mf || !id || !id[0]) return -1;
    MfOpId op = 0;
    return mf_system_switch_frontend(ui->mf, id, &op) == MF_OK ? 0 : -1;
}

void player_ui_open_settings(PlayerUI *ui, const char *page) {
    if (!ui) return;
    app_close_btsink(ui);
    app_close_eq(ui);
    /* Settings is a full-content overlay: close the browser underneath so
     * its header/list do not show through the settings shell. */
    if (ui->browser && browser_ui_is_open(ui->browser))
        browser_ui_close(ui->browser);
    if (ui->usbdac && usbdac_ui_is_open(ui->usbdac)) usbdac_ui_close(ui->usbdac);
    if (!ui->settings) {
        SettingsHooks hooks = {
            .on_close = settings_on_close,
            .on_toast = app_settings_on_toast,
            .get_status = settings_get_status_cb,
            .get_bt = settings_get_bt_cb,
            .get_wifi = settings_get_wifi_cb,
            .get_airplay = settings_get_airplay_cb,
            .get_web = settings_get_web_cb,
            .get_region = settings_get_region_cb,
            .start_scan = settings_start_scan_cb,
            .rebuild_db = settings_rebuild_db_cb,
            .mount_sd = settings_mount_sd_cb,
            .unmount_sd = settings_unmount_sd_cb,
            .get_auto_mount = settings_get_auto_mount_cb,
            .set_auto_mount = settings_set_auto_mount_cb,
            .get_persist_playback = settings_get_persist_playback_cb,
            .set_persist_playback = settings_set_persist_playback_cb,
            .get_volume_step = settings_get_volume_step_cb,
            .set_volume_step = settings_set_volume_step_cb,
            .get_high_gain = settings_get_high_gain_cb,
            .set_high_gain = settings_set_high_gain_cb,
            .get_loudness = settings_get_loudness_cb,
            .set_loudness = settings_set_loudness_cb,
            .get_loudness_target = settings_get_loudness_target_cb,
            .set_loudness_target = settings_set_loudness_target_cb,
            .get_balance = settings_get_balance_cb,
            .set_balance = settings_set_balance_cb,
            .get_mono = settings_get_mono_cb,
            .set_mono = settings_set_mono_cb,
            .set_adbd = settings_set_adbd_cb,
            .get_usbdac_latency = app_settings_get_usbdac_latency,
            .set_usbdac_latency = app_settings_set_usbdac_latency,
            .ums_start = settings_ums_start_cb,
            .ums_stop = settings_ums_stop_cb,
            .bt_start = settings_bt_start_cb,
            .bt_scan = settings_bt_scan_cb,
            .bt_scan_stop = settings_bt_scan_stop_cb,
            .bt_pair = settings_bt_pair_cb,
            .bt_connect = settings_bt_connect_cb,
            .bt_disconnect = settings_bt_disconnect_cb,
            .bt_set_powered = settings_bt_set_powered_cb,
            .bt_forget = settings_bt_forget_cb,
            .bt_set_auto_off = settings_bt_set_auto_off_cb,
            .bt_set_codec = settings_bt_set_codec_cb,
            .open_btsink = settings_open_btsink_cb,
            .wifi_set_powered = settings_wifi_power_cb,
            .wifi_scan = settings_wifi_scan_cb,
            .wifi_connect = settings_wifi_connect_cb,
            .wifi_disconnect = settings_wifi_disconnect_cb,
            .wifi_forget = settings_wifi_forget_cb,
            .wifi_set_keep_awake = settings_wifi_keep_awake_cb,
            .wifi_set_ssh = settings_wifi_ssh_cb,
            .airplay_set_enabled = settings_airplay_enable_cb,
            .airplay_scan = settings_airplay_scan_cb,
            .airplay_connect = settings_airplay_connect_cb,
            .airplay_disconnect = settings_airplay_disconnect_cb,
            .web_set_mode = settings_web_set_mode_cb,
            .web_set_high_security = settings_web_set_high_sec_cb,
            .web_pair_start = settings_web_pair_start_cb,
            .web_pair_stop = settings_web_pair_stop_cb,
            .web_revoke_all = settings_web_revoke_all_cb,
            .region_set = settings_region_set_cb,
            .region_set_statusbar_clock = settings_region_set_sb_clock_cb,
            .region_set_locale = settings_region_set_locale_cb,
            .region_set_time = settings_region_set_time_cb,
            .region_ntp_sync = settings_region_ntp_sync_cb,
            .get_power = settings_get_power_cb,
            .set_power = settings_set_power_cb,
            .get_display = settings_get_display_cb,
            .set_display = settings_set_display_cb,
            .get_lockscreen = settings_get_lockscreen_cb,
            .set_lockscreen = settings_set_lockscreen_cb,
            .get_battery_pct = settings_get_batt_pct_cb,
            .set_battery_pct = settings_set_batt_pct_cb,
            .get_theme = settings_get_theme_cb,
            .set_theme = settings_set_theme_cb,
            .get_font_oem = settings_get_font_oem_cb,
            .set_font_oem = settings_set_font_oem_cb,
            .switch_frontend = settings_switch_frontend_cb,
            .get_home_tiles = periph_home_tiles_get,
            .set_home_tiles = periph_home_tiles_set,
            .request_reboot = settings_request_reboot_cb,
            .get_opt_usage = settings_get_opt_usage_cb,
            .refresh_opt_usage = settings_refresh_opt_usage_cb,
            .opt_reset = settings_opt_reset_cb,
            .pause_gpu = settings_pause_gpu_cb,
            .mf = ui->mf,
            .ctx = ui,
        };
        ui->settings = settings_ui_create(ui->content, &ui->fonts, &hooks);
        if (!ui->settings) return;
    }

    if (ui->browser && browser_ui_is_open(ui->browser)) browser_ui_close(ui->browser);

    int was_open = settings_ui_is_open(ui->settings);
    if (!was_open) {
        if (playlist_view_is_open(ui->playlist))
            playlist_view_close(ui->playlist);
        ui_page_enter(ui);
    }
    settings_ui_open(ui->settings, page);
}
static int settings_get_theme_cb(void *ctx) {
    (void)ctx;
    return ui_theme_mode() == UI_THEME_LIGHT ? 1 : 0;
}

static int settings_set_theme_cb(void *ctx, int light) {
    (void)ctx;
    UiThemeMode want = light ? UI_THEME_LIGHT : UI_THEME_DARK;
    if (ui_theme_mode() == want) return 0;
    UiThemeMode old = ui_theme_mode();
    ui_theme_set_mode(want);
    char path[320];
    snprintf(path, sizeof(path), "%s/theme.conf", music_config_dir());
    if (ui_theme_save(path) != 0) {
        ui_theme_set_mode(old);
        return -1;
    }
    ui_app_request_restart();
    return 1;
}

/* font.conf (ADR-0089).  The faces are created once with every label, so the
 * new chain only takes effect after the app re-execs, exactly like the theme
 * switch above. */
static int settings_get_font_oem_cb(void *ctx) {
    (void)ctx;
    return ui_font_prefer_oem();
}

static int settings_set_font_oem_cb(void *ctx, int on) {
    (void)ctx;
    if (ui_font_prefer_oem() == (on ? 1 : 0)) return 0;
    if (ui_font_set_prefer_oem(on) != 0) return -1;
    ui_app_request_restart();
    return 1;
}

static void settings_get_power_cb(void *ctx, PowerConfig *out) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (!ui || !out) return;
    if (ui->power_get_config) ui->power_get_config(ui->power_config_ctx, out);
    else power_config_defaults(out);
    power_config_clamp(out);
}

static int settings_set_power_cb(void *ctx, const PowerConfig *cfg) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (!ui || !cfg || !ui->power_set_config) return -1;
    return ui->power_set_config(ui->power_config_ctx, cfg);
}

/* A switch/slider animation is shorter than a GPU scene's snapshot cadence, so
 * it has to be painted by LVGL (see player_ui_gpu_pause()). */
static void settings_pause_gpu_cb(void *ctx, double ms) {
    player_ui_gpu_pause((PlayerUI *)ctx, ms);
}

static void settings_get_display_cb(void *ctx, DisplayConfig *out) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (!out) return;
    if (ui) *out = ui->display_cfg;
    else display_config_defaults(out);
    display_config_clamp(out);
}

static int settings_set_display_cb(void *ctx, const DisplayConfig *cfg) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (!ui || !cfg) return -1;
    DisplayConfig next = *cfg;
    display_config_clamp(&next);
    const DisplayConfig *cur = &ui->display_cfg;
    int changed = cur->hw_accel != next.hw_accel ||
                  cur->home != next.home || cur->browser != next.browser ||
                  cur->playlist != next.playlist ||
                  cur->settings != next.settings ||
                  cur->visualizer != next.visualizer;
    char path[320];
    snprintf(path, sizeof(path), "%s/display.conf", music_config_dir());
    if (display_config_save(path, &next) != 0) return -1;
    player_ui_set_display_config(ui, &next);
    return changed ? 1 : 0;
}
