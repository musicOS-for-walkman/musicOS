/* musicos_shell_ui_main.c - the shell's full-UI entry (ADR-0098 Phase 2b).
 *
 *   musicos-shell-ui [--socket PATH] [--font CHAIN] [--frames N]
 *                    [--state NAME] [--dump PATH | --dump-gpu PATH]
 *
 * The pages are the real player pages; this entry wires them to the control
 * plane: libmusicos_frontend talks to musicosd (AF_UNIX) or to the in-process
 * daemon (MUSICOS_INPROC), and typed SDK events drive the same hooks.
 * `--state`/`--dump[-gpu]` render one deterministic frame (app/shell_dump.h).
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <poll.h>
#include <pthread.h>
#include <unistd.h>

#include "lvgl/lvgl.h"

#include "frontends/lvgl/app/app_peripherals.h"
#include "frontends/lvgl/app/app_runtime.h"
#include "frontends/lvgl/eq/eq_frontend.h"
#include "frontends/lvgl/app/shell_restore.h"
#include "shared/wire/json.h"
#include "frontends/lvgl/ui/ui_effects.h"
#include "frontends/lvgl/ui/ui_audio.h"
#include "frontends/lvgl/ui/ui_art.h"
#include "frontends/lvgl/ui/ui_sortname.h"
#include "frontends/lvgl/app/display_lvgl.h"
#include "musicos_platform/log.h"
#include "musicos_platform/present.h"
#include "shared/device_identity.h"
#include "shared/display_config.h"
#include "shared/i18n.h"
#include "shared/log.h"
#include "shared/pathcfg.h"
#include "frontends/lvgl/app/indev_lvgl.h"
#include "frontends/lvgl/ui/ui.h"
#include "frontends/lvgl/ui/device_warn_ui.h"
#include "frontends/lvgl/ui/ui_scale.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/gpu_home.h"
#include "frontends/lvgl/app/debug_state.h"
#include "frontends/lvgl/app/shell_dump.h"
#ifdef MUSICOS_INPROC
#include "platform/inproc/shell_inproc.h"
#endif
#include "frontends/lvgl/app/shell_ui_events.h"
#ifdef MUSICOS_WASM
#include <emscripten.h>
#endif

int present_init(int w, int h);
void present_close(void);
void display_create(int use_egl);
lv_display_t *display_lv(void);

/* Set while the daemon has the panel off: a touch then only wakes it. */
/* Battery: the daemon owns the gauge; keep the last value for the status bar. */
static int g_quit;
static uint32_t g_restart_deadline_ms;
static uint32_t g_frames;
static uint32_t g_iter_wait;
static uint32_t g_applied_ms;
static uint32_t g_next_try;
static uint32_t g_next_batt;
static int g_track_seeded;
#ifdef MUSICOS_INPROC
static ShellInproc *g_rt;
#endif

static void on_platform_log(const char *tag, const char *msg, void *ctx) {
    (void)ctx;
    LOG_I(tag, "%s", msg);
}

static uint32_t tick_cb(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000u + ts.tv_nsec / 1000000u);
}

/* Absolute CLOCK_MONOTONIC ms: matches gpu_home.c's mono_ms() and
 * lv_tick_get() so player_ui_gpu_pause() deadlines and part intervals stay in
 * the same clock domain. */
static double mono_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

