/* shell_ui_events.c - MfEvent dispatch and power/display/input hooks.
 *
 * ADR-0100 Phase 4 split these out of musicos_shell_ui_main.c so the entry
 * stays under the A10 line ceiling.  The shell never owns core/backend state:
 * events update the SDK view/widgets and power/display writes go through
 * mf_cmd_* / mf_system_*.
 */
#define _GNU_SOURCE
#include "frontends/lvgl/app/shell_ui_events.h"

#include "frontends/lvgl/app/app_peripherals.h"
#include "frontends/lvgl/app/app_runtime.h"
#include "frontends/lvgl/app/display_lvgl.h"
#include "frontends/lvgl/app/shell_restore.h"
#include "frontends/lvgl/eq/eq.h"
#include "frontends/lvgl/page/statusbar.h"
#include "frontends/lvgl/ui/gpu_home.h"
#include "frontends/lvgl/ui/ui_art.h"
#include "frontends/lvgl/ui/ui_internal.h"
#include "frontends/lvgl/ui/ui_sortname.h"
#include "frontends/lvgl/ui/web_confirm_ui.h"
#include "frontends/lvgl/ui/bt_addon_ui.h"
#include "frontends/lvgl/ui/dsp_addon_ui.h"
#include "musicos_frontend/mf.h"
#include "musicos_platform/present.h"
#include "frontends/lvgl/app/indev_lvgl.h"
#include "shared/i18n.h"
#include "shared/log.h"
#include "shared/region_config.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

PlayerUI g_ui;
MfClient *g_mf;
/* Set while the daemon has the panel off: a touch then only wakes it. */
int g_screen_off;
int g_panel_error;
int g_dimmed;
int g_ui_ready;
/* Battery: the daemon owns the gauge; keep the last value for the status bar. */
static int g_batt_pct = -1;
static int g_batt_chg;
static int g_batt_mv = -1;
static int32_t g_seen_addon_result_seq = -1;
static int32_t g_seen_dsp_addon_result_seq = -1;

static void on_dsp_addon_decide(void *ctx, const char *provider_id,
                                const char *action, int confirm) {
    (void)ctx;
    if (!g_mf || !provider_id || !provider_id[0] || !action || !action[0]) return;
    MfOpId op = 0;
    MfError rc = mf_cmd_dsp_addon_decide(g_mf, provider_id, action, confirm != 0, &op);
    if (rc != MF_OK) {
        ui_show_toast(&g_ui, TR(STR_DSP_ADDON_TOAST_FAILED));
        return;
    }
    if (confirm) {
        int is_remove = !strcmp(action, "remove");
        ui_show_toast(&g_ui, TR(is_remove ? STR_DSP_ADDON_TOAST_REMOVING
                                          : STR_DSP_ADDON_TOAST_INSTALLING));
    }
}

void shell_sync_dsp_addon_modal(const MfDspView *dsp) {
    if (!dsp || !dsp->present) return;
    const MfDspAddonView *a = &dsp->addon;
    if (g_seen_dsp_addon_result_seq < 0) {
        g_seen_dsp_addon_result_seq = a->result_seq;
    } else if (a->result_seq > g_seen_dsp_addon_result_seq) {
        g_seen_dsp_addon_result_seq = a->result_seq;
        if (!strcmp(a->result, "installed")) {
            ui_show_toast(&g_ui, TR(STR_DSP_ADDON_TOAST_INSTALLED));
        } else if (!strcmp(a->result, "removed")) {
            ui_show_toast(&g_ui, TR(STR_DSP_ADDON_TOAST_REMOVED));
        } else if (!strcmp(a->result, "discarded")) {
            ui_show_toast(&g_ui, TR(STR_DSP_ADDON_TOAST_DISCARDED));
        } else if (!strcmp(a->result, "failed")) {
            if (a->error[0]) {
                char msg[192];
                snprintf(msg, sizeof(msg), TR(STR_DSP_ADDON_TOAST_FAILED_FMT),
                         a->error);
                ui_show_toast(&g_ui, msg);
            } else {
                ui_show_toast(&g_ui, TR(STR_DSP_ADDON_TOAST_FAILED));
            }
        }
    }

    int want = !a->busy && a->provider_id[0] &&
               (!strcmp(a->pending, "install") || !strcmp(a->pending, "remove"));
    if (!want) {
        if (g_ui.dsp_addon) dsp_addon_ui_hide(g_ui.dsp_addon);
        return;
    }
    if (!g_ui.dsp_addon && g_ui.content) {
        g_ui.dsp_addon = dsp_addon_ui_create(g_ui.content, &g_ui.fonts,
                                             on_dsp_addon_decide, NULL);
    }
    if (g_ui.dsp_addon) {
        dsp_addon_ui_show(g_ui.dsp_addon, a->provider_id, a->pending,
                          a->file, a->size);
    }
}

