/* ui_visualizer.c - what the visualizer needs from the player.  Part of the ui
 * module, like ui_gpu_bridge.c. */
#include "frontends/lvgl/ui/ui.h"
#include "frontends/lvgl/ui/ui_internal.h"
#include "frontends/lvgl/ui/ui_module.h"
#include "frontends/lvgl/app/display_lvgl.h"
#include "frontends/lvgl/eq/eq.h"
#include "frontends/lvgl/page/playlist.h"
#include "frontends/lvgl/page/statusbar.h"
#include "frontends/lvgl/app/app_runtime.h"
#include "frontends/lvgl/ui/ui_view.h"
#include "frontends/lvgl/ui/ui_widgets.h"
#include "frontends/lvgl/visualizer/visualizer.h"
#include "shared/i18n.h"

#include <stdio.h>
#include <string.h>

static void get_playback(void *ctx, VisPlayback *out) {
    PlayerUI *ui = ctx;
    memset(out, 0, sizeof *out);
    const MfView *v = ui_view(ui);
    if (!v) return;
    const MfTrackInfo *t =
        v->playback.song >= 0 ? ui_lib_borrow(v->playback.song) : NULL;
    if (t) {
        snprintf(out->title, sizeof out->title, "%s", t->title);
        i18n_localize(t->artist, out->artist, sizeof out->artist);
        i18n_localize(t->album, out->album, sizeof out->album);
        snprintf(out->codec, sizeof out->codec, "%s", t->codec);
        snprintf(out->format, sizeof out->format, "%s", t->format);
        out->sample_rate = t->sample_rate;
    }
    out->position_ms = v->playback.position_ms;
    out->duration = (int)(v->playback.duration_ms / 1000);
    if (out->duration <= 0 && t) out->duration = (int)(t->duration_ms / 1000);
    out->playing = v->playback.playing ? 1 : 0;
    out->mode = (int)v->playback.mode;
}

static void on_page(void *ctx, int open) {
    if (open) ui_page_enter(ctx);
    else ui_page_leave(ctx);
}

/* Nothing below a view can be seen: a long title need not scroll there. */
static void on_cover(void *ctx, int covered) {
    PlayerUI *ui = ctx;
    ui_set_hidden(ui->content, covered);
    ui_set_hidden(statusbar_obj(ui->statusbar), covered);
}

static int display_paused(void *ctx) {
    (void)ctx;
    return display_is_paused();
}

static void get_options(void *ctx, VisOptions *out) {
    PlayerUI *ui = ctx;
    *out = (VisOptions){ 0, 1 };
    if (!ui->power_get_config) return;
    PowerConfig cfg;
    memset(&cfg, 0, sizeof cfg);
    ui->power_get_config(ui->power_config_ctx, &cfg);
    out->high_fps = cfg.vis_high_fps ? 1 : 0;
    out->keep_screen_on = cfg.vis_keep_awake ? 1 : 0;
}

static void on_toggle(void *ctx) { player_ui_toggle_play(ctx); }
static void on_prev(void *ctx) { player_ui_next(ctx, -1); }
static void on_next(void *ctx) { player_ui_next(ctx, 1); }
static void on_mode(void *ctx) { ui_cycle_mode(ctx); }

static void on_queue(void *ctx) {
    PlayerUI *ui = ctx;
    if (!playlist_view_is_open(ui->playlist)) playlist_view_open(ui->playlist);
}

static void on_seek(void *ctx, int64_t position_ms) {
    PlayerUI *ui = ctx;
    MfOpId op = 0;
    if (ui->mf) (void)mf_cmd_seek_ms(ui->mf, position_ms, &op);
}

void ui_visualizer_create(PlayerUI *ui) {
    const VisualizerHooks hooks = {
        .get_playback = get_playback, .on_page = on_page, .on_cover = on_cover,
        .display_paused = display_paused, .get_options = get_options,
        .on_toggle = on_toggle, .on_prev = on_prev, .on_next = on_next,
        .on_mode = on_mode, .on_queue = on_queue, .on_seek = on_seek, .ctx = ui,
    };
    ui->visualizer = visualizer_ui_create(ui->root, ui->content, &ui->fonts, &hooks);
}

void player_ui_open_visualizer(PlayerUI *ui) {
    if (!ui || !ui->visualizer) return;
    /* Exclusive USB DAC / BT sink owns the output, so the local tap carries
     * silence.  In a mix session the local stream is still mixed in and its
     * tap is live, so the fullscreen visualizer stays available
     * (2026-11-24 review AUD-06). */
    if (ui_audio_external_output_active() && !ui_mix_is_open()) {
        ui_show_toast(ui, TR(STR_UI_VIS_EXT_BUSY));
        return;
    }
    if (ui->eq && eq_ui_is_open(ui->eq)) eq_ui_close(ui->eq);
    visualizer_ui_open_chooser(ui->visualizer);
}

void player_ui_debug_visualizer(PlayerUI *ui, const char *state) {
    if (!ui || !ui->visualizer) return;
    visualizer_ui_set_demo(ui->visualizer, state);
}

void player_ui_debug_visualizer_fps(PlayerUI *ui, const char *state, int high_fps) {
    if (!ui || !ui->visualizer) return;
    visualizer_ui_set_demo(ui->visualizer, state);
    visualizer_ui_set_bench_fps(ui->visualizer, high_fps);
}