/* One UI frame, shared by the desktop loop and the browser's rAF loop. */
static void shell_iteration(void) {
#ifdef MUSICOS_INPROC
    shell_inproc_poll(g_rt);
#endif
    /* Non-blocking transport tick: blocking here delays the touch read timer
     * that lv_timer_handler() runs right after.  Sleep is paced by the loop. */
    (void)mf_tick(g_mf);
    ui_art_pump();
    if (shell_restore_take_resync() || shell_media_resyncing()) {
        shell_media_resync(g_mf, &g_ui, &g_screen_off);
        /* A mem resume can drop power.wake/suspend_resume across the
         * reconnect/gap.  The snapshot above is authoritative: if it says
         * the panel is on, rebuild the dead EGL context once and release
         * the GPU-poll gate instead of leaving it stuck forever. */
        if (!shell_media_resyncing() && shell_restore_mem_resume_wait() &&
            !g_screen_off) (void)shell_restore_presenter_rebuild();
    }
#ifndef MUSICOS_INPROC
    /* Daemon restart: re-handshake and re-seed the mirror.  Without this
     * the shell kept a dead fd and every RPC failed until the launcher
     * restarted it (2026-12-03 split review P0-05). */
    if (mf_sync_state(g_mf) == MF_SYNC_OFFLINE) {
        uint32_t nowt = tick_cb();
        if (nowt >= g_next_try) {
            g_next_try = nowt + 1000;
            (void)shell_try_reconnect(g_mf, &g_ui, &g_screen_off);
        }
    }
#endif
    /* Cold boot: the session is restored before the shell's library cache
     * is full, so apply_track() bailed out and the home page had no title
     * or cover until the user touched something.  Re-apply once the cache
     * has rows. */
    if (!g_track_seeded && ui_lib_count() > 0) {
        g_track_seeded = 1;
        if (mf_view(g_mf)->playback.song >= 0) player_ui_refresh_track(&g_ui);
    }
#ifndef MUSICOS_WASM
    /* Theme/font switches request a shell restart so LVGL recreates all faces
     * and styled widgets cleanly.  Wait briefly so the confirmation toast is
     * visible, then exit 0 for musicos-launcher to respawn us without touching
     * musicosd playback. */
    if (ui_app_restart_requested()) {
        uint32_t nowt = tick_cb();
        if (!g_restart_deadline_ms) g_restart_deadline_ms = nowt + 250u;
        else if ((int32_t)(nowt - g_restart_deadline_ms) >= 0) g_quit = 1;
    }
#endif
    indev_lvgl_poll_keys();
    g_iter_wait = lv_timer_handler();
    if (!shell_restore_mem_resume_wait())
        player_ui_gpu_poll(&g_ui, mono_now_ms());
    /* While a GPU scene owns the surface LVGL must not rasterise at all: its
     * invalidation storm during drags/scrolls would burn the CPU for pixels
     * that flush_cb() immediately discards.  Park the refresh timer (home runs
     * for minutes and updates layout/snapshots itself); unpark immediately when
     * the scene hands the surface back. */
    uint32_t want_ms = display_gpu_render()
                           ? (gpu_home_active() ? 3600000u : 1000u)
                           : (uint32_t)player_ui_target_refresh_ms(&g_ui);
    if (want_ms != g_applied_ms) {
        lv_timer_t *rt = lv_display_get_refr_timer(display_lv());
        if (rt) lv_timer_set_period(rt, (int32_t)want_ms);
        g_applied_ms = want_ms;
    }
    uint32_t t = tick_cb();
    if (t >= g_next_batt) {
        g_next_batt = t + 5000;
        shell_battery_update();
    }
}

#ifdef MUSICOS_WASM
static void wasm_shell_tick(void) {
    if (indev_lvgl_should_quit() || g_quit) {
        emscripten_cancel_main_loop();
        return;
    }
    shell_iteration();
}
#endif

int main(int argc, char **argv) {
    const char *sock = NULL;
    const char *font = NULL;
    const char *lang_arg = NULL;
    const char *dump_path = NULL;
    const char *dump_gpu_path = NULL;
    uint32_t frames = 0;
    DebugState dbg;
    debug_state_reset(&dbg);
    mp_set_log_fn(on_platform_log, NULL);
    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i];
        int needs_value = !strcmp(arg, "--socket") || !strcmp(arg, "--font") ||
                          !strcmp(arg, "--lang") ||
                          !strcmp(arg, "--frames") || !strcmp(arg, "--dump") ||
                          !strcmp(arg, "--dump-gpu") || !strcmp(arg, "--state");
        if (needs_value && i + 1 >= argc) {
            fprintf(stderr, "musicos-shell: %s needs a value\n", arg);
            return 2;
        }
        if (!strcmp(arg, "--socket")) sock = argv[++i];
        else if (!strcmp(arg, "--font")) font = argv[++i];
        else if (!strcmp(arg, "--lang")) lang_arg = argv[++i];
        else if (!strcmp(arg, "--frames")) frames = (uint32_t)atoi(argv[++i]);
        else if (!strcmp(arg, "--dump")) dump_path = argv[++i];
        else if (!strcmp(arg, "--dump-gpu")) dump_gpu_path = argv[++i];
        else if (!strcmp(arg, "--state")) debug_state_parse(argv[++i], &dbg);
        else if (!strcmp(arg, "--help") || !strcmp(arg, "-h")) {
            printf("usage: musicos-shell-ui [--socket PATH] [--font CHAIN] "
                   "[--lang zh_CN|en_US] [--frames N] [--dump[-gpu] PATH] [--state NAME]\n");
            return 0;
        } else {
            fprintf(stderr, "musicos-shell: unknown argument '%s'\n", arg);
            return 2;
        }
    }
    /* S90player passes this path to the in-process player; the launcher does
     * not, so probe the same copy rather than falling back to a Latin-only
     * builtin font (Chinese rendered as tofu). */
    if (!font) {
        /* Only the data-dir copy: mmapping the vfat copy would block the UMS
         * writable unmount (ADR-0097).  S91musicos-ui does the copy. */
        static const char *const candidates[] = { "/opt3/musicOS/data/font.otf",
                                                  NULL };
        for (int i = 0; candidates[i]; i++) {
            if (access(candidates[i], R_OK) == 0) {
                font = candidates[i];
                break;
            }
        }
    }
    /* No data-dir copy: use the player's fallback chain so CJK still renders. */
    if (!font) font = ui_find_font(NULL);

    MfConfig mcfg;
    memset(&mcfg, 0, sizeof(mcfg));
    mcfg.client_name = "musicos-shell-ui";
    mcfg.role = MF_ROLE_PRIMARY;
    mcfg.on_event = on_mf_event;