static void on_bt_addon_decide(void *ctx, const char *action, int confirm) {
    (void)ctx;
    if (!g_mf || !action || !action[0]) return;
    MfOpId op = 0;
    MfError rc = mf_cmd_bt_addon_decide(g_mf, action, confirm != 0, &op);
    if (rc != MF_OK) {
        ui_show_toast(&g_ui, TR(STR_BT_ADDON_TOAST_FAILED));
        return;
    }
    if (confirm) {
        int is_remove = !strcmp(action, "remove");
        ui_show_toast(&g_ui, TR(is_remove ? STR_BT_ADDON_TOAST_REMOVING
                                          : STR_BT_ADDON_TOAST_INSTALLING));
    }
}

void shell_sync_bt_addon_modal(const MfBtView *bt) {
    if (!bt || !bt->present) return;
    if (g_seen_addon_result_seq < 0) {
        g_seen_addon_result_seq = bt->addon_result_seq;
    } else if (bt->addon_result_seq > g_seen_addon_result_seq) {
        g_seen_addon_result_seq = bt->addon_result_seq;
        if (!strcmp(bt->addon_result, "installed")) {
            ui_show_toast(&g_ui, TR(STR_BT_ADDON_TOAST_INSTALLED));
        } else if (!strcmp(bt->addon_result, "removed")) {
            ui_show_toast(&g_ui, TR(STR_BT_ADDON_TOAST_REMOVED));
        } else if (!strcmp(bt->addon_result, "discarded")) {
            ui_show_toast(&g_ui, TR(STR_BT_ADDON_TOAST_DISCARDED));
        } else if (!strcmp(bt->addon_result, "failed")) {
            if (bt->addon_error[0]) {
                char msg[192];
                snprintf(msg, sizeof(msg), TR(STR_BT_ADDON_TOAST_FAILED_FMT),
                         bt->addon_error);
                ui_show_toast(&g_ui, msg);
            } else {
                ui_show_toast(&g_ui, TR(STR_BT_ADDON_TOAST_FAILED));
            }
        }
    }

    int want = !bt->addon_busy &&
               (!strcmp(bt->addon_pending, "install") ||
                !strcmp(bt->addon_pending, "remove"));
    if (!want) {
        if (g_ui.bt_addon) bt_addon_ui_hide(g_ui.bt_addon);
        return;
    }
    if (!g_ui.bt_addon && g_ui.content) {
        g_ui.bt_addon = bt_addon_ui_create(g_ui.content, &g_ui.fonts,
                                           on_bt_addon_decide, NULL);
    }
    if (g_ui.bt_addon) {
        bt_addon_ui_show(g_ui.bt_addon, bt->addon_pending, bt->addon_file,
                         bt->addon_size);
    }
}

static void on_web_confirm_decide(void *ctx, const char *confirm_id,
                                  int approved) {
    (void)ctx;
    if (!g_mf) return;
    MfOpId op = 0;
    (void)mf_cmd_web_confirm_decide(g_mf, confirm_id, approved != 0, &op);
    ui_show_toast(&g_ui, TR(approved ? STR_WEBCFG_APPROVED : STR_WEBCFG_DENIED));
}

