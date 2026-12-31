/* core/daemon.c - the headless player daemon (see core/daemon.h).
 *
 * Ownership: the daemon is the only writer of `PlayerCore`.  It installs the
 * core hooks (so every state change becomes an event), pumps the audio tap
 * into SHM for visualizers, and runs the periodic work the old in-process app
 * loop used to do in its 1 s / 10 Hz timers (library poll, session tick).
 *
 * Device-only policy (power, backends' polls) is wired here behind
 * `#ifndef MUSICOS_HOST` in the next stage; the desktop build runs the same
 * control plane against the sim backends.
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
#include "daemon/dsp/dsp.h"
#include "daemon/bt/backend.h"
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

int artwork_take_ready(char *out, size_t cap, int *side);
void artwork_shutdown(void);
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

/* ---- clocks ---------------------------------------------------------- */

/* CLOCK_BOOTTIME includes suspend time and CLOCK_MONOTONIC does not, so a jump
 * in the difference means the device just resumed from mem.  daemon_power.c
 * gets the boots clock through daemon_internal.h. */
uint64_t daemon_boot_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_BOOTTIME, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

/* Wall clock minus monotonic in ms.  Signed on purpose: the two clocks are
 * read in separate calls, so the naive difference can be negative by a few
 * microseconds and an unsigned value underflowed into a resume loop
 * (2026-12-04).  The absolute value (~1.8e12 ms) only moves when the wall
 * clock is stepped, which is exactly a mem resume (or a manual date change). */
int64_t daemon_wall_minus_mono_ms(void) {
    struct timespec rt, mo;
    if (clock_gettime(CLOCK_REALTIME, &rt) != 0) return 0;
    if (clock_gettime(CLOCK_MONOTONIC, &mo) != 0) return 0;
    int64_t r = (int64_t)rt.tv_sec * 1000 + rt.tv_nsec / 1000000;
    int64_t m = (int64_t)mo.tv_sec * 1000 + mo.tv_nsec / 1000000;
    return r - m;
}


/* ---- core hooks ------------------------------------------------------ */

static void daemon_changed(void *ctx, unsigned dirty) {
    MusicosDaemon *d = ctx;
    rpc_server_notify_dirty(d->rpc, dirty);
}

static void daemon_core_toast(void *ctx, const char *text) {
    MusicosDaemon *d = ctx;
    daemon_toast(d, text);
}

/* ---- tap publishing -------------------------------------------------- */

/* The audio writer hands us every chunk it is about to play (see
 * audio_tap_set_sink), so the SHM ring follows the stream without the gaps a
 * 10 Hz poll of the last-window API would leave. */
static void daemon_tap_sink(void *ctx, const int16_t *pcm, int frames, int rate) {
    MusicosDaemon *d = ctx;
    if (!d->tap || frames <= 0) return;
    unsigned sources = 1u;
    if (audio_external_output_active()) sources |= 2u;
    if (audio_mix_active()) sources |= 4u;
    tap_shm_publish(d->tap, pcm, frames, rate > 0 ? rate : 44100, sources);
}

static void daemon_mix_tap_sink(void *ctx, const int32_t *pcm, size_t frames,
                                int channels, int rate, int clipped) {
    MusicosDaemon *d = ctx;
    if (!d || !d->tap || !pcm || frames == 0 || channels <= 0) return;
    unsigned sources = 4u;
    if (audio_active()) sources |= 1u;
    if (audio_external_output_active()) sources |= 2u;
    int16_t scratch[1024 * 2];
    size_t off = 0;
    while (off < frames) {
        size_t n = frames - off;
        if (n > 1024) n = 1024;
        for (size_t i = 0; i < n; i++) {
            int32_t l = pcm[(off + i) * (size_t)channels];
            int32_t r = channels > 1 ? pcm[(off + i) * (size_t)channels + 1] : l;
            scratch[i * 2 + 0] = (int16_t)(l >> 16);
            scratch[i * 2 + 1] = (int16_t)(r >> 16);
        }
        tap_shm_publish(d->tap, scratch, (int)n, rate > 0 ? rate : 48000,
                        sources);
        off += n;
    }
    if (clipped) tap_shm_note_clip(d->tap);
}

