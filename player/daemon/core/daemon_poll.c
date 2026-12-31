/* core/daemon_poll.c - the daemon's main-loop poll and periodic service.
 *
 * Split out of daemon.c in ADR-0100 Phase 4 to keep daemon.c under the A10
 * line ceiling.  It owns no state of its own; counters live in
 * daemon_internal.h and helpers are shared with daemon.c.
 */
#define _GNU_SOURCE
#include "daemon/core/daemon.h"
#include "daemon/core/daemon_internal.h"

#include "shared/wire/json.h"
#include "daemon/rpc/rpc_internal.h"
#include "daemon/rpc/rpc_inproc.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "daemon/audio/audio.h"
#include "daemon/audio/sfx.h"
#include "daemon/dsp/dsp.h"
#include "daemon/dsp/dsp_addon.h"
#include "daemon/bt/addon.h"
#include "daemon/bt/backend.h"
#include "daemon/bt/prefs.h"
#include "daemon/wifi/backend.h"
#include "daemon/airplay/backend.h"
#include "daemon/web/backend.h"
#include "daemon/audio/mix.h"
#include "daemon/core/playback.h"
#include "daemon/core/queue.h"
#include "daemon/core/route.h"
#include "daemon/core/keys.h"
#include "daemon/btsink/backend.h"
#include "daemon/audio/jack.h"
#include "daemon/core/eq_service.h"
#include "daemon/audio/loudness.h"
#include "daemon/core/usbdac_handover.h"
#include "daemon/audio/audio_settings.h"
#include "daemon/usbdac/backend.h"
#include "daemon/core/session.h"
#include "shared/power.h"
#include "daemon/core/settings.h"
#include "daemon/library/library.h"
#include "shared/log.h"
#include "shared/fsutil.h"
#include "shared/pathcfg.h"
#include "daemon/storage/opt_state.h"
#include "daemon/storage/storage.h"
#include "daemon/audio/volume_state.h"

int artwork_take_ready(char *out, size_t cap, int *side);

static int wifi_rssi_bars(int connected, int rssi, int prev_bars) {
    if (!connected) return 0;
    if (rssi == 0) return 2;
    if (prev_bars == 1) return rssi >= -67 ? 2 : 1;
    if (prev_bars == 2) return rssi < -73 ? 1 : 2;
    return rssi >= -70 ? 2 : 1;
}