static void sync_web_confirm_modal(const MfWebView *w) {
    if (!w) return;
    if (!w->confirm_pending || !w->confirm_id[0]) {
        if (g_ui.web_confirm) web_confirm_ui_hide(g_ui.web_confirm);
        return;
    }
    if (!g_ui.web_confirm && g_ui.content) {
        g_ui.web_confirm = web_confirm_ui_create(g_ui.content, &g_ui.fonts,
                                                 on_web_confirm_decide, NULL);
    }
    if (!g_ui.web_confirm) return;
    if (web_confirm_ui_is_open(g_ui.web_confirm)) {
        web_confirm_ui_update(g_ui.web_confirm, w->confirm_id,
                              w->confirm_remaining_s);
    } else {
        web_confirm_ui_show(g_ui.web_confirm, w->confirm_id, w->confirm_kind,
                            w->confirm_name, w->confirm_scopes,
                            w->confirm_code, w->confirm_source,
                            w->confirm_remaining_s);
    }
}

/* Daemon event -> projection mirror -> the pages' existing hooks.  The power
 * handshake is the one event the shell must answer: the daemon waits for the
 * ack before it cuts the panel (ADR-0098 D6). */
/* Typed SDK events: the panel/ACK handshake is the only thing the shell
 * mutates here; every other payload is already in the committed MfView. */