#ifdef MUSICOS_INPROC
    (void)sock;
    g_rt = shell_inproc_start(&mcfg.transport);
    if (!g_rt) {
        fprintf(stderr, "musicos-shell: in-process runtime failed\n");
        return 1;
    }
    mcfg.auto_reconnect = false;
#else
    char def[256];
    if (!sock) {
        mf_default_sock_path(def, sizeof(def));
        sock = def;
    }
    mcfg.transport = mf_transport_unix_wait(sock, 15000);
    mcfg.auto_reconnect = true;
#endif
    MfErrorInfo merr;
    g_mf = mcfg.transport.ctx ? mf_open(&mcfg, &merr) : NULL;
    if (!g_mf) {
        fprintf(stderr, "musicos-shell: frontend SDK: %s (%s)\n",
                mf_error_name(merr.code), merr.message);
#ifdef MUSICOS_INPROC
        shell_inproc_stop(g_rt);
        g_rt = NULL;
#endif
        return 1;
    }

    if (present_init(UI_SCREEN_W, UI_SCREEN_H) != 0) {
        fprintf(stderr, "musicos-shell: present_init failed\n");
        mf_close(g_mf);
#ifdef MUSICOS_INPROC
        shell_inproc_stop(g_rt);
        g_rt = NULL;
#endif
        return 1;
    }
    {
        /* Widgets copy their colours when they are created, so the saved theme
         * and accent have to be active before the first one. */
        char theme_path[320];
        snprintf(theme_path, sizeof(theme_path), "%s/theme.conf",
                 music_config_dir());
        (void)ui_theme_load(theme_path);
    }
    lv_init();
    lv_tick_set_cb(tick_cb);
    display_create(1);

    /* Bind the projection layer before player_ui_init(): its core_boot() and
     * ui_lib_init() calls land in the mirror instead of a local database. */
    ui_runtime_bind(g_mf);
    ui_lib_bind(g_mf);
    ui_audio_bind(g_mf);
    {
        const MfView *v = mf_view(g_mf);
        const char *cfg_locale = (v && v->region.present && v->region.locale[0])
                                     ? v->region.locale : NULL;
        i18n_init_from_env(lang_arg, cfg_locale);
        const char *env_lang = getenv("MUSICOS_LANG");
        const char *sort_locale = (lang_arg && lang_arg[0]) ? lang_arg
                                : (env_lang && env_lang[0]) ? env_lang
                                : (cfg_locale ? cfg_locale
                                              : i18n_lang_code(i18n_lang()));
        ui_name_set_locale(sort_locale);
    }
    if (player_ui_init(&g_ui, font) != 0) {
        fprintf(stderr, "musicos-shell: player_ui_init failed\n");
        mf_close(g_mf);
#ifdef MUSICOS_INPROC
        shell_inproc_stop(g_rt);
        g_rt = NULL;
#endif
        return 1;
    }
    /* ADR-0100 Phase 3a: migrated pages read the committed view through
     * ui_view(); the in-process core stays behind this pointer only. */
    g_ui.mf = g_mf;
    ui_art_bind(g_mf);
    ui_effects_bind(g_mf);
    /* Hardware acceleration: the same display.conf the in-process player
     * reads.  Without this the shell's display_cfg stayed zeroed, so every GPU
     * scene was disabled ("GPU 加速不生效"). */
    {
        DisplayConfig dcfg;
        display_config_defaults(&dcfg);
        const MfView *v = mf_view(g_mf);
        if (v && v->display.present) {
            dcfg.hw_accel = v->display.config.hw_accel;
            dcfg.home = v->display.config.home;
            dcfg.browser = v->display.config.browser;
            dcfg.playlist = v->display.config.playlist;
            dcfg.settings = v->display.config.settings;
            dcfg.visualizer = v->display.config.visualizer;
        }
        if (dump_gpu_path) {
            /* --dump-gpu measures the GL path, so a persisted switch-off must
             * not silently disable the scene being captured (same rule as the
             * in-process player). */
            dcfg.hw_accel = 1;
            dcfg.home = dcfg.browser = dcfg.playlist = 1;
            dcfg.settings = dcfg.visualizer = 1;
        }
        display_config_clamp(&dcfg);
        player_ui_set_display_config(&g_ui, &dcfg);
        g_ui.display_save = shell_display_save;
        g_ui.battery_read = shell_battery_read;
        shell_battery_update();
        LOG_I("display", "gpu surface=%d\n", present_gpu_available());
    }
    if (ui_lib_init(NULL) <= 0) {
        /* The daemon may still be loading the library at boot; retry below so
         * the first screen gets the restored track instead of a bare page. */
    }
    player_ui_set_power_config_hooks(&g_ui, shell_power_cfg_get,
                                     shell_power_cfg_set, NULL);
    g_ui.power_on_shutdown = shell_power_shutdown;
    g_ui.power_on_cancel = shell_power_cancel;
    g_ui.power_ctx = NULL;
    ui_eq_bind(g_mf);