/* Once a second, refresh the flags even while silent (no frames to carry
 * them), so a frontend can tell "idle" from "playing". */
void daemon_refresh_tap_flags(MusicosDaemon *d) {
    if (!d->tap) return;
    unsigned sources = 0;
    if (audio_active()) sources |= 1u;
    if (audio_external_output_active()) sources |= 2u;
    if (audio_mix_active()) sources |= 4u;
    tap_shm_publish(d->tap, NULL, 0, 0, sources);
}

/* ---- library poll (was ui_playback.c:library_poll) ------------------- */

void daemon_library_poll(MusicosDaemon *d) {
    PlayerCore *core = &d->core;
    int scanning = library_scanning();
    if (scanning) core_note_scanning(core, 1);
    int n = library_visible_count();
    if (n != core_library_count(core)) {
        core_note_library_count(core, n);
        if (n > 0) core_select_first_if_idle(core);
        else core_clear_track(core);
    }
    /* A finished scan means the snapshot is behind SQLite: reload once and
     * rebuild the queue, exactly like the shell used to do before the split. */
    int scan_finished = library_take_scan_finished();
    if (scan_finished || (core_scanning_since_boot(core) && !scanning)) {
        char cur[512];
        cur[0] = 0;
        const LibraryTrack *t = core->playback.song >= 0
                                    ? library_get(core->playback.song) : NULL;
        if (t) snprintf(cur, sizeof(cur), "%s", t->path);
        if (library_reload() < 0) {
            /* Do not publish a queue built on the old snapshot: keep the
             * scanning flag set and retry on the next tick (spec V01). */
            LOG_I("daemon", "library reload after scan failed; retrying\n");
            return;
        }
        library_finalize_scan();
        core_rebind_track_path(core, cur);
        core_queue_reset(core);
        core_note_scanning(core, 0);
        rpc_server_notify_dirty(d->rpc, CORE_DIRTY_QUEUE | CORE_DIRTY_STATUS);
    }
    /* Push live scan progress and post-scan generation edges so frontends show
     * done/total while scanning and immediately resync once SQLite reloads. */
    int cur_scanning = library_scanning();
    int scan_done = 0, scan_total = 0;
    library_scan_progress(&scan_done, &scan_total);
    unsigned cur_gen = library_generation();
    if (d->rpc &&
        (cur_scanning != d->last_scanning ||
         scan_done != d->last_scan_done ||
         scan_total != d->last_scan_total ||
         cur_gen != d->last_lib_gen)) {
        d->last_scanning = cur_scanning;
        d->last_scan_done = scan_done;
        d->last_scan_total = scan_total;
        d->last_lib_gen = cur_gen;
        char doc[192];
        snprintf(doc, sizeof(doc),
                 "{\"tracks\":%d,\"visible\":%d,\"scanning\":%d,"
                 "\"scan_done\":%d,\"scan_total\":%d,\"generation\":%u}",
                 library_count(), library_visible_count(), cur_scanning ? 1 : 0,
                 scan_done, scan_total, cur_gen);
        rpc_server_emit(d->rpc, "library.changed", doc);
    }
}

/* ---- hardware poll (was app.c's headphone_poll/bt_output_poll) -------
 * The daemon owns the codec and the BlueALSA transport, so the jack and the
 * BT route are watched here; the frontend only renders the state. */
