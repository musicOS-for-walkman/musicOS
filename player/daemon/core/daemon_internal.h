/* core/daemon_internal.h - the daemon's own state, shared by daemon.c (the
 * control plane and main loop) and daemon_power.c (the Power hooks).
 *
 * Not a public header: `core/daemon.h` keeps MusicosDaemon opaque.  This split
 * exists so daemon.c stays inside the 600-line ratchet while the power wiring
 * (prepare/resume suspend, low battery, screen handshake) keeps its own file.
 */
#ifndef PLAYER_CORE_DAEMON_INTERNAL_H
#define PLAYER_CORE_DAEMON_INTERNAL_H

#include <stdint.h>

#include "daemon/core/daemon.h"
#include "shared/wire/json.h"
#include "shared/power.h"

struct MusicosDaemon {
    PlayerCore core;
    RpcServer *rpc;
    struct RpcInproc *ip;   /* in-process transport channel (opt->inproc) */
    int inproc;
    TapShm *tap;
    TapShm *scope_tap;      /* external-input scope ring (<tap>-scope) */
    char scope_name[160];
    uint32_t last_scope_ms;
    char sock_path[108];
    const char *tap_name;
    uint32_t last_tick_ms;
    uint32_t last_second_ms;
    uint32_t last_key_ms;
    int last_batt_pct, last_batt_chg;
    /* Power policy state (ADR-0098 D6): idle timers derive from the last
     * control-plane request or, when configured, from playback activity. */
    uint32_t last_activity_ms;
    int idle_scale;
    unsigned seen_requests;
    unsigned seen_pokes;
    int dimmed;
    int screen_off;
    uint32_t next_jack_ms, next_bt_ms, next_loudness_ms;
    int last_jack_raw, last_jack_route;
    /* Real power management (ADR-0098 D6): backlight, brightness, CPU
     * policy, low-battery cutoff and the panel handshake all live in power.c
     * now; the daemon only feeds it time, input and mode. */
    Power *power;
    PowerConfig pcfg;
    int64_t resume_base;   /* CLOCK_REALTIME - CLOCK_MONOTONIC baseline */
    uint32_t pcfg_mtime;
    /* S94/PWR-18: mem suspend takes hci0 down (a frozen link is unusable) and
     * the resume hook brings it back. */
    int bt_hci_down;
    /* ADR-0101: Wi-Fi suspend/resume & mem inhibitor tracking. */
    int wifi_suspended;
    int wifi_inhibited;
    int wifi_ind_state, wifi_ind_powered, wifi_ind_connected, wifi_ind_ssh;
    char wifi_ind_ssid[64];
    char wifi_ind_ip[46];
    /* ADR-0102: AirPlay Sender mem inhibitor & route/event tracking. */
    int airplay_inhibited;
    int airplay_ind_state, airplay_ind_enabled, airplay_ind_connected, airplay_ind_streaming;
    char airplay_ind_id[32];
    char airplay_ind_name[96];
    /* ADR-0103: musicos-webd mem inhibitor & status edge tracking. */
    int web_inhibited;
    int web_ind_mode, web_ind_running, web_ind_pair, web_ind_confirm, web_ind_quiescing;
    char web_ind_ip[46];
    /* Resume display ack: retry instead of silently continuing with a dead
     * presenter (2026-12-03 fix review P1-10). */
    int resume_ack_pending;
    int resume_ack_retries;
    /* Per-instance poll state.  These used to be function-local statics, so a
     * second daemon in the same process (host tests) inherited the previous
     * instance's edges/timers. */
    int bt_source_connected;
    char bt_codec_applied_addr[18];
    uint32_t next_heartbeat_ms;
    uint32_t next_bt_indicator_ms;
    int bt_indicator_on, bt_indicator_active;
    int bt_indicator_state;
    char bt_indicator_error[128];
    int last_scanning, last_scan_done, last_scan_total;
    unsigned last_lib_gen;
};

int64_t daemon_wall_minus_mono_ms(void);
void daemon_refresh_tap_flags(MusicosDaemon *d);
void daemon_library_poll(MusicosDaemon *d);
void daemon_hw_poll(MusicosDaemon *d);

void daemon_scope_open(MusicosDaemon *d);
void daemon_scope_close(MusicosDaemon *d);
void daemon_scope_tick(MusicosDaemon *d);

/* CLOCK_BOOTTIME in ms (includes suspend time).  daemon.c owns the clock and
 * daemon_power.c consumes it for the power state machine. */
uint64_t daemon_boot_ms(void);

/* The Power hooks implemented by daemon_power.c (events instead of widgets).
 * daemon_start() copies them and uses the daemon itself as hook context. */
const PowerHooks *daemon_power_hooks(void);

/* Register the power.poke/power.battery/power.set_config callbacks on the RPC
 * server (they reach back into the same state machine). */
void daemon_power_attach(MusicosDaemon *d);

/* Snapshot hook: append the authoritative panel state (state/backlight/mode)
 * to `state.snapshot` and the hello response. */
void daemon_power_write_json(void *ctx, JsonWriter *w);

#endif /* PLAYER_CORE_DAEMON_INTERNAL_H */
