/* core/daemon_power.c - the Power hooks for the split stack (ADR-0098 D6).
 *
 * power.c owns the state machine; this file maps its hooks to daemon actions:
 * events for the frontend, audio/Bluetooth/filesystem work for mem suspend,
 * and low-battery events.  The legacy player kept the same code inline in
 * app.c; splitting it keeps daemon.c (control plane + loop) under the line
 * ratchet.
 */
#define _GNU_SOURCE
#include "daemon/core/daemon_internal.h"
#include "shared/wire/json.h"
#include "daemon/rpc/rpc_internal.h"

#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#ifndef MUSICOS_HOST
#include <time.h>
#endif

#include "daemon/audio/audio.h"
#include "daemon/audio/sfx.h"
#include "daemon/dsp/dsp.h"
#include "daemon/audio/audio_settings.h"
#include "daemon/bt/backend.h"
#include "daemon/wifi/backend.h"
#include "daemon/airplay/backend.h"
#include "daemon/web/backend.h"
#include "daemon/btsink/backend.h"
#include "daemon/core/playback.h"
#include "daemon/core/session.h"
#include "shared/fsutil.h"
#include "shared/log.h"
#include "daemon/audio/volume_state.h"

/* ---- power hooks (events instead of widgets) -------------------------- */


static void emit_ev(MusicosDaemon *d, const char *name, const char *data) {
    if (d && d->rpc) rpc_server_emit(d->rpc, name, data ? data : "{}");
}

static int ph_audio_playing(void *ctx) { (void)ctx; return audio_playing(); }
static int ph_audio_paused(void *ctx) { (void)ctx; return !audio_playing(); }
static unsigned ph_audio_xruns(void *ctx) { (void)ctx; return audio_xrun_count(); }

static void ph_show_dialog(void *ctx) {
    emit_ev((MusicosDaemon *)ctx, "power.dialog", "{}");
}
static void ph_hide_dialog(void *ctx) {
    emit_ev((MusicosDaemon *)ctx, "power.dialog_close", "{}");
}
/* Suspend preparation for the split stack (ADR-0034 / PWR-18).
 *
 * By the time power.c arms autosleep the frontend has already stopped
 * compositing and powered the panel down (screen-off), so what is left is the
 * daemon side: close the PCM, quiet the filesystem and take hci0 down.  EGL is
 * deliberately *not* released here -- eglTerminate is the Mali hang of PWR-30
 * -- the frontend re-inits its presenter from power.suspend_resume instead.
 * A live Bluetooth link (sink stream or connected peer) would be dropped by
 * the freeze, so veto and let the next attempt retry (PWR-34). */