void daemon_hw_poll(MusicosDaemon *d) {
    PlayerCore *core = &d->core;
    uint32_t now = core_now_ms();

    if (now >= d->next_loudness_ms) {
        d->next_loudness_ms = now + 1000;
        audio_request_next_loudness();
    }
    if (now >= d->next_jack_ms) {
        d->next_jack_ms = now + 250;
        int raw = jack_raw_read();
        if (raw < 0) {
            d->last_jack_raw = -2;
            d->last_jack_route = -2;
        } else {
            int route = jack_route_read();
            if (route >= 0 && (raw != d->last_jack_raw ||
                               route != d->last_jack_route)) {
                d->last_jack_raw = raw;
                d->last_jack_route = route;
                /* Switch the amplifier before the next audio buffer so a
                 * balanced plug is not left single-ended. */
                audio_refresh_output();
                core_set_headphone(core, route == JACK_ROUTE_NONE
                                             ? JACK_STATE_UNPLUGGED
                                             : JACK_STATE_PLUGGED);
            }
        }
    }

    if (now >= d->next_bt_ms) {
        d->next_bt_ms = now + 2000;
        BtSnapshot s;
        bt_backend_snapshot(&s);
        if (s.state != BT_STATE_OFF && !s.discovering)
            bt_backend_request_refresh();
        /* Only a real A2DP *source* transport may take over local playback; a
         * phone connected as a sink peer must not switch the output PCM. */
        BtSinkStatus sink;
        btsink_backend_get_status(&sink);
        int sink_mode = sink.state == BT_SINK_STREAMING ||
                        sink.state == BT_SINK_CONNECTING;
        if (s.source_connected && !d->bt_source_connected)
            core_note_bt_connected(core);
        d->bt_source_connected = s.source_connected;
        const char *route = (s.source_connected && s.source_addr[0])
                                ? s.source_addr : NULL;
        if (!sink_mode) {
            core_set_bt_output(core, route, s.sample_rate);
            if (route && s.volume_valid) core_sync_bt_volume(core, s.volume);
        }
    }
}

/* ---- lifecycle ------------------------------------------------------- */

static void daemon_default_socket(char *out, size_t cap) {
    const char *env = getenv("MUSICOS_SOCK");
    if (env && *env) {
        snprintf(out, cap, "%s", env);
        return;
    }
#if defined(MUSICOS_DEVICE)
    snprintf(out, cap, "/run/musicos/core.sock");
#else
    const char *run = getenv("XDG_RUNTIME_DIR");
    if (run && *run) snprintf(out, cap, "%s/musicos.sock", run);
    else snprintf(out, cap, "/tmp/musicos-%u.sock", (unsigned)getuid());
#endif
}