void on_mf_event(void *ctx, const MfEvent *ev) {
    (void)ctx;
    /* mf_open() and the initial handshake run before present_init()/lv_init()
     * and the projection binds; an event must never touch LVGL or present
     * before the explicit catch-up below. */
    if (!g_ui_ready) return;
    switch (ev->kind) {
    case MF_EV_VIEW_COMMITTED:
        (void)ui_lib_reload();
        shell_region_apply();
        player_ui_sync_view(&g_ui);
        if (g_mf) {
            sync_web_confirm_modal(&mf_view(g_mf)->web);
            player_ui_sync_progress(&g_ui);
            shell_sync_bt_addon_modal(&mf_view(g_mf)->bt);
            shell_sync_dsp_addon_modal(mf_dsp_view(g_mf));
            periph_shell_prefs_register(&g_ui);
        }
        shell_sync_screen_from_snapshot(g_mf, &g_ui, &g_screen_off);
        sync_key_capture();
        break;
    case MF_EV_SYNC_STATE:
        if (ev->u.sync.state == MF_SYNC_RESYNCING) {
            shell_restore_mark_resync();
        } else if (ev->u.sync.state == MF_SYNC_ONLINE) {
            (void)shell_restore_take_resync();
            (void)ui_lib_reload();
            player_ui_sync_view(&g_ui);
        }
        break;
    case MF_EV_SCREEN_TRANSITION:
        if (ev->u.screen.on) {
            g_screen_off = 0;
            g_dimmed = 0;
            if (!ev->u.screen.resume) {
                shell_restore_set_mem_resume_wait(0);
                g_panel_error = present_panel_on() != 0;
                display_set_paused(0);
                /* MTKFB_POWEROFF resets command-mode panel GRAM (OTM8018B on
                 * WM1A); static LVGL modals/pages stay black with backlight on
                 * until the next dirty tick unless we commit a frame now. */
                if (!g_panel_error) display_force_redraw();
            }
        } else {
            g_screen_off = 1;
            shell_restore_set_mem_resume_wait(1);
            g_dimmed = 0;
            if (g_ui.lockscreen_enabled) player_ui_lock(&g_ui);
            display_set_paused(1);
            g_panel_error = present_panel_off() != 0;
        }
        if (g_panel_error)
            LOG_I("display", "panel transition failed\n");
        sync_key_capture();
        if (ev->u.screen.ack_id && !g_panel_error)
            (void)mf_ack_screen(g_mf, ev->u.screen.name,
                                ev->u.screen.ack_id);
        break;
    case MF_EV_POWER_WAKE:
        if (!ev->u.wake.resume) {
            g_screen_off = 0;
            g_dimmed = 0;
            shell_restore_set_mem_resume_wait(0);
            g_panel_error = present_panel_on() != 0;
            display_set_paused(0);
            if (!g_panel_error) display_force_redraw();
            sync_key_capture();
        }
        break;
    case MF_EV_SUSPEND_RESUME: {
        int rc = shell_restore_presenter_rebuild();
        if (rc != 0) {
            LOG_I("display", "presenter reinit after resume failed rc=%d\n",
                  rc);
        } else {
            /* power.wake carries resume=1 across mem suspend and is skipped
             * above so we do not draw on the dead EGL context; clear the
             * screen-off gate and restore key capture here once the presenter
             * is live again (matches ref_main.c / classic_main.c). */
            g_screen_off = 0;
            g_dimmed = 0;
            g_panel_error = 0;
            sync_key_capture();
            if (ev->u.suspend.ack_id)
                (void)mf_ack_suspend_resume(g_mf, ev->u.suspend.ack_id);
        }
        display_force_redraw();
        break;
    }
    case MF_EV_POWER_STATE:
        g_dimmed = !strcmp(ev->u.power.power.state, "dim");
        player_ui_sync_view(&g_ui);
        break;
    case MF_EV_BATTERY:
        g_batt_pct = ev->u.battery.capacity;
        g_batt_chg = ev->u.battery.charging ? 1 : 0;
        g_batt_mv = ev->u.battery.voltage_mv;
        break;
    case MF_EV_BT_CHANGED:
        player_ui_set_bt_indicator(&g_ui, ev->u.bt.bt.powered ? 1 : 0,
                                   ev->u.bt.bt.source_connected ? 1 : 0);
        shell_sync_bt_addon_modal(&ev->u.bt.bt);
        settings_ui_radio_changed(g_ui.settings);
        break;
    case MF_EV_POWER_DIALOG:
        player_ui_power_dialog(&g_ui, ev->u.dialog.open ? 1 : 0);
        break;
    case MF_EV_ARTWORK_READY:
        ui_art_ready(ev);
        if (ev->u.artwork.side == 448) player_ui_refresh_track(&g_ui);
        break;
    case MF_EV_EXT_STATUS:
        if (ev->u.ext.domain == MF_EXT_EQ && g_ui.eq && g_mf)
            eq_ui_note_family(g_ui.eq, mf_view(g_mf)->eq.family);
        else if (ev->u.ext.domain == MF_EXT_WIFI && g_mf) {
            const MfView *v = mf_view(g_mf);
            player_ui_set_wifi_indicator(&g_ui, v->wifi.powered ? 1 : 0,
                                         v->wifi.connected ? 1 : 0,
                                         v->wifi.rssi);
            settings_ui_radio_changed(g_ui.settings);
        } else if (ev->u.ext.domain == MF_EXT_AIRPLAY && g_mf) {
            const MfView *v = mf_view(g_mf);
            player_ui_set_airplay_indicator(&g_ui, v->airplay.connected ? 1 : 0);
        } else if (ev->u.ext.domain == MF_EXT_WEB && g_mf) {
            sync_web_confirm_modal(&mf_view(g_mf)->web);
            player_ui_sync_progress(&g_ui);
        } else if (ev->u.ext.domain == MF_EXT_REGION) {
            shell_region_apply();
        } else if (ev->u.ext.domain == MF_EXT_OPT_USAGE && g_ui.settings) {
            settings_ui_refresh_opt(g_ui.settings);
        } else if (ev->u.ext.domain == MF_EXT_DSP) {
            if (g_mf) shell_sync_dsp_addon_modal(mf_dsp_view(g_mf));
            if (g_ui.settings) settings_ui_refresh_dsp(g_ui.settings);
            eq_ui_effects_changed(g_ui.eq);
        }
        break;
    case MF_EV_WEB_CONFIRM:
        if (g_mf) sync_web_confirm_modal(&mf_view(g_mf)->web);
        break;
    case MF_EV_FRONTEND_PREFS:
        periph_shell_prefs_sync(&g_ui);
        break;
    case MF_EV_PLAYBACK_STATE:
    case MF_EV_POSITION:
    case MF_EV_QUEUE_CHANGED:
    case MF_EV_VOLUME_CHANGED:
    case MF_EV_LIBRARY_CHANGED:
        player_ui_sync_view(&g_ui);
        break;
    default:
        break;
    }
}

/* Power long-press dialog hooks: the dialog is the real page widget, the
 * action has to go through the daemon (it owns the process tree and the
 * unmount order). */
