/* ui_gpu_bridge.c - the GPU scene bridge (home/panel ownership, frame pump)
 *
 * Split out of ui.c (ADR-0092 D4-2).  Part of the ui module: everything here
 * is internal to the screen and shares the declarations in ui/ui_module.h.
 */
#define _GNU_SOURCE
#include "frontends/lvgl/ui/ui.h"
#include "frontends/lvgl/app/app_runtime.h"
#include "frontends/lvgl/ui/ui_internal.h"
#include "frontends/lvgl/ui/ui_module.h"
#include "musicos_platform/present.h"
#include "shared/log.h"
#include "frontends/lvgl/settings/settings.h"
#include "frontends/lvgl/browser/browser.h"
#include "frontends/lvgl/eq/eq.h"
#include "frontends/lvgl/btsink/btsink.h"
#include "frontends/lvgl/usbdac/usbdac.h"
#include "frontends/lvgl/visualizer/visualizer.h"
#include "frontends/lvgl/app/display_lvgl.h"
#include "shared/pathcfg.h"
#include "shared/platform.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"
#include "frontends/lvgl/ui/ui_shell.h"
#include "frontends/lvgl/ui/ui_transition.h"
#include "frontends/lvgl/page/volume.h"
#include "frontends/lvgl/page/playlist.h"
#include "frontends/lvgl/page/statusbar.h"
#include "frontends/lvgl/page/cover.h"
#include "frontends/lvgl/page/nowplaying.h"
#include "frontends/lvgl/page/quick.h"
#include "frontends/lvgl/page/mini.h"
#include "frontends/lvgl/page/pull.h"
#include "frontends/lvgl/page/toast.h"
#include "frontends/lvgl/ui/overlay_tex.h"
#include "frontends/lvgl/ui/gpu_browser.h"
#include "frontends/lvgl/ui/gpu_panel.h"
#include "frontends/lvgl/ui/gpu_home.h"
#include "frontends/lvgl/ui/gpu_scene.h"
#include "frontends/lvgl/page/trackinfo.h"
#include "frontends/lvgl/page/lockscreen.h"
#include "power_ui.h"
#include "frontends/lvgl/ui/web_confirm_ui.h"
#include "frontends/lvgl/page/sync_screen.h"
#include "frontends/lvgl/ui/bt_addon_ui.h"
#include "frontends/lvgl/ui/dsp_addon_ui.h"
#include "frontends/lvgl/ui/device_warn_ui.h"
#include "frontends/lvgl/ui/cover_thumbs.h"

#include <unistd.h>
#include <errno.h>
#include <sys/stat.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Set when a modal (the song-info sheet, or the BT prompt) asked for the
 * surface back: the home scene must not restart before this deadline.  Shared
 * with ui_volume_bt.c, so it is module-global and declared in ui_module.h. */
double g_home_block_until;

unsigned home_cover_version_cb(void *ctx)
{
    PlayerUI *ui = (PlayerUI *)ctx;
    return ui && ui->cover ? cover_art_version(ui->cover) : 0;
}

lv_draw_buf_t *home_cover_snapshot_cb(void *ctx, int size)
{
    PlayerUI *ui = (PlayerUI *)ctx;
    return ui && ui->cover ? cover_art_snapshot(ui->cover, size) : NULL;
}

int home_moving_cb(void *ctx)
{
    PlayerUI *ui = (PlayerUI *)ctx;
    if (!ui) return 0;
    if (ui->pull && pull_is_moving(ui->pull)) return 1;
    lv_obj_t *tiles = ui->quick ? quick_menu_tiles(ui->quick) : NULL;
    return tiles && lv_obj_is_scrolling(tiles) ? 1 : 0;
}

/* The transport progress bar and elapsed label advance while audio plays, so
 * the scene cannot settle then. */
int home_playing_cb(void *ctx)
{
    (void)ctx;
    return ui_audio_playing();
}

int home_status_scanning_cb(void *ctx)
{
    PlayerUI *ui = (PlayerUI *)ctx;
    return ui && ui->statusbar ? statusbar_scanning(ui->statusbar) : 0;
}