MusicosDaemon *daemon_start(const DaemonOptions *opt) {
    MusicosDaemon *d = calloc(1, sizeof(*d));
    if (!d) return NULL;
    d->bt_indicator_on = -1;
    d->bt_indicator_active = -1;
    d->bt_indicator_state = -1;
    d->wifi_ind_state = -1;
    d->wifi_ind_powered = -1;
    d->wifi_ind_connected = -1;
    d->wifi_ind_ssh = -1;
    DaemonOptions def = { 0 };
    if (!opt) opt = &def;

    player_core_init(&d->core);
    core_settings_register_defaults(&d->core);
    rpc_region_init();
    const PlayerCoreHooks hooks = {
        .changed = daemon_changed,
        .toast = daemon_core_toast,
        .ctx = d,
    };
    core_set_hooks(&d->core, &hooks);

    /* A previous instance may have died with UMS active, leaving /contents or
     * /data detached; recover before library_init() snapshots the roots.  The
     * auto-mount attempt follows the legacy order (2026-12-03 review P1-07). */
    storage_ums_recover();
    (void)storage_auto_mount_apply();
    library_init(music_db_path());
#ifdef __EMSCRIPTEN__
    /* Browser MEMFS starts with a fresh empty DB on every load while
     * /contents/Music already holds the preloaded demo library; index it
     * synchronously before the initial snapshot so tracks appear immediately. */
    if (library_count() == 0 && library_rescan_sync() == 0) {
        (void)library_take_scan_finished();
        (void)library_reload();
        library_finalize_scan();
    }
#endif
    int saved = volume_state_load();
    core_boot(&d->core, saved >= 0 ? saved : VOLUME_STATE_DEFAULT);
    core_queue_reset(&d->core);
    /* Restore first: core_select_first_if_idle() ends in core_select_index(),
     * which saves the session, so calling it first would overwrite the user's
     * saved track before session_restore() ever reads it. */
    int restored = opt->no_session ? 0 : session_restore(&d->core);
    if (restored == 0) core_select_first_if_idle(&d->core);

    if (opt->socket_path) snprintf(d->sock_path, sizeof(d->sock_path), "%s",
                                   opt->socket_path);
    else daemon_default_socket(d->sock_path, sizeof(d->sock_path));

#ifdef MUSICOS_WASM
    d->inproc = 1;              /* the browser has no AF_UNIX transport */
#else
    d->inproc = opt->inproc != 0;
#endif
    if (d->inproc) {
        d->rpc = rpc_server_create(&d->core);
        if (d->rpc) d->ip = rpc_server_open_inproc(d->rpc);
        if (!d->rpc || !d->ip) {
            LOG_I("daemon", "cannot open in-process control channel\n");
            if (d->rpc) rpc_server_close(d->rpc);
            free(d);
            return NULL;
        }
        snprintf(d->sock_path, sizeof(d->sock_path), "%s", "(in-process)");
    } else {
#ifndef MUSICOS_WASM
        d->rpc = rpc_server_open(&d->core, d->sock_path);
        if (!d->rpc) {
            LOG_I("daemon", "cannot open control socket %s\n", d->sock_path);
            free(d);
            return NULL;
        }
#else
        d->rpc = NULL;
#endif
    }
    /* The daemon owns the Bluetooth control backend now (it used to be started
     * by the in-process player): the pairing agent and AVRCP have to outlive a
     * frontend crash. */
    int bt_started = bt_backend_start() == 0;
    LOG_I("daemon", "bt backend %s\n", bt_started ? "started" : "unavailable");
    int wifi_started = wifi_backend_start() == 0;
    LOG_I("daemon", "wifi backend %s\n", wifi_started ? "started" : "unavailable");
    int ap_started = airplay_backend_start() == 0;
    LOG_I("daemon", "airplay backend %s\n", ap_started ? "started" : "unavailable");
    int web_started = web_backend_start(d->sock_path) == 0;
    LOG_I("daemon", "web backend %s\n", web_started ? "started" : "unavailable");
    /* Physical keys and the tone-RAM owner both live in the daemon now: the
     * frontend can crash and the device still responds to its buttons. */
    daemon_power_attach(d);
#if MUSICOS_DEVICE   /* the host sim backend needs no PCM handover */
    rpc_server_set_usbdac(d->rpc, &d->core, usbdac_handover_enter,
                          usbdac_handover_leave);
#endif
    int keys = keys_open();
    LOG_I("daemon", "key devices=%d\n", keys);
    audio_set_rate_cb(core_eq_service_set_rate);   /* follow the output clock family */
    core_eq_service_init();
    dsp_supervisor_start();
    /* The analyzer DB lives here; without init every lookup says 未分析. */
    loudness_init();
    loudness_set_ready_cb(audio_loudness_ready);

    /* Real PM: backlight/brightness/CPU policy/low-battery cutoff.  Without a
     * frontend the panel still dims and the device still powers off safely. */
    {
        char pcpath[320];
        snprintf(pcpath, sizeof(pcpath), "%s/power.conf", music_config_dir());
        (void)power_config_load_or_default(pcpath, &d->pcfg);
        d->pcfg.idle_scale = d->idle_scale;
        PowerHooks hooks = *daemon_power_hooks();
        hooks.ctx = d;   /* every hook reports through d->rpc */
        d->power = power_create(&d->pcfg, &hooks, power_platform_device());
        if (d->power)
            rpc_server_set_power_snapshot(d->rpc, d->power,
                                          daemon_power_write_json);
        LOG_I("daemon", "power created=%p\n", (void *)d->power);
        if (d->power) {
            char plog[320], pstate[320];
            snprintf(plog, sizeof(plog), "%s/power.log", music_config_dir());
            snprintf(pstate, sizeof(pstate), "%s/power.state",
                     music_config_dir());
            power_set_paths(d->power, plog, pstate);
            power_apply_display_config(d->power);
            /* One tick before serving: the battery poll otherwise happens on
             * the first daemon_poll(), and a frontend that connects in that
             * first 100 ms got a hello snapshot without a gauge (its status
             * bar stayed empty until the next power.battery event). */
            power_tick(d->power, daemon_boot_ms());
        }
        /* Baseline for the mem-resume check: the wall-clock offset only moves
     * across a suspend (see wall_minus_mono_ms in daemon_poll). */
    d->resume_base = daemon_wall_minus_mono_ms();
    }

    d->tap_name = opt->tap_name ? opt->tap_name : MUSICOS_TAP_NAME;
    d->tap = tap_shm_create(d->tap_name);
    daemon_scope_open(d);
    if (d->tap) {
        audio_tap_set_sink(daemon_tap_sink, d);
        mix_set_tap_sink(daemon_mix_tap_sink, d);
    }
    else LOG_I("daemon", "tap %s unavailable: %s\n", d->tap_name,
               strerror(errno));
    d->last_tick_ms = core_now_ms();
    d->last_second_ms = d->last_tick_ms;
    d->last_activity_ms = d->last_tick_ms;
    d->idle_scale = (opt->idle_scale > 0 ? opt->idle_scale : 100);
    d->last_scanning = library_scanning();
    library_scan_progress(&d->last_scan_done, &d->last_scan_total);
    d->last_lib_gen = library_generation();
    LOG_I("daemon", "started pid=%d socket=%s\n", (int)getpid(), d->sock_path);
    return d;
}