void shell_power_shutdown(void *ctx, int reboot) {
    (void)ctx;
    if (!g_mf) return;
    MfOpId op = 0;
    (void)mf_system_shutdown(g_mf, reboot != 0, &op);
}

void shell_power_cancel(void *ctx) {
    (void)ctx;
    if (g_mf) {
        MfOpId op = 0;
        (void)mf_power_dialog_closed(g_mf, &op);
    }
    player_ui_power_dialog(&g_ui, 0);
}

/* Settings -> 显示/电源: the pages save through PlayerUI hooks.  In the
 * in-process player app.c provided them; the shell has no power object of its
 * own, so it reads/writes the same power.conf the daemon re-reads every second
 * (and the path is the daemon's data dir, see S91musicos-ui). */
/* The daemon owns power.conf and applies changes immediately. */
void shell_power_cfg_get(void *ctx, PowerConfig *out) {
    (void)ctx;
    if (!out) return;
    power_config_defaults(out);
    const MfView *v = ui_runtime_view();
    if (!v || !v->power_config.present) return;
    const MfPowerConfig *c = &v->power_config.config;
    out->dim_after_s = c->dim_after_s;
    out->screen_off_after_s = c->screen_off_after_s;
    out->screen_off_on_power_s = c->screen_off_on_power_s;
    out->auto_shutdown_s = c->auto_shutdown_s;
    out->playback_counts_as_activity = c->playback_counts_as_activity;
    out->auto_suspend = c->auto_suspend;
    out->long_press_ms = c->long_press_ms;
    out->perf_mode = c->perf_mode;
    out->backlight_pct = c->backlight_pct;
    out->vis_high_fps = c->vis_high_fps;
    out->vis_keep_awake = c->vis_keep_awake;
    out->low_battery_warn_pct = c->low_battery_warn_pct;
    out->low_battery_off_pct = c->low_battery_off_pct;
    out->low_battery_off_mv = c->low_battery_off_mv;
    out->low_battery_off_delay_s = c->low_battery_off_delay_s;
    power_config_clamp(out);
}

int shell_power_cfg_set(void *ctx, const PowerConfig *cfg) {
    (void)ctx;
    if (!cfg || !g_mf) return -1;
    PowerConfig next = *cfg;
    power_config_clamp(&next);
    MfPowerConfig c;
    memset(&c, 0, sizeof(c));
    c.dim_after_s = next.dim_after_s;
    c.screen_off_after_s = next.screen_off_after_s;
    c.screen_off_on_power_s = next.screen_off_on_power_s;
    c.auto_shutdown_s = next.auto_shutdown_s;
    c.playback_counts_as_activity = next.playback_counts_as_activity;
    c.auto_suspend = next.auto_suspend;
    c.long_press_ms = next.long_press_ms;
    c.perf_mode = next.perf_mode;
    c.backlight_pct = next.backlight_pct;
    c.vis_high_fps = next.vis_high_fps;
    c.vis_keep_awake = next.vis_keep_awake;
    c.low_battery_warn_pct = next.low_battery_warn_pct;
    c.low_battery_off_pct = next.low_battery_off_pct;
    c.low_battery_off_mv = next.low_battery_off_mv;
    c.low_battery_off_delay_s = next.low_battery_off_delay_s;
    MfOpId op = 0;
    return mf_cmd_power_set_config(g_mf, &c, &op) == MF_OK ? 1 : -1;
}

/* Display config: the daemon owns display.conf (no data-dir knowledge here). */
int shell_display_save(void *ctx, const DisplayConfig *cfg) {
    (void)ctx;
    if (!cfg || !g_mf) return -1;
    MfDisplayConfig c;
    memset(&c, 0, sizeof(c));
    c.hw_accel = cfg->hw_accel;
    c.home = cfg->home;
    c.browser = cfg->browser;
    c.playlist = cfg->playlist;
    c.settings = cfg->settings;
    c.visualizer = cfg->visualizer;
    MfOpId op = 0;
    return mf_cmd_display_set(g_mf, &c, &op) == MF_OK ? 1 : -1;
}

void shell_battery_update(void) {
    const MfView *v = ui_runtime_view();
    if (!v) return;
    g_batt_pct = v->power.battery_capacity;
    g_batt_chg = v->power.charging ? 1 : 0;
    g_batt_mv = v->power.battery_mv;
}