#ifdef MUSICOS_HOST
    if (indev_lvgl_init(display_lv()) == 0) {
        indev_lvgl_set_key_cb(on_key, &g_ui);
        indev_lvgl_set_activity_cb(on_activity, &g_ui);
        indev_lvgl_set_hold_cb(on_hold, &g_ui);
        indev_lvgl_set_long_key_cb(on_long_key, &g_ui);
    }
#else
    (void)on_key;
    if (indev_lvgl_init(display_lv()) != 0) {
        fprintf(stderr, "musicos-shell: no touch device\n");
    } else {
        indev_lvgl_set_activity_cb(on_activity, &g_ui);
        indev_lvgl_set_hold_cb(on_hold, &g_ui);
        indev_lvgl_set_long_key_cb(on_long_key, &g_ui);
    }
#endif

    /* All LVGL pages and projections are live now: enable events, then apply
     * anything the handshake delivered while the event callback was gated. */
    g_ui_ready = 1;
    (void)ui_lib_reload();
    player_ui_sync_view(&g_ui);
    shell_sync_screen_from_snapshot(g_mf, &g_ui, &g_screen_off);
    sync_key_capture();
    shell_battery_update();
    shell_region_apply();
    periph_shell_prefs_register(&g_ui);
    {
        const MfView *v = mf_view(g_mf);
        if (v) {
            player_ui_set_bt_indicator(&g_ui, v->bt.powered ? 1 : 0,
                                       v->bt.source_connected ? 1 : 0);
            player_ui_set_wifi_indicator(&g_ui, v->wifi.powered ? 1 : 0,
                                         v->wifi.connected ? 1 : 0,
                                         v->wifi.rssi);
            player_ui_set_airplay_indicator(&g_ui, v->airplay.connected ? 1 : 0);
            shell_sync_bt_addon_modal(&v->bt);
            shell_sync_dsp_addon_modal(mf_dsp_view(g_mf));
        }
        const MfHelloInfo *hi = mf_hello_info(g_mf);
        if (hi && (hi->capabilities & MF_CAP_DSP))
            (void)mf_dsp_refresh(g_mf);
    }

    if (!dump_path && !dump_gpu_path &&
        access(DEVICE_WARN_STAMP_PATH, F_OK) != 0) {
        DeviceIdentityCheck chk;
        device_identity_check(&chk);
        if (chk.mismatch) {
            LOG_I("device", "NVP hardware (%s) disagrees with image (%s)\n",
                  chk.hw_label, chk.image_label);
            device_warn_ui_show(&g_ui, chk.hw_label, chk.image_label, 1);
        }
    }

    /* Frame dump for the shell's own regression gate and for dump-regress.py:
     * same states, same bytes, so the whole 67-state + 7-GPU-scene matrix can
     * be recorded from the split shell instead of the in-process player. */
    if (dump_path || dump_gpu_path) {
        int rc = shell_dump_frame(&g_ui, g_mf,
                                  dump_gpu_path ? dump_gpu_path : dump_path,
                                  &dbg, dump_gpu_path != NULL);
        indev_lvgl_close();
        mf_close(g_mf);
#ifdef MUSICOS_INPROC
        shell_inproc_stop(g_rt);
        g_rt = NULL;
#endif
        present_close();
        return rc;
    }

    /* Same pacing the in-process player installs: the touch panel reports at
     * ~60 Hz, and LVGL's default 30 ms read period halves that (a big part of
     * the "触摸很迟钝" feel).  The refresh timer follows the page's target. */
    {
        lv_timer_t *refr = lv_display_get_refr_timer(display_lv());
        int refr_ms = player_ui_target_refresh_ms(&g_ui);
        if (refr) lv_timer_set_period(refr, refr_ms);
        g_applied_ms = (uint32_t)refr_ms;
        LOG_I("display", "refresh=%dms gpu_surface=%d\n", refr_ms,
              present_gpu_available());
        for (lv_indev_t *i = lv_indev_get_next(NULL); i; i = lv_indev_get_next(i)) {
            lv_timer_t *rd = lv_indev_get_read_timer(i);
            if (rd) lv_timer_set_period(rd, 16);
        }
    }