int home_gpu_wanted(PlayerUI *ui, double now_ms)
{
    if (!ui || !ui->home_gpu) return 0;
    if (now_ms < ui->gpu_block_until) return 0;
    if (display_is_paused()) return 0;
    if (ui->page_depth > 0) return 0;
    if (ui_transition_busy()) return 0;
    if (track_info_is_open(ui->trackinfo)) {
        g_home_block_until = now_ms + 260.0;
        return 0;
    }
    /* The Bluetooth power prompt is a modal LVGL overlay above the home
     * content.  While the GPU home scene owns the surface it draws over the
     * prompt, so the screen looks frozen and the buttons cannot be hit. */
    if (ui->bt_prompt) return 0;
    if (lockscreen_is_open(ui->lockscreen)) return 0;
    if (sync_screen_is_open(ui->sync.screen)) return 0;
    if (web_confirm_ui_is_open(ui->web_confirm)) return 0;
    if (bt_addon_ui_is_open(ui->bt_addon)) return 0;
    if (dsp_addon_ui_is_open(ui->dsp_addon)) return 0;
    if (device_warn_ui_is_open(ui)) return 0;
    if (volume_pop_is_open(ui->volume_pop)) return 0;
    if (now_ms < g_home_block_until) return 0;
    if (ui->visualizer && visualizer_ui_is_open(ui->visualizer)) return 0;
    return 1;
}

int home_gpu_start(PlayerUI *ui)
{
    GpuHomeSrc src;
    memset(&src, 0, sizeof src);
    src.statusbar = statusbar_obj(ui->statusbar);
    src.player_layer = ui->player_layer;
    src.cover = cover_art_obj(ui->cover);
    NowPlayingGpuParts parts;
    nowplaying_gpu_parts(ui->nowplaying, &parts);
    src.transport_controls = parts.controls;
    src.transport_elapsed = parts.elapsed;
    src.transport_total = parts.total;
    src.transport_format = parts.format;
    src.transport_progress = parts.progress;
    src.transport_thumb = parts.thumb;
    src.compact_album = parts.compact_album;
    src.compact_artist = parts.compact_artist;
    src.compact_format = parts.compact_format;
    src.expanded_sub = parts.expanded_sub;
    for (int i = 0; i < 2; i++) {
        NowPlayingTitle t;
        nowplaying_gpu_title(ui->nowplaying, i, &t);
        src.title[i].view = t.view;
        src.title[i].strip = t.strip;
        src.title[i].label = t.label;
        src.title[i].dup = t.dup;
        src.title[i].mask_left = t.mask_left;
        src.title[i].mask_right = t.mask_right;
    }
    src.quick_layer = quick_menu_layer(ui->quick);
    src.quick_grip = quick_menu_grip(ui->quick);
    src.quick_word = quick_menu_word(ui->quick);
    src.quick_tiles = quick_menu_tiles(ui->quick);
    src.tile_count = quick_menu_tile_count(ui->quick);
    if (src.tile_count > QUICK_TILE_SLOTS) src.tile_count = QUICK_TILE_SLOTS;
    for (int i = 0; i < src.tile_count; i++)
        src.quick_tile[i] = quick_menu_tile(ui->quick, i);
    src.mini = mini_player_obj(ui->mini);
    src.cover_version = home_cover_version_cb;
    src.cover_snapshot = home_cover_snapshot_cb;
    src.status_scanning = home_status_scanning_cb;
    src.moving = home_moving_cb;
    src.playing = home_playing_cb;
    src.ctx = ui;
    if (gpu_scene_claim(GPU_SCENE_HOME) != 0) return -1;
    if (gpu_home_open(&src) != 0) {
        gpu_scene_release(GPU_SCENE_HOME);
        return -1;
    }
    display_set_gpu_render(1);
    return 0;
}

void home_gpu_stop(PlayerUI *ui)
{
    (void)ui;
    gpu_home_close();
    display_set_gpu_render(0);
    gpu_scene_release(GPU_SCENE_HOME);
    display_force_redraw();
}

/* 1 when the active GPU scene has nothing to redraw, so the app loop can poll
 * slowly instead of at 3 ms. */
int player_ui_gpu_idle(const PlayerUI *ui) {
    return (ui && visualizer_ui_gpu_idle(ui->visualizer)) ||
           (gpu_home_active() && gpu_home_idle()) || gpu_panel_idle() ||
           gpu_browser_idle();
}

int player_ui_gpu_active(const PlayerUI *ui) {
    if (!ui) return 0;
    return gpu_home_active() ||
           visualizer_ui_gpu_active(ui->visualizer) ||
           browser_ui_gpu_active(ui->browser) ||
           playlist_view_gpu_active(ui->playlist) || gpu_panel_active();
}