void shell_region_apply(void) {
    const MfView *v = ui_runtime_view();
    if (!v || !v->region.present) return;
    RegionConfig cfg;
    memset(&cfg, 0, sizeof(cfg));   /* compared as bytes below */
    region_config_defaults(&cfg);
    if (v->region.timezone[0])
        snprintf(cfg.timezone, sizeof(cfg.timezone), "%s", v->region.timezone);
    if (v->region.locale[0])
        snprintf(cfg.locale, sizeof(cfg.locale), "%s", v->region.locale);
    cfg.clock_24h = v->region.clock_24h ? 1 : 0;
    cfg.statusbar_clock = v->region.statusbar_clock ? 1 : 0;
    cfg.ntp_auto = v->region.ntp_auto ? 1 : 0;
    region_config_clamp(&cfg);
    region_config_set_active(&cfg);
    region_config_apply_tz(cfg.timezone);
    if (g_ui.statusbar) statusbar_tick(g_ui.statusbar);
    /* Every snapshot refresh repeats the same values; marking the page dirty
     * for them would wake the settled GPU home page every few seconds. */
    static RegionConfig applied;
    if (memcmp(&applied, &cfg, sizeof(cfg)) != 0) {
        applied = cfg;
        player_ui_statusbar_dirty();
        gpu_home_mark_dirty(GPU_HOME_DIRTY_STATUS);
    }
    if (!i18n_has_override()) {
        ui_name_set_locale(cfg.locale);
        I18nLang want = I18N_LANG_ZH_CN;
        if (i18n_parse_lang(cfg.locale, &want) == 0 && want != i18n_lang()) {
            i18n_set_lang(want);
            ui_app_request_restart();
        }
    }
}

int shell_battery_read(void *ctx, int *pct, int *charging, int *mv) {
    (void)ctx;
    if (g_batt_pct < 0) return -1;
    if (pct) *pct = g_batt_pct;
    if (charging) *charging = g_batt_chg;
    if (mv) *mv = g_batt_mv;
    return 0;
}

/* Touch activity: the shell owns the panel, the daemon owns the idle timer.
 * The return value is "swallow this press": only a press that wakes a dark
 * panel may be swallowed (otherwise every poke would eat a tap — one tap in
 * two was being dropped). */
static unsigned g_last_poke_ms;

int on_activity(void *ctx) {
    (void)ctx;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    unsigned now = (unsigned)(ts.tv_sec * 1000u + ts.tv_nsec / 1000000u);
    int swallow = g_screen_off || shell_media_resyncing();
    if ((swallow || g_dimmed || now - g_last_poke_ms >= 300) && g_mf) {
        g_last_poke_ms = now;
        MfOpId op = 0;
        (void)mf_power_poke(g_mf, &op);
    }
    return swallow;
}

/* Grabbed keys do not reach the daemon input loop: count them as activity
 * while preserving focus-aware volume routing (ADR-0091 D7). */
void on_key(int keycode, void *ctx) {
    (void)on_activity(ctx);
    if (ctx) player_ui_key((PlayerUI *)ctx, keycode);
}

int on_long_key(int keycode, void *ctx) {
    (void)keycode;
    return !g_screen_off && ctx && player_ui_volume_key_held((PlayerUI *)ctx);
}

/* HOLD switch: say so when it moves, and again when it refuses a touch, or the
 * screen just looks frozen.  A refused touch is not activity, so the panel
 * still dims and turns off in a pocket. */
void on_hold(void *ctx, int on, int moved) {
    if (moved) LOG_I("key", "hold %s\n", on ? "on" : "off");
    if (ctx && !g_screen_off)
        ui_show_toast((PlayerUI *)ctx, TR(on ? STR_HOLD_ON : STR_HOLD_OFF));
}

void sync_key_capture(void) {
#ifndef MUSICOS_HOST
    /* Panel off gives the keys back to the daemon (ADR-0030 silent blind
     * operation); waking grabs them again. */
    indev_lvgl_set_key_cb(g_screen_off ? NULL : on_key, &g_ui);
#endif
}