#ifdef MUSICOS_WASM
    (void)frames;
    emscripten_set_main_loop(wasm_shell_tick, 0, 1);
    return 0;
#else
    for (g_frames = 0; frames == 0 || g_frames < frames; g_frames++) {
        if (indev_lvgl_should_quit() || g_quit) break;
        shell_iteration();
        if (frames) {
            usleep(1000);
            continue;
        }
        /* Event-driven wait: sleep on the control socket and the touch device
         * instead of spinning at 250 Hz.  `wait` comes from LVGL's own timer
         * accounting, capped so input stays responsive while the panel is on
         * and the device idles properly while it is off. */
        uint32_t wait = g_iter_wait;
        int fds[3];
        int nfds = 0;
        int mfd = mf_poll_fd(g_mf);
        int tfd = indev_lvgl_fd();
        int kfd = indev_lvgl_key_fd();
        if (mfd >= 0) fds[nfds++] = mfd;
        if (tfd >= 0 && nfds < 3) fds[nfds++] = tfd;
        if (kfd >= 0 && nfds < 3) fds[nfds++] = kfd;
        /* Active GPU scenes pace themselves at 60 Hz with 3 ms wake granularity
         * (gpu_home_frame() deadline pacing); settled GPU scenes idle at 50 ms. */
        uint32_t cap;
        if (g_screen_off) {
            cap = 1000u;
        } else {
            int gpu_on = player_ui_gpu_active(&g_ui);
            int idle_gpu = gpu_on && player_ui_gpu_idle(&g_ui);
            cap = idle_gpu ? 50u : (gpu_on ? 3u : 16u);
        }
        if (wait == LV_NO_TIMER_READY || wait > cap) wait = cap;
        if (wait < 1) wait = 1;
        if (nfds > 0) {
            struct pollfd pf[3];
            for (int i = 0; i < nfds; i++) {
                pf[i].fd = fds[i];
                pf[i].events = POLLIN;
                pf[i].revents = 0;
            }
            poll(pf, (nfds_t)nfds, (int)wait);
        } else {
#if defined(MUSICOS_HOST) && !defined(MUSICOS_WASM)
            indev_lvgl_idle((int)wait);
#else
            struct timespec ts = { 0, (long)wait * 1000000L };
            nanosleep(&ts, NULL);
#endif
        }
    }

    printf("shell-ui: rendered %u frame(s), song=%d vol=%d playing=%d\n",
           g_frames, mf_view(g_mf)->playback.song, mf_view(g_mf)->volume.value,
           mf_view(g_mf)->playback.playing);
    fflush(stdout);
    indev_lvgl_close();
    mf_close(g_mf);
#ifdef MUSICOS_INPROC
    shell_inproc_stop(g_rt);
    g_rt = NULL;
#endif
    present_close();
    return 0;
#endif
}