void daemon_tick_once(MusicosDaemon *d) {
    if (!d) return;
    rpc_media_async_tick(d->rpc);
    rpc_eq_async_tick(d->rpc);
#ifndef MUSICOS_WASM
    rpc_server_poll(d->rpc, 0);
#endif
    int acked = 0;
    if (rpc_server_ack_tick(d->rpc, &acked))
        LOG_I("daemon", "screen handshake finished acked=%d\n", acked);
    core_tick_audio(&d->core);
    daemon_library_poll(d);
    session_tick(&d->core);
    daemon_refresh_tap_flags(d);
}

void daemon_toast(MusicosDaemon *d, const char *text) {
    if (!d || !d->rpc || !text) return;
    char buf[512];
    JsonWriter w;
    json_init(&w, buf, sizeof(buf));
    json_obj_open(&w, NULL);
    json_str(&w, "level", "info");
    json_str(&w, "message", text);
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (doc) rpc_server_emit(d->rpc, "toast", doc);
}

PlayerCore *daemon_core(MusicosDaemon *d) { return d ? &d->core : NULL; }
RpcServer *daemon_rpc(MusicosDaemon *d) { return d ? d->rpc : NULL; }
RpcInproc *daemon_inproc_channel(MusicosDaemon *d) { return d ? d->ip : NULL; }

void daemon_stop(MusicosDaemon *d) {
    if (!d) return;
    /* Persist, then stop the engine without clearing the resume position:
     * core_stop() resets elapsed and saves again, so the old order wrote the
     * progress to zero on every clean shutdown (2026-12-03 review P1-12). */
    audio_stop();
    if (!opt_state_is_resetting()) {
        session_save(&d->core);
        volume_state_flush();
        audio_settings_flush();
    }
    core_eq_service_shutdown();
    dsp_supervisor_shutdown();
    loudness_shutdown();
    artwork_shutdown();
    keys_close();
    if (d->power) {
        power_destroy(d->power);
        d->power = NULL;
    }
    audio_tap_set_sink(NULL, NULL);
    mix_set_tap_sink(NULL, NULL);
    bt_backend_shutdown();
    web_backend_shutdown();
    airplay_backend_shutdown();
    wifi_backend_shutdown();
    daemon_scope_close(d);
    tap_shm_unlink(d->tap_name);
    if (d->ip) rpc_inproc_close(d->ip);
    d->ip = NULL;
    rpc_server_close(d->rpc);
    unlink(d->sock_path);
    tap_shm_destroy(d->tap);
    free(d);
    LOG_I("daemon", "stopped\n");
}