void daemon_poll(MusicosDaemon *d, int timeout_ms) {
    if (!d) return;
    rpc_media_async_tick(d->rpc);
    rpc_eq_async_tick(d->rpc);
    daemon_scope_tick(d);
    audio_sfx_tick(d->core.volume,
                   d->power && power_state(d->power) == POWER_SCREEN_OFF);
    /* Sleep until an RPC arrives, a key is pressed, or the next scheduled
     * tick.  Only a running backlight fade needs a 16 ms cadence; otherwise a
     * quiet device wakes once a second (the old code spun every 50 ms). */
    unsigned ready = 0;
#ifndef MUSICOS_WASM
    if (!d->inproc) {
        int keyfds[KEYS_MAX_FDS];
        int nkey = keys_fd_count();
        if (nkey > KEYS_MAX_FDS) nkey = KEYS_MAX_FDS;
        for (int i = 0; i < nkey; i++) keyfds[i] = keys_fd_at(i);
        int wait = timeout_ms;
        if (d->power && power_fade_active(d->power)) wait = 16;
        if (audio_settings_ui_sfx() &&
            (!d->power || power_state(d->power) != POWER_SCREEN_OFF) &&
            wait > 15) {
            wait = 15;
        }
        if (rpc_eq_async_busy() || rpc_media_async_busy() ||
            (audio_external_output_active() && !audio_mix_active())) {
            if (wait > 20) wait = 20;
        }
        if (wait > 1000) wait = 1000;
        rpc_server_poll_ex(d->rpc, wait, keyfds, nkey, &ready);
    }
#else
    (void)timeout_ms;
#endif
    uint32_t now = core_now_ms();
    /* A mem resume shows up as a jump in CLOCK_REALTIME - CLOCK_MONOTONIC:
     * the wall clock keeps running across suspend (the kernel restores it from
     * the RTC) while monotonic freezes.  On a jump: close the sleep gate,
     * restore hci0/USB and ask the frontend to rebuild its presenter before
     * another suspend can be armed (PWR-18; the legacy player did this in its
     * loop).  CLOCK_BOOTTIME is useless here -- on this 3.10 MTK kernel it
     * equals CLOCK_MONOTONIC (2026-12-04: both 86.304 s, /proc/uptime frozen
     * across a 12 s suspend). */
    if (d->power) {
        int64_t off = daemon_wall_minus_mono_ms();
        if (d->resume_base && off > d->resume_base + 1000 &&
            power_suspend_armed(d->power)) {
            power_notify_resume(d->power, daemon_boot_ms(),
                                (uint64_t)(off - d->resume_base));
            d->resume_base = off;
        } else {
            d->resume_base = off;   /* drift, or the first sample after boot */
        }
    }
    if (ready) {
        /* A key is pending: decode and act on it immediately instead of at the
         * next tick. */
        unsigned keys_ev = 0;
        int key_actions = keys_poll(&d->core, &keys_ev);
        if (d->power) {
            if (keys_ev & KEYS_EV_POWER_DOWN) {
                LOG_I("daemon", "power key down\n");
                power_power_key(d->power, 1, daemon_boot_ms());
            }
            if (keys_ev & KEYS_EV_POWER_UP) {
                LOG_I("daemon", "power key up\n");
                power_power_key(d->power, 0, daemon_boot_ms());
            }
            if (key_actions > 0 && !(keys_ev & (KEYS_EV_POWER_DOWN |
                                                KEYS_EV_POWER_UP))) {
                /* ADR-0030: media/volume keys in SCREEN_OFF stay silent. */
                if (power_state(d->power) == POWER_SCREEN_OFF)
                    power_note_silent_input(d->power, daemon_boot_ms());
                else
                    power_note_input(d->power, POWER_INPUT_KEY, daemon_boot_ms());
            }
            power_tick(d->power, daemon_boot_ms());
        }
    }
    if (now - d->last_tick_ms >= 100) {
        d->last_tick_ms = now;
        core_tick_audio(&d->core);
        if (dsp_supervisor_take_dirty())
            rpc_dsp_emit_changed(d->rpc);
        if (dsp_supervisor_take_reopen_needed() &&
            audio_active() && !audio_cal_active() && !audio_mix_active() &&
            d->core.meta.audio_file[0]) {
            double pos = audio_position_seconds();
            int was_paused = !audio_playing();
            int rc = was_paused
                ? audio_start_at_paused(d->core.meta.audio_file, pos)
                : audio_start_at(d->core.meta.audio_file, pos);
            if (rc == 0) {
                audio_set_volume(d->core.volume);
                core_queue_arm_engine(&d->core);
            }
        }
        /* Heartbeat makes a lost tail event visible: the next beat's seq is
         * not contiguous, so the shell re-pulls the snapshot (P0-05). */
        if (now - d->next_heartbeat_ms >= 5000) {
            d->next_heartbeat_ms = now;
            rpc_server_emit(d->rpc, "state.heartbeat", "{}");
        }
        /* Check drop-in codec addon status: reap finished installer every 100 ms,
         * and lstat() the drop-in dir on the 1 s cadence (skipped while UMS holds
         * /contents).  Never decompresses or executes drop-ins without confirmation. */
        {
            int do_scan = (now - d->next_bt_indicator_ms >= 1000);
            int woke_prompt = 0;
            if (bt_addon_tick(storage_ums_active(), do_scan, &woke_prompt)) {
                if (woke_prompt && d->rpc && rpc_server_has_primary(d->rpc) &&
                    d->rpc->pm_touch)
                    d->rpc->pm_touch(d->rpc->pm_ctx);
                BtSnapshot bs_now;
                memset(&bs_now, 0, sizeof(bs_now));
                bt_backend_snapshot(&bs_now);
                int b_on = bs_now.powered && bs_now.state != BT_STATE_OFF;
                int b_act = bs_now.current[0] || bs_now.sink_connected;
                char doc[64];
                snprintf(doc, sizeof(doc), "{\"on\":%d,\"active\":%d}",
                         b_on ? 1 : 0, b_act ? 1 : 0);
                rpc_server_emit(d->rpc, "bt.changed", doc);
            }
            int dsp_woke = 0;
            char reloaded_id[33] = "";
            if (dsp_addon_tick(storage_ums_active(), do_scan, &dsp_woke,
                               reloaded_id, sizeof(reloaded_id))) {
                if (reloaded_id[0])
                    dsp_supervisor_reload_providers(reloaded_id);
                if (dsp_woke && d->rpc && rpc_server_has_primary(d->rpc) &&
                    d->rpc->pm_touch)
                    d->rpc->pm_touch(d->rpc->pm_ctx);
                rpc_dsp_emit_changed(d->rpc);
            }
        }
        /* Push the three-state BT indicator instead of letting the frontend
         * poll bt.get: a synchronous poll during A2DP teardown could block the
         * shell UI thread for seconds (stale status-bar volume). */
        if (now - d->next_bt_indicator_ms >= 1000) {
            d->next_bt_indicator_ms = now;
            BtSnapshot bs;
            memset(&bs, 0, sizeof(bs));
            bt_backend_snapshot(&bs);
            int on = bs.powered && bs.state != BT_STATE_OFF;
            int active = bs.current[0] || bs.sink_connected;
            int bt_busy = active || bs.discovering ||
                          bs.state == BT_STATE_PAIRING ||
                          bs.state == BT_STATE_CONNECTING ||
                          bs.sink_running;
            if (bt_prefs_auto_off_tick(on, bt_busy, now)) {
                LOG_I("daemon", "bt idle for %ds, powering off adapter\n",
                      bt_prefs_auto_off());
                (void)bt_backend_set_powered(0);
            }
            if (bs.source_connected && bs.source_addr[0]) {
                if (strcmp(d->bt_codec_applied_addr, bs.source_addr) != 0) {
                    snprintf(d->bt_codec_applied_addr,
                             sizeof(d->bt_codec_applied_addr), "%s",
                             bs.source_addr);
                    const char *pref = bt_prefs_codec();
                    if (pref && strcmp(pref, "auto") != 0 &&
                        strcmp(pref, bs.codec) != 0) {
                        int supported = !bs.available_codecs[0];
                        if (!supported) {
                            size_t plen = strlen(pref);
                            const char *p = bs.available_codecs;
                            while (*p) {
                                while (*p == ',' || *p == ' ' || *p == '\t') p++;
                                if (!*p) break;
                                const char *st = p;
                                while (*p && *p != ',' && *p != ' ' && *p != '\t') p++;
                                if ((size_t)(p - st) == plen &&
                                    memcmp(st, pref, plen) == 0) {
                                    supported = 1;
                                    break;
                                }
                            }
                        }
                        if (supported)
                            (void)bt_backend_set_codec(pref);
                    }
                }
            } else {
                d->bt_codec_applied_addr[0] = 0;
            }
            if (on != d->bt_indicator_on || active != d->bt_indicator_active ||
                (int)bs.state != d->bt_indicator_state ||
                strcmp(bs.error, d->bt_indicator_error) != 0) {
                d->bt_indicator_on = on;
                d->bt_indicator_active = active;
                d->bt_indicator_state = (int)bs.state;
                snprintf(d->bt_indicator_error, sizeof(d->bt_indicator_error),
                         "%s", bs.error);
                char doc[64];
                snprintf(doc, sizeof(doc), "{\"on\":%d,\"active\":%d}",
                         on ? 1 : 0, active ? 1 : 0);
                rpc_server_emit(d->rpc, "bt.changed", doc);
            }
            /* Sync Wi-Fi keep_awake mem inhibitor + emit wifi.changed (ADR-0101). */
            WifiSnapshot ws;
            memset(&ws, 0, sizeof(ws));
            wifi_backend_snapshot(&ws);
            int want_inh = (ws.powered && ws.keep_awake) ? 1 : 0;
            if (d->power && want_inh != d->wifi_inhibited) {
                if (want_inh)
                    (void)power_inhibit_mem(d->power, "wifi_keep_awake");
                else
                    (void)power_uninhibit_mem(d->power, "wifi_keep_awake");
                d->wifi_inhibited = want_inh;
            }
            int wifi_bars = wifi_rssi_bars(ws.connected, ws.rssi, d->wifi_ind_bars);
            if ((int)ws.state != d->wifi_ind_state ||
                ws.powered != d->wifi_ind_powered ||
                ws.connected != d->wifi_ind_connected ||
                ws.ssh_running != d->wifi_ind_ssh ||
                wifi_bars != d->wifi_ind_bars ||
                strcmp(ws.ssid, d->wifi_ind_ssid) != 0 ||
                strcmp(ws.ip, d->wifi_ind_ip) != 0) {
                int was_connected = d->wifi_ind_connected > 0;
                d->wifi_ind_state = (int)ws.state;
                d->wifi_ind_powered = ws.powered;
                d->wifi_ind_connected = ws.connected;
                d->wifi_ind_ssh = ws.ssh_running;
                d->wifi_ind_bars = wifi_bars;
                snprintf(d->wifi_ind_ssid, sizeof(d->wifi_ind_ssid), "%s", ws.ssid);
                snprintf(d->wifi_ind_ip, sizeof(d->wifi_ind_ip), "%s", ws.ip);
                if (!was_connected && ws.connected)
                    rpc_region_trigger_ntp_auto();
                char wdoc[256];
                JsonWriter ww;
                json_init(&ww, wdoc, sizeof(wdoc));
                json_obj_open(&ww, NULL);
                json_str(&ww, "state", wifi_state_name(ws.state));
                json_int(&ww, "powered", ws.powered);
                json_int(&ww, "connected", ws.connected);
                json_int(&ww, "rssi", ws.rssi);
                json_int(&ww, "ssh_running", ws.ssh_running);
                json_str(&ww, "ssid", ws.ssid);
                json_str(&ww, "ip", ws.ip);
                json_obj_close(&ww);
                if (json_done(&ww)) rpc_server_emit(d->rpc, "wifi.changed", wdoc);
            }
            /* Sync AirPlay Sender route, mem inhibitor, and airplay.changed (ADR-0102). */
            AirplaySnapshot as;
            memset(&as, 0, sizeof(as));
            airplay_backend_snapshot(&as);
            int want_ap_inh = (as.connected || as.streaming) ? 1 : 0;
            if (d->power && want_ap_inh != d->airplay_inhibited) {
                if (want_ap_inh)
                    (void)power_inhibit_mem(d->power, "airplay_sender");
                else
                    (void)power_uninhibit_mem(d->power, "airplay_sender");
                d->airplay_inhibited = want_ap_inh;
            }
            if (as.connected && as.current_id[0]) {
                core_set_airplay_output(&d->core, as.current_id, as.sample_rate);
            } else if (d->core.airplay_output[0]) {
                core_set_airplay_output(&d->core, "", 0);
            }
            if ((int)as.state != d->airplay_ind_state ||
                as.enabled != d->airplay_ind_enabled ||
                as.connected != d->airplay_ind_connected ||
                as.streaming != d->airplay_ind_streaming ||
                strcmp(as.current_id, d->airplay_ind_id) != 0 ||
                strcmp(as.current_name, d->airplay_ind_name) != 0) {
                d->airplay_ind_state = (int)as.state;
                d->airplay_ind_enabled = as.enabled;
                d->airplay_ind_connected = as.connected;
                d->airplay_ind_streaming = as.streaming;
                snprintf(d->airplay_ind_id, sizeof(d->airplay_ind_id), "%s", as.current_id);
                snprintf(d->airplay_ind_name, sizeof(d->airplay_ind_name), "%s", as.current_name);
                char adoc[256];
                JsonWriter aw;
                json_init(&aw, adoc, sizeof(adoc));
                json_obj_open(&aw, NULL);
                json_str(&aw, "state", airplay_state_name(as.state));
                json_int(&aw, "enabled", as.enabled);
                json_int(&aw, "connected", as.connected);
                json_int(&aw, "streaming", as.streaming);
                json_str(&aw, "current_id", as.current_id);
                json_str(&aw, "current_name", as.current_name);
                json_str(&aw, "codec", as.codec);
                json_int(&aw, "sample_rate", as.sample_rate);
                json_obj_close(&aw);
                if (json_done(&aw)) rpc_server_emit(d->rpc, "airplay.changed", adoc);
            }
            /* Sync musicos-webd supervisor, mem lease, and web.changed (ADR-0103). */
            {
                char exp_cid[48] = "";
                if (web_backend_tick(now, ws.ip, ws.connected, exp_cid, sizeof(exp_cid)) &&
                    exp_cid[0]) {
                    char ev[128];
                    snprintf(ev, sizeof(ev),
                             "{\"confirm_id\":\"%s\",\"decision\":\"expired\"}",
                             exp_cid);
                    rpc_server_emit(d->rpc, "web.confirm_result", ev);
                }
                WebSnapshot webs;
                web_backend_snapshot(&webs);
                int want_web_inh = webs.lease_active ? 1 : 0;
                if (d->power && want_web_inh != d->web_inhibited) {
                    if (want_web_inh)
                        (void)power_inhibit_mem(d->power, "web_sync");
                    else
                        (void)power_uninhibit_mem(d->power, "web_sync");
                    d->web_inhibited = want_web_inh;
                }
                if ((int)webs.mode != d->web_ind_mode ||
                    webs.running != d->web_ind_running ||
                    webs.pair_active != d->web_ind_pair ||
                    webs.confirm_pending != d->web_ind_confirm ||
                    webs.quiescing != d->web_ind_quiescing ||
                    strcmp(webs.lan_ip, d->web_ind_ip) != 0) {
                    d->web_ind_mode = (int)webs.mode;
                    d->web_ind_running = webs.running;
                    d->web_ind_pair = webs.pair_active;
                    d->web_ind_confirm = webs.confirm_pending;
                    d->web_ind_quiescing = webs.quiescing;
                    snprintf(d->web_ind_ip, sizeof(d->web_ind_ip), "%s", webs.lan_ip);
                    rpc_web_emit_changed(d->rpc);
                }
            }
        }
        rpc_eq_async_tick(d->rpc);
        /* A user action wakes the panel on the next 100 ms tick, not on the
         * 1 s policy tick: the shell repaints immediately and the response
         * feels instant. */
        /* Any user-intent request is input for the power state machine; the
         * frontend's power.poke marks it as a touch (touch may wake a dark
         * panel, a media key may not, ADR-0030).  Read-only polls never reach
         * this point: dispatch() counts only the user-intent allowlist, so the
         * shell's 5 s power.battery poll cannot wake the panel (PWR-38). */
        unsigned seq_now = rpc_server_request_seq(d->rpc);
        unsigned pokes = rpc_server_touch_pokes(d->rpc);
        if (seq_now != d->seen_requests) {
            d->seen_requests = seq_now;
            if (d->power)
            {
                int touch = rpc_server_touch_pokes(d->rpc) != d->seen_pokes;
                power_note_input(d->power,
                                 touch ? POWER_INPUT_TOUCH : POWER_INPUT_KEY,
                                 daemon_boot_ms());
                /* Restore the backlight on this tick: the 1 s policy cadence
                 * made a dim->normal wake feel laggy. */
            }
        }
        d->seen_pokes = pokes;
        /* The fade/dim/off state machine needs a regular tick even when nobody
         * is talking to us; 100 ms is its idle cadence. */
        if (d->power && !opt_state_is_resetting())
            power_tick(d->power, daemon_boot_ms());
        int acked = 0;
        if (rpc_server_ack_tick(d->rpc, &acked)) {
            LOG_I("daemon", "screen handshake finished acked=%d\n", acked);
            if (!acked && d->resume_ack_pending && d->resume_ack_retries < 3) {
                d->resume_ack_retries++;
                LOG_I("daemon", "resume ack timeout, retry %d\n",
                      d->resume_ack_retries);
                rpc_server_request_ack(d->rpc, "power.suspend_resume", "{}",
                                       2000);
            } else if (acked) {
                d->resume_ack_pending = 0;
                d->resume_ack_retries = 0;
            } else if (d->resume_ack_pending) {
                if (d->rpc->pm_resume_timeout)
                    d->rpc->pm_resume_timeout(d->rpc->pm_ctx);
                d->resume_ack_pending = 0;
                d->resume_ack_retries = 0;
            }
        }
        char ready[512];
        int ready_side = 0;
        while (artwork_take_ready(ready, sizeof(ready), &ready_side)) {
            char data[700];
            JsonWriter w;
            json_init(&w, data, sizeof(data));
            json_obj_open(&w, NULL);
            json_str(&w, "path", ready);
            json_int(&w, "side", ready_side);
            json_obj_close(&w);
            const char *doc = json_done(&w);
            if (doc) rpc_server_emit(d->rpc, "artwork.ready", doc);
        }
        daemon_hw_poll(d);
    }
    if (d->power && !opt_state_is_resetting() && power_fade_active(d->power))
        power_tick(d->power, daemon_boot_ms());
    if (now - d->last_second_ms >= 1000) {
        d->last_second_ms = now;
        /* A card inserted after boot is mounted by this poll; a deferred
         * session restore waits for the library to be usable (P1-07). */
        if (!library_scanning() && (storage_auto_mount_apply() == 1 ||
                                    library_take_root_returned()))
            library_rescan();
        /* ums-guard restores the gadget unless the UMS screen keeps the
         * heartbeat alive (fix review: it used to be a one-shot). */
        if (storage_ums_active()) storage_ums_tick();
        usbdac_handover_reap();
        daemon_library_poll(d);
        if (!opt_state_is_resetting()) {
            session_restore_poll(&d->core);
            session_tick(&d->core);
            volume_state_tick();
            audio_settings_tick();
            dsp_supervisor_tick();
        }
        daemon_refresh_tap_flags(d);
        if (d->power) {
            PowerBattery b;
            if (power_battery_read(d->power, &b) == 0 &&
                (b.capacity != d->last_batt_pct ||
                 b.charging != d->last_batt_chg)) {
                d->last_batt_pct = b.capacity;
                d->last_batt_chg = b.charging;
                char data[128];
                snprintf(data, sizeof(data),
                         "{\"capacity\":%d,\"charging\":%d,\"voltage_mv\":%d}",
                         b.capacity, b.charging,
                         b.voltage_uv > 0 ? b.voltage_uv / 1000 : -1);
                rpc_server_emit(d->rpc, "power.battery", data);
            }
        }
        /* Re-read power.conf so `power.set` takes effect immediately. */
        if (d->power) {
            char pcpath[320];
            snprintf(pcpath, sizeof(pcpath), "%s/power.conf", music_config_dir());
            struct stat st;
            if (stat(pcpath, &st) == 0 && (uint32_t)st.st_mtime != d->pcfg_mtime) {
                d->pcfg_mtime = (uint32_t)st.st_mtime;
                PowerConfig next;
                if (power_config_load(pcpath, &next) == 0) {
                    next.idle_scale = d->idle_scale;
                    d->pcfg = next;
                    power_set_config(d->power, &next);
                }
            }
            power_note_mode(d->power, audio_external_output_active()
                                        ? POWER_MODE_USBDAC
                                        : POWER_MODE_LOCAL);
        }
    }
}