int settings_gpu_start(PlayerUI *ui)
{
    lv_obj_t *host = settings_ui_host(ui->settings);
    if (!host) return -1;
    lv_area_t a;
    lv_obj_get_coords(host, &a);
    /* Physical pixels: the strip is a slice of the LVGL framebuffer, so it is
     * scaled with the display (2026-11-26 report). */
    int scr_w = UI_SCREEN_W * ui_scale();
    int scr_h = UI_SCREEN_H * ui_scale();
    int hdr_h = a.y1;
    if (hdr_h < 0) hdr_h = 0;
    if (hdr_h > scr_h) hdr_h = scr_h;
    display_force_redraw();
    const uint8_t *fb = display_fb();
    if (!fb) return -1;
    uint8_t *hdr = malloc((size_t)scr_w * 4 * (size_t)hdr_h);
    if (!hdr) return -1;
    memcpy(hdr, fb, (size_t)scr_w * 4 * (size_t)hdr_h);
    if (gpu_scene_claim(GPU_SCENE_PANEL) != 0) {
        free(hdr);
        return -1;
    }
    int rc = gpu_panel_open(host, settings_ui_header(ui->settings), &ui->fonts,
                            hdr, hdr_h);
    free(hdr);
    if (rc != 0) {
        gpu_scene_release(GPU_SCENE_PANEL);
        return -1;
    }
    display_set_gpu_render(1);
    return 0;
}

void settings_gpu_stop(PlayerUI *ui)
{
    (void)ui;
    gpu_panel_close();
    display_set_gpu_render(0);
    gpu_scene_release(GPU_SCENE_PANEL);
    display_force_redraw();
}

/* Monotonic generation, not a single-consumer flag: the browser header, the
 * queue header and the settings panel all compare against their own last-seen
 * value, so one consumer cannot swallow the repaint another one still owes. */
static unsigned g_statusbar_version;
void player_ui_statusbar_dirty(void) { g_statusbar_version++; }
unsigned player_ui_statusbar_version(void) { return g_statusbar_version; }

int player_ui_gpu_frame(PlayerUI *ui, double now_ms) {
    if (!ui) return 0;
    switch (gpu_scene_owner()) {
    case GPU_SCENE_VISUALIZER:
        return visualizer_ui_gpu_frame(ui->visualizer, now_ms);
    case GPU_SCENE_BROWSER:
        return browser_ui_gpu_frame(ui->browser, now_ms);
    case GPU_SCENE_PLAYLIST:
        return playlist_view_gpu_frame(ui->playlist, now_ms);
    default:
        break;
    }
    if (gpu_scene_owner() == GPU_SCENE_PANEL && gpu_panel_active()) {
        if (gpu_panel_is_sheet()) {
            /* The sheet draws the overlay texture itself (volume popup, toast,
             * the sheet's own floating layers), but the old early return
             * skipped the capture that fills it: everything floating above a
             * sheet was invisible or frozen (2026-11-24 review GPU-02). */
            overlay_tex_update(now_ms);
            return gpu_panel_frame(now_ms);
        }
        overlay_tex_update(now_ms);
        static double last_hdr;
        static unsigned seen_gen, seen_statusbar_ver;
        static int bar_pressed_seen;
        if (seen_statusbar_ver != g_statusbar_version) {
            seen_statusbar_ver = g_statusbar_version;
            last_hdr = 0;
        }
        unsigned gen = settings_ui_page_gen(ui->settings);
        if (gen != seen_gen) {
            /* New page: the strip and the header snapshot are stale. */
            seen_gen = gen;
            last_hdr = 0;
        }
        /* The volume button in the status bar is part of the captured strip;
         * capture at 30 Hz while it is pressed and once more on release. */
        lv_obj_t *sb = statusbar_obj(ui->statusbar);
        int bar_pressed = sb && ui_obj_pressed_deep(sb);
        if (bar_pressed != bar_pressed_seen) {
            bar_pressed_seen = bar_pressed;
            last_hdr = 0;
        }
        int moving = player_ui_status_animating() || bar_pressed;
        if (last_hdr == 0 || (moving && now_ms - last_hdr >= 33.0) ||
            (gpu_panel_strip_stale() && now_ms - last_hdr >= 1000.0)) {
            last_hdr = now_ms;
            if (display_lv()) {
                overlay_tex_hide(1);
                /* Only the status bar band has to be current; repainting the
                 * whole settings page here cost ~13 ms per refresh. */
                lv_obj_invalidate(sb ? sb : lv_screen_active());
                lv_refr_now(display_lv());
                gpu_panel_set_header(display_fb());
                overlay_tex_hide(0);
            }
        }
        return gpu_panel_frame(now_ms);
    }
    if (gpu_scene_owner() == GPU_SCENE_HOME && gpu_home_active())
        return gpu_home_frame(now_ms);
    return 0;
}