static int ph_prepare_suspend(void *ctx) {
    MusicosDaemon *d = (MusicosDaemon *)ctx;
    if (!d || !d->rpc) return 1;
    BtSnapshot bs;
    bt_backend_snapshot(&bs);
    BtSinkStatus sink;
    memset(&sink, 0, sizeof(sink));
    btsink_backend_get_status(&sink);
    int sink_mode = sink.state == BT_SINK_STREAMING ||
                    sink.state == BT_SINK_CONNECTING;
    if (sink_mode || bs.current[0]) {
        LOG_I("daemon", "suspend vetoed: bt %s active\n",
              sink_mode ? "sink" : "peer");
        return 1;
    }
    if (airplay_backend_is_connected()) {
        LOG_I("daemon", "suspend vetoed: airplay sender active\n");
        return 1;
    }
    if (web_backend_lease_active()) {
        LOG_I("daemon", "suspend vetoed: web sync lease active\n");
        return 1;
    }
    web_backend_suspend();
    airplay_backend_suspend();
    if (wifi_backend_keep_awake_active()) {
        LOG_I("daemon", "suspend vetoed: wifi keep_awake active\n");
        return 1;
    }
    WifiSnapshot ws;
    memset(&ws, 0, sizeof(ws));
    wifi_backend_snapshot(&ws);
    if (ws.powered && !d->wifi_suspended) {
        wifi_backend_suspend();
        d->wifi_suspended = 1;
    }
    if (bs.powered && !d->bt_hci_down &&
        proc_system("/usr/bin/hciconfig hci0 down >/dev/null 2>&1") == 0)
        d->bt_hci_down = 1;
    audio_settings_flush();
    volume_state_flush();
    dsp_supervisor_suspend();
    audio_sfx_idle_preempt();
    audio_sfx_discard();
    core_suspend_audio(&d->core);
    sync();
    LOG_I("daemon", "suspend prepared: pcm closed bt_down=%d synced\n",
          d->bt_hci_down);
#ifndef MUSICOS_HOST
    /* hci0 down raises the WMT wake source for a few hundred ms; MTK's
     * autosleep aborts silently if any source is still active when it runs
     * (2026-12-14 ZX300A: active wakeup source MT662x).  Let it settle before
     * the caller arms autosleep. */
    struct timespec settle = {0, 250 * 1000 * 1000};
    nanosleep(&settle, NULL);
#endif
    return 0;
}
static void ph_screen_off(void *ctx) {
    MusicosDaemon *d = (MusicosDaemon *)ctx;
    if (!d || !d->rpc) return;
    /* The daemon already dimmed the backlight; ask the frontend to stop
     * compositing and wait (briefly) for its ack. */
    rpc_server_request_ack(d->rpc, "power.screen_off",
                          "{\"reason\":\"policy\"}", 500);
}
static int ph_screen_on(void *ctx) {
    MusicosDaemon *d = (MusicosDaemon *)ctx;
    char data[32];
    int resume = d && d->power && power_display_prepared(d->power);
    snprintf(data, sizeof(data), "{\"resume\":%d}", resume ? 1 : 0);
    emit_ev(d, "power.wake", data);
    return 0;
}
static int ph_resume_display(void *ctx) {
    MusicosDaemon *d = (MusicosDaemon *)ctx;
    if (!d) return 0;
    /* power_wake_restore() can run several times before the frontend ack
     * arrives (input + state change).  Re-requesting each time made the shell
     * re-init EGL 3-4 times, which the user saw as black/current flashes. */
    if (d->resume_ack_pending) return 1;
    if (d->bt_hci_down) {
        d->bt_hci_down = 0;
        if (proc_system("/usr/bin/hciconfig hci0 up >/dev/null 2>&1") == 0)
            (void)bt_backend_set_powered(1);
        LOG_I("daemon", "bt hci0 restored after resume\n");
    }
    if (d->wifi_suspended) {
        d->wifi_suspended = 0;
        wifi_backend_resume();
        LOG_I("daemon", "wifi resume queued after suspend\n");
    }
    /* The frontend owns EGL: the Mali context does not survive mem, so ask it
     * to rebuild the presenter before the first post-resume frames go to a
     * dead context.  GPU scenes rebuild off present_context_gen(). */
    /* Ask the frontend to rebuild and wait (briefly) for its ack, so a failed
     * presenter reinit is visible instead of silently returning success. */
    d->resume_ack_pending = 1;
    d->resume_ack_retries = 0;
    rpc_server_request_ack(d->rpc, "power.suspend_resume", "{}", 2000);
    return 1;   /* power.c keeps display_prepared until the ack arrives */
}
static void ph_recover_usb(void *ctx) {
    (void)ctx;
#ifndef MUSICOS_HOST
    /* After mem the MUSB UDC can stay detached even though the gadget state
     * looks writable; the legacy player ran this recovery too (P1-10). */
    char *const argv[] = { (char *)"usb-recover", NULL };
    if (proc_spawn("/usr/bin/usb-recover", argv,
                   PROC_SPAWN_DETACH | PROC_SPAWN_QUIET) < 0)
        LOG_I("power", "usb-recover spawn failed\n");
#endif
}
static int ph_busy(void *ctx) { (void)ctx; return library_scanning(); }
static int ph_keep_screen_on(void *ctx) {
    (void)ctx;
    return 0;
}
static void ph_prepare_shutdown(void *ctx, int reboot) {
    (void)reboot;
    MusicosDaemon *d = (MusicosDaemon *)ctx;
    if (!d) return;
    session_save(&d->core);
    audio_sfx_idle_preempt();
    audio_stop();
    dsp_supervisor_shutdown();
    sync();
}
static void ph_low_battery_warn(void *ctx, const PowerBattery *b,
                               int shutdown_in_s) {
    char data[96];
    snprintf(data, sizeof(data), "{\"capacity\":%d,\"shutdown_in_s\":%d}",
             b ? b->capacity : -1, shutdown_in_s);
    emit_ev((MusicosDaemon *)ctx, "power.low_battery", data);
}
static void ph_low_battery_cancel(void *ctx) {
    emit_ev((MusicosDaemon *)ctx, "power.low_battery_cancel", "{}");
}

static void pm_touch_cb(void *ctx) {
    MusicosDaemon *d = (MusicosDaemon *)ctx;
    if (!d || !d->power) return;
    power_note_input(d->power, POWER_INPUT_TOUCH, daemon_boot_ms());
    power_tick(d->power, daemon_boot_ms());
}

static int pm_battery_cb(void *ctx, PowerBattery *out) {
    MusicosDaemon *d = (MusicosDaemon *)ctx;
    if (!d || !d->power || !out) return -1;
    return power_battery_read(d->power, out) == 0 ? 0 : -1;
}

