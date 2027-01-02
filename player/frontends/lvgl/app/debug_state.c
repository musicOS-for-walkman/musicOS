/* debug_state.c - see debug_state.h. */
#include "frontends/lvgl/app/debug_state.h"

#include <stdlib.h>
#include <string.h>

#include "frontends/lvgl/app/debug_elements.h"
#include "frontends/lvgl/browser/browser.h"
#include "frontends/lvgl/page/playlist.h"
#include "frontends/lvgl/ui/device_warn_ui.h"

void debug_state_reset(DebugState *st) {
    if (!st) return;
    memset(st, 0, sizeof(*st));
}

void debug_state_parse(const char *name, DebugState *st) {
    if (!st) return;
    if (!name) return;
    /* State names expand into several fields; kept as one function so the
     * family reads in one place (it used to be a nested branch in cli.c). */
    if (!strcmp(name, "expanded")) st->pull = 1;
    else if (!strcmp(name, "mini")) st->pull = -1;
    /* Anywhere in between, e.g. "pull--0.5": what a drag looks like. */
    else if (!strncmp(name, "pull-", 5)) st->pull = atof(name + 5);
    else if (!strcmp(name, "settings")) { st->settings = 1; st->settings_page = "root"; }
    else if (!strncmp(name, "settings-", 9)) { st->settings = 1; st->settings_page = name + 9; }
    else if (!strcmp(name, "playlist")) st->playlist = 1;
    else if (!strcmp(name, "scanning")) st->scanning = 1;
    else if (!strcmp(name, "m3u") || !strcmp(name, "playlists")) {
        st->browser_kind = "m3u";
        st->browser_page = "root";
    }
    else if (!strncmp(name, "m3u-/", 5)) { st->browser_kind = "m3u"; st->browser_page = name + 4; }
    else if (!strcmp(name, "library")) { st->browser_kind = "library"; st->browser_page = "root"; }
    else if (!strncmp(name, "library-", 8)) { st->browser_kind = "library"; st->browser_page = name + 8; }
    else if (!strcmp(name, "files")) { st->browser_kind = "files"; st->browser_page = "root"; }
    else if (!strncmp(name, "files-", 6)) { st->browser_kind = "files"; st->browser_page = name + 6; }
    else if (!strcmp(name, "power-dialog")) st->power_dialog = 1;
    else if (!strcmp(name, "device-mismatch")) st->device_mismatch = 1;
    else if (!strncmp(name, "about-", 6)) st->about = name + 6;
    else if (!strcmp(name, "signal-path")) st->path = 1;
    else if (!strcmp(name, "volume")) st->volume_pop = 1;
    else if (!strcmp(name, "trackinfo") || !strcmp(name, "metadata")) st->trackinfo = 1;
    else if (!strcmp(name, "lockscreen")) st->lockscreen = 1;
    else if (!strncmp(name, "sync-", 5)) st->sync_state = name + 5;
    else if (!strncmp(name, "elements-", 9)) st->elements = name + 9;
    else if (!strcmp(name, "usbdac")) st->usbdac_state = "streaming";
    else if (!strncmp(name, "usbdac-", 7)) st->usbdac_state = name + 7;
    else if (!strcmp(name, "btsink")) st->btsink_state = "waiting";
    else if (!strncmp(name, "btsink-", 7)) st->btsink_state = name + 7;
    else if (!strcmp(name, "eq")) st->eq_state = "eq";
    else if (!strncmp(name, "eq-", 3)) st->eq_state = name;
    else if (!strcmp(name, "visualizer")) st->visualizer_state = "scope";
    else if (!strncmp(name, "visualizer-", 11)) st->visualizer_state = name + 11;
    else st->pull = 0;
}

void debug_state_apply(PlayerUI *ui, const DebugState *st, int gpu) {
    if (!ui || !st) return;
    player_ui_set_pull(ui, st->pull);
    if (st->playlist) player_ui_open_playlist(ui);
    if (st->scanning) player_ui_debug_scan_indicator(ui, 200);
    if (st->settings) player_ui_open_settings(ui, st->settings_page);
    if (st->browser_kind)
        player_ui_open_browser(ui, st->browser_kind, st->browser_page);
    if (st->about) {
        player_ui_open_browser(ui, "library", "root");
        browser_ui_debug_about(ui->browser, st->about);
    }
    /* `gpu == 0` means "this frame is the LVGL software render".  The browser
     * and playlist row scenes hide their LVGL children, so a software dump
     * would capture an empty list if a tick started them (ADR-0100 Phase 3c:
     * real thumbnails now keep the 1 s cover pump ticking long enough for
     * that to happen). */
    if (!gpu) {
        if (ui->browser) browser_ui_set_gpu(ui->browser, 0);
        if (ui->playlist) playlist_view_set_gpu(ui->playlist, 0);
    }
    if (st->usbdac_state) player_ui_debug_usbdac(ui, st->usbdac_state);
    if (st->btsink_state) player_ui_debug_btsink(ui, st->btsink_state);
    if (st->eq_state) player_ui_debug_eq(ui, st->eq_state);
    if (st->visualizer_state) {
        /* --dump must stay byte-identical to the software canvas. */
        if (!gpu) player_ui_visualizer_gpu_allowed(ui, 0);
        player_ui_debug_visualizer(ui, st->visualizer_state);
    }
    if (st->path) player_ui_open_path(ui);
    if (st->power_dialog) player_ui_power_dialog(ui, 1);
    if (st->device_mismatch) device_warn_ui_show(ui, "NW-WM1Z", "NW-WM1A", 0);
    if (st->volume_pop) player_ui_volume_pop(ui, 1);
    if (st->trackinfo) player_ui_open_trackinfo(ui);
    if (st->sync_state) player_ui_debug_sync(ui, st->sync_state);
    if (st->lockscreen) player_ui_lock(ui);
    if (st->elements) debug_elements_open(ui, st->elements);
}

GpuScene debug_state_want_scene(const DebugState *st) {
    if (!st) return GPU_SCENE_HOME;
    /* The playlist page is an overlay above the home layout, so it wins over
     * the home states; the visualizer is a full-screen page above everything. */
    if (st->visualizer_state) return GPU_SCENE_VISUALIZER;
    if (st->playlist) return GPU_SCENE_PLAYLIST;
    if (st->browser_kind || st->about) return GPU_SCENE_BROWSER;
    if (st->settings) return GPU_SCENE_PANEL;
    return GPU_SCENE_HOME;
}