void player_ui_gpu_poll(PlayerUI *ui, double now_ms) {
    if (!ui) return;

    /* Stop the home scene before any page scene is allowed to start.  The
     * scenes share one display-level ownership flag: starting the browser
     * while home still owns the surface, then stopping home, would clear the
     * flag the new scene just set and leave LVGL flushing underneath it. */
    /* A widget animation asked for the screen (player_ui_gpu_pause): every
     * scene has to be off until the window expires, or the animation is
     * sampled at the scene's snapshot cadence again. */
    int gpu_blocked = now_ms < ui->gpu_block_until;
    int want_home = home_gpu_wanted(ui, now_ms);
    if (!want_home && gpu_home_active()) home_gpu_stop(ui);
    /* Another scene handed the surface back without us seeing a stop. */
    if (gpu_home_active() &&
        (gpu_scene_owner() != GPU_SCENE_HOME || !display_gpu_render())) {
        gpu_scene_release(GPU_SCENE_HOME);
        gpu_home_close();
    }

    /* The song-info sheet and full-screen volume/mixer popup are LVGL overlays
     * above the content layer.  Handing the surface back lets LVGL paint the
     * mixer directly at 60 fps with partial dirty-rect redraws instead of
     * overlay_tex's 10 Hz full-screen software snapshot. */
    int pop_open = volume_pop_is_open(ui->volume_pop) ||
                   lockscreen_is_open(ui->lockscreen) ||
                   sync_screen_is_open(ui->sync.screen) ||
                   web_confirm_ui_is_open(ui->web_confirm) ||
                   bt_addon_ui_is_open(ui->bt_addon) ||
                   dsp_addon_ui_is_open(ui->dsp_addon) ||
                   device_warn_ui_is_open(ui);
    int info_modal = track_info_is_open(ui->trackinfo) ||
                     track_info_wants_fast_refresh(ui->trackinfo) ||
                     pop_open ||
                     gpu_blocked;
    if (ui->browser) browser_ui_set_modal(ui->browser, info_modal);
    if (ui->playlist) playlist_view_set_modal(ui->playlist, info_modal);

    if (ui->browser) browser_ui_gpu_poll(ui->browser);
    playlist_view_gpu_poll(ui->playlist, now_ms);
    /* A sheet is owned by browser/trackinfo, not by the settings panel, so
     * handle its stale context here instead of leaving it stuck on a dead
     * EGL surface: after mem resume it drew nothing and display_gpu_render
     * kept LVGL from repainting, which looked like a frozen update
     * (2026-11-24 review GPU-02).  Closing it hands the pixels back to
     * LVGL; the owner's next open builds a fresh sheet. */
    if (gpu_panel_active() && gpu_panel_is_sheet() &&
        (gpu_panel_context_stale() || lockscreen_is_open(ui->lockscreen))) {
        LOG_I("ui", "gpu sheet: %s, falling back to LVGL\n",
              lockscreen_is_open(ui->lockscreen) ? "lockscreen active"
                                                 : "stale context");
        gpu_panel_close();
        display_set_gpu_render(0);
        gpu_scene_release(GPU_SCENE_PANEL);
        /* The owner still believes its sheet is on screen; clear the flag and
         * force one LVGL repaint of the page that was behind the sheet, or the
         * stale GPU pixels stay visible until something else invalidates them
         * (2026-11-26 review P2-04). */
        if (ui->browser) browser_ui_sheet_gpu_abandoned(ui->browser);
        display_force_redraw();
    }
    if (ui->settings) {
        static double seen;
        /* Always hand the surface back when the panel must not be running.
         * The settings page itself can turn the panel off while it is still
         * open; that is exactly the case where the old code sat inside
         * `if (ui->settings_gpu && ...)` and never stopped the scene.  The
         * panel then kept owning EGL while the home page wanted to start, so
         * leaving Settings showed a frozen frame (2026-11-06).  Do this
         * unconditionally, including a stale context after mem suspend. */
        if (gpu_panel_active() && !gpu_panel_is_sheet() &&
            (!ui->settings_gpu || gpu_panel_context_stale() || gpu_blocked ||
             pop_open))
            settings_gpu_stop(ui);
        if (ui->settings_gpu) {
            GpuScene owner = gpu_scene_owner();
            int want = !gpu_blocked && !pop_open && settings_ui_is_open(ui->settings) &&
                       (owner == GPU_SCENE_NONE || owner == GPU_SCENE_PANEL) &&
                       !ui_transition_busy() &&
                       !settings_ui_page_is_text(ui->settings) &&
                       !settings_ui_ums_modal_active(ui->settings) &&
                       !settings_ui_overlay_modal_active(ui->settings);
            if (want && !gpu_panel_active()) {
                /* Let the slide-in finish and the page render at least once;
                 * starting during the transition captures the previous page's
                 * header into the strip. */
                if (seen == 0) seen = now_ms;
                if (now_ms - seen >= 300.0) {
                    if (settings_gpu_start(ui) != 0) ui->settings_gpu = 0;
                    seen = 0;
                }
            } else if (!want && gpu_panel_active() && !gpu_panel_is_sheet()) {
                settings_gpu_stop(ui);
                seen = 0;
            } else if (!want) {
                seen = 0;
            }
        } else {
            seen = 0;
        }
    }
    /* Start home last: transitions, browser and settings scenes must have
     * given the surface back (display_gpu_render() == 0). */
    if (want_home && !gpu_home_active() && gpu_scene_owner() == GPU_SCENE_NONE) {
        if (home_gpu_start(ui) != 0) ui->home_gpu = 0;
    }
    player_ui_gpu_frame(ui, now_ms);
}