static void pm_resume_ack_cb(void *ctx) {
    MusicosDaemon *d = (MusicosDaemon *)ctx;
    if (!d) return;
    d->resume_ack_pending = 0;
    d->resume_ack_retries = 0;
    if (d->power) power_resume_display_done(d->power);
}

static void pm_resume_timeout_cb(void *ctx) {
    MusicosDaemon *d = (MusicosDaemon *)ctx;
    if (!d) return;
    d->resume_ack_pending = 0;
    d->resume_ack_retries = 0;
    LOG_I("daemon", "resume display ack timed out; forcing recovery\n");
    if (d->power) power_resume_display_done(d->power);
}

static void pm_dialog_close_cb(void *ctx) {
    MusicosDaemon *d = (MusicosDaemon *)ctx;
    if (d && d->power) power_dialog_closed(d->power, daemon_boot_ms());
}

static void pm_apply_cb(void *ctx, const PowerConfig *cfg) {
    MusicosDaemon *d = (MusicosDaemon *)ctx;
    if (!d || !d->power || !cfg) return;
    d->pcfg = *cfg;
    power_set_config(d->power, cfg);
}

static void ph_on_state(void *ctx, PowerState state, const char *reason) {
    MusicosDaemon *d = (MusicosDaemon *)ctx;
    const char *name = power_state_name(state);
    char data[160];
    snprintf(data, sizeof(data), "{\"state\":\"%s\",\"reason\":\"%s\"}",
             name, reason ? reason : "");
    emit_ev(d, "power.state", data);
    /* Keep the older, page-level events the shell already listens to. */
    if (state == POWER_DIM) emit_ev(d, "power.dim", "{\"on\":1}");
    else if (state == POWER_ACTIVE) emit_ev(d, "power.dim", "{\"on\":0}");
    LOG_I("daemon", "power state=%s reason=%s\n", name, reason ? reason : "");
}

static const PowerHooks k_power_hooks = {
    .audio_playing = ph_audio_playing,
    .audio_paused = ph_audio_paused,
    .audio_xruns = ph_audio_xruns,
    .show_shutdown_dialog = ph_show_dialog,
    .hide_shutdown_dialog = ph_hide_dialog,
    .prepare_suspend = ph_prepare_suspend,
    .screen_off = ph_screen_off,
    .screen_on = ph_screen_on,
    .resume_display = ph_resume_display,
    .recover_usb = ph_recover_usb,
    .busy = ph_busy,
    .keep_screen_on = ph_keep_screen_on,
    .prepare_shutdown = ph_prepare_shutdown,
    .low_battery_warn = ph_low_battery_warn,
    .low_battery_cancel = ph_low_battery_cancel,
    .on_state = ph_on_state,
};


/* power.poke / power.battery / power.set_config call back into the state
 * machine instead of owning their own copy of it. */
void daemon_power_attach(MusicosDaemon *d) {
    if (!d || !d->rpc) return;
    d->rpc->pm_ctx = d;
    d->rpc->pm_touch = pm_touch_cb;
    d->rpc->pm_battery = pm_battery_cb;
    d->rpc->pm_apply = pm_apply_cb;
    d->rpc->pm_dialog_close = pm_dialog_close_cb;
    d->rpc->pm_resume_ack = pm_resume_ack_cb;
    d->rpc->pm_resume_timeout = pm_resume_timeout_cb;
}

const PowerHooks *daemon_power_hooks(void) { return &k_power_hooks; }

/* Snapshot hook: the frontend must see the same panel state the daemon has,
 * including a screen that is already off when it connects (P1-09). */
void daemon_power_write_json(void *ctx, JsonWriter *w) {
    Power *p = (Power *)ctx;
    if (!p) {
        json_str(w, "state", "active");
        return;
    }
    json_str(w, "state", power_state_name(power_state(p)));
    const PowerConfig *cfg = power_get_config(p);
    json_int(w, "backlight", cfg ? cfg->backlight_pct : 100);
    json_int(w, "fade", power_fade_active(p) ? 1 : 0);
    json_int(w, "mode", (int)power_mode(p));
    /* Include the gauge in the handshake: battery events are periodic, and a
     * cold frontend would otherwise paint an empty status bar until the next
     * one arrives (the split shell's first frames showed no percentage). */
    const PowerBattery *b = power_battery(p);
    if (b && b->present) {
        json_int(w, "battery_capacity", b->capacity);
        json_int(w, "battery_mv",
                 b->voltage_uv >= 0 ? b->voltage_uv / 1000 : -1);
        json_int(w, "battery_charging", b->charging);
    }
}