void player_ui_set_home_gpu(PlayerUI *ui, int on) {
    if (!ui) return;
    ui->home_gpu = on ? 1 : 0;
    if (!ui->home_gpu && gpu_home_active()) home_gpu_stop(ui);
}

void player_ui_set_browser_gpu(PlayerUI *ui, int on) {
    if (ui && ui->browser) browser_ui_set_gpu(ui->browser, on);
}

void player_ui_set_settings_gpu(PlayerUI *ui, int on) {
    if (!ui) return;
    ui->settings_gpu = on ? 1 : 0;
}

void player_ui_set_display_config(PlayerUI *ui, const DisplayConfig *cfg) {
    if (!ui || !cfg) return;
    ui->display_cfg = *cfg;
    display_config_clamp(&ui->display_cfg);
    /* Publish it for modules that build a GPU surface without a PlayerUI. */
    display_config_set_active(&ui->display_cfg);
    player_ui_apply_display_config(ui);
}

void player_ui_gpu_pause(PlayerUI *ui, double ms) {
    if (!ui) return;
    double now = (double)lv_tick_get();
    double until = now + (ms > 0.0 ? ms : 400.0);
    if (until > ui->gpu_block_until) ui->gpu_block_until = until;
    /* Give the surface back *now*: the animation's first frames are the ones
     * the user is looking at.  The poll restarts whatever scene still wants it
     * once the deadline passes. */
    if (gpu_home_active()) home_gpu_stop(ui);
    if (gpu_panel_active() && !gpu_panel_is_sheet()) settings_gpu_stop(ui);
    if (ui->browser) browser_ui_set_modal(ui->browser, 1);
    if (ui->playlist) playlist_view_set_modal(ui->playlist, 1);
    display_force_redraw();
    LOG_I("ui", "gpu pause %.0f ms (lvgl paints the animation)\n", ms);
}

void player_ui_apply_display_config(PlayerUI *ui) {
    if (!ui) return;
    const DisplayConfig *cfg = &ui->display_cfg;
    const char *nogpu = getenv("MUSICOS_NO_GPU");
    int master = cfg->hw_accel && !(nogpu && nogpu[0] == '1');
    /* Ask the presenter whether a raw GPU surface exists instead of assuming it
     * from the build target: the desktop build now has a GLES2 context, and the
     * device answers from its EGL state, so the same line covers both. */
    int surface = present_gpu_available();
    int home = master && cfg->home && surface;
    player_ui_set_home_gpu(ui, home);
    player_ui_set_browser_gpu(ui, master && cfg->browser);
    if (ui->playlist) playlist_view_set_gpu(ui->playlist, master && cfg->playlist);
    player_ui_set_settings_gpu(ui, master && cfg->settings);
    player_ui_visualizer_gpu_allowed(ui, master && cfg->visualizer);
}

void player_ui_visualizer_gpu_allowed(PlayerUI *ui, int on) {
    if (ui && ui->visualizer) visualizer_ui_set_gpu_allowed(ui->visualizer, on);
}
