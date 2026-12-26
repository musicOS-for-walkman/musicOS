/* visualizer/ui.c - chooser, full-screen shell, footer and frame driver.
 *
 * Input model (deliberate):
 *   - the chooser is a normal modal and takes taps;
 *   - the full-screen visualizer has no buttons, no tabs and no gestures.
 *     The only touch it recognises is a double-tap, which closes it.  It is a
 *     clickable opaque layer so drags and single taps never reach the player
 *     underneath.
 */
#include "frontends/lvgl/visualizer/internal.h"
#include "frontends/lvgl/ui/ui_audio.h"
#include "frontends/lvgl/ui/gpu_scene.h"
#include "shared/i18n.h"

#include "frontends/lvgl/app/display_lvgl.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VIS_UI_W UI_SCREEN_W
#define VIS_UI_H UI_SCREEN_H

static const UiStrId MODE_NAME_IDS[VIS_MODE_COUNT] = {
    STR_VIS_MODE_SCOPE, STR_VIS_MODE_FFT, STR_VIS_MODE_TAPE
};

/* ------------------------------------------------------------------ */
/* formatting                                                          */
/* ------------------------------------------------------------------ */

static void fmt_time(int seconds, char *out, size_t cap) {
    if (seconds < 0) seconds = 0;
    if (seconds >= 3600)
        snprintf(out, cap, "%d:%02d:%02d", seconds / 3600,
                 (seconds % 3600) / 60, seconds % 60);
    else
        snprintf(out, cap, "%d:%02d", seconds / 60, seconds % 60);
}

void vis_set_stat(Visualizer *v, const char *text) {
    if (!v) return;
    snprintf(v->stat, sizeof(v->stat), "%s", text ? text : "");
}

/* ------------------------------------------------------------------ */
/* chooser                                                             */
/* ------------------------------------------------------------------ */

static void chooser_close(Visualizer *v) {
    if (!v || !v->chooser) return;
    lv_obj_delete(v->chooser);
    v->chooser = NULL;
    v->chooser_open = 0;
}

static void vis_select_mode(Visualizer *v, int mode) {
    if (!v || mode < 0 || mode >= VIS_MODE_COUNT) return;
    v->mode = mode;
}

static void full_open_for_mode(Visualizer *v, int mode);
static void vis_refresh_options(Visualizer *v);

static void chooser_pick_cb(lv_event_t *e) {
    Visualizer *v = (Visualizer *)lv_event_get_user_data(e);
    if (!v) return;
    int mode = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target_obj(e));
    chooser_close(v);
    vis_select_mode(v, mode);
    full_open_for_mode(v, mode);
    if (v->hooks.on_enter) v->hooks.on_enter(v->hooks.ctx, mode);
}

static void chooser_scrim_cb(lv_event_t *e) {
    Visualizer *v = (Visualizer *)lv_event_get_user_data(e);
    if (v) chooser_close(v);
}

static void chooser_cancel_cb(lv_event_t *e) {
    chooser_close((Visualizer *)lv_event_get_user_data(e));
}

static lv_obj_t *chooser_row(Visualizer *v, lv_obj_t *card, int y, int mode,
                             const char *icon, const char *title,
                             const char *sub) {
    lv_obj_t *row = ui_obj_new(card, 0, y, 432, 94);
    lv_obj_set_clickable(row, true);
    ui_mark_interactive(row);
    ui_style_pressed(row, C_HOVER);
    lv_obj_set_user_data(row, (void *)(intptr_t)mode);
    lv_obj_add_event_cb(row, chooser_pick_cb, LV_EVENT_CLICKED, v);

    lv_obj_t *box = ui_obj_new(row, 24, 19, 56, 56);
    lv_obj_set_style_bg_color(box, C_HOVER, 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(box, 8, 0);
    lv_obj_t *ic = ui_label_new(box, icon, v->fonts->icon_lg, C_DIM, 0, 0);
    lv_obj_center(ic);

    lv_obj_t *t = ui_label_new(row, title, v->fonts->text_base, C_STRONG, 96, 17);
    ui_label_dot(t, 300, 28, LV_TEXT_ALIGN_LEFT);
    lv_obj_t *s = ui_label_new(row, sub, v->fonts->text_xs, C_DIM, 96, 48);
    ui_label_dot(s, 300, 22, LV_TEXT_ALIGN_LEFT);

    lv_obj_t *chev = ui_label_new(row, LV_SYMBOL_RIGHT, v->fonts->icon_sm,
                                  C_CHEVRON, 396, 36);
    (void)chev;

    lv_obj_t *line = ui_obj_new(card, 24, y + 93, 384, 1);
    lv_obj_set_style_bg_color(line, C_LINE_SOFT, 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
    return row;
}

static void chooser_build(Visualizer *v) {
    v->chooser = ui_obj_new(v->screen, 0, 0, VIS_UI_W, VIS_UI_H);
    lv_obj_set_style_bg_color(v->chooser, C_SCRIM, 0);
    lv_obj_set_style_bg_opa(v->chooser, LV_OPA_70, 0);
    lv_obj_set_clickable(v->chooser, true);
    lv_obj_add_event_cb(v->chooser, chooser_scrim_cb, LV_EVENT_CLICKED, v);

    lv_obj_t *card = ui_obj_new(v->chooser, 24, UI_SCREEN_H - 504, 432, 454);
    lv_obj_set_style_bg_color(card, C_ELEV, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, C_LINE, 0);
    lv_obj_set_style_border_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 18, 0);
    lv_obj_set_clickable(card, true); /* absorb scrim taps */

    lv_obj_t *title = ui_label_new(card, TR(STR_VIS_TITLE), v->fonts->text_lg, C_STRONG,
                                   24, 20);
    (void)title;
    lv_obj_t *line = ui_obj_new(card, 24, 66, 384, 1);
    lv_obj_set_style_bg_color(line, C_LINE_SOFT, 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);

    chooser_row(v, card, 78, VIS_MODE_SCOPE, LV_SYMBOL_AUDIO,
                TR(STR_VIS_MODE_SCOPE), TR(STR_VIS_SCOPE_SUB));
    chooser_row(v, card, 172, VIS_MODE_FFT, LV_SYMBOL_BARS,
                TR(STR_VIS_MODE_FFT), TR(STR_VIS_FFT_SUB));
    chooser_row(v, card, 266, VIS_MODE_TAPE, LV_SYMBOL_VIDEO,
                TR(STR_VIS_MODE_TAPE), TR(STR_VIS_TAPE_SUB));

    ui_button(card, 24, 386, 384, 48, TR(STR_CANCEL), v->fonts->text_base,
              UI_BTN_OUTLINE, chooser_cancel_cb, v);
    lv_obj_move_foreground(v->chooser);
}

void visualizer_ui_open_chooser(Visualizer *v) {
    if (!v || v->full_open) return;
    if (v->chooser) {
        lv_obj_move_foreground(v->chooser);
        return;
    }
    v->chooser_open = 1;
    chooser_build(v);
}

/* ------------------------------------------------------------------ */
/* full-screen build                                                   */
/* ------------------------------------------------------------------ */

static void full_double_tap_cb(lv_event_t *e) {
    Visualizer *v = (Visualizer *)lv_event_get_user_data(e);
    if (!v || !v->full_open) return;
    uint32_t now = lv_tick_get();
    lv_point_t pt = {0, 0};
    lv_indev_t *indev = lv_event_get_indev(e);
    if (indev) lv_indev_get_point(indev, &pt);
    if (v->last_tap_ms &&
        (uint32_t)(now - v->last_tap_ms) <= VIS_DOUBLE_TAP_MS) {
        int dx = pt.x - v->last_tap.x;
        int dy = pt.y - v->last_tap.y;
        if (dx * dx + dy * dy <= 70 * 70) {
            v->last_tap_ms = 0;
            int mode = v->mode;
            vis_full_destroy(v);
            if (v->hooks.on_exit) v->hooks.on_exit(v->hooks.ctx, mode);
            return;
        }
    }
    v->last_tap_ms = now;
    v->last_tap = pt;
}

static void common_footer_create(Visualizer *v) {
    v->lbl_mode = ui_label_new(v->full, TR(MODE_NAME_IDS[v->mode]),
                               v->fonts->text_sm, C_DIM, 28, 20);
    v->lbl_stat = ui_label_new(v->full, "", v->fonts->text_xs, C_MUTED, 250, 24);
    ui_label_dot(v->lbl_stat, 202, 22, LV_TEXT_ALIGN_RIGHT);

    v->lbl_title = ui_label_new(v->full, "", v->fonts->text_lg, C_STRONG,
                                28, VIS_FOOTER_TITLE_Y);
    ui_label_dot(v->lbl_title, 424, 40, LV_TEXT_ALIGN_LEFT);
    v->lbl_artist = ui_label_new(v->full, "", v->fonts->text_sm, C_DIM,
                                 28, VIS_FOOTER_ARTIST_Y);
    ui_label_dot(v->lbl_artist, 424, 26, LV_TEXT_ALIGN_LEFT);

    v->bar_bg = ui_obj_new(v->full, 28, VIS_FOOTER_BAR_Y, 424, 3);
    lv_obj_set_style_bg_color(v->bar_bg, C_TRACK, 0);
    lv_obj_set_style_bg_opa(v->bar_bg, LV_OPA_COVER, 0);
    v->bar_fill = ui_obj_new(v->full, 28, VIS_FOOTER_BAR_Y, 0, 3);
    lv_obj_set_style_bg_color(v->bar_fill, C_ACCENT, 0);
    lv_obj_set_style_bg_opa(v->bar_fill, LV_OPA_COVER, 0);

    v->lbl_elapsed = ui_label_new(v->full, "0:00", v->fonts->text_xs, C_DIM,
                                  28, VIS_FOOTER_TIME_Y);
    v->lbl_duration = ui_label_new(v->full, "0:00", v->fonts->text_xs, C_DIM,
                                   28, VIS_FOOTER_TIME_Y);
    ui_label_dot(v->lbl_duration, 424, 22, LV_TEXT_ALIGN_RIGHT);

    v->lbl_hint = ui_label_new(v->full, TR(STR_VIS_EXIT_HINT), v->fonts->text_xs,
                               C_DIM, 250, VIS_FOOTER_HINT_Y);
    ui_label_dot(v->lbl_hint, 202, 22, LV_TEXT_ALIGN_RIGHT);
}

static void build_view(Visualizer *v) {
    switch (v->mode) {
    case VIS_MODE_FFT:
        vis_fft_build(v);
        break;
    case VIS_MODE_TAPE:
        vis_tape_build(v);
        break;
    case VIS_MODE_SCOPE:
    default:
        vis_scope_build(v);
        break;
    }
}

void vis_full_build(Visualizer *v) {
    if (!v) return;
    vis_full_destroy(v);

    v->full = ui_obj_new(v->screen, 0, 0, VIS_UI_W, VIS_UI_H);
    lv_obj_set_style_bg_color(v->full, C_BG, 0);
    lv_obj_set_style_bg_opa(v->full, LV_OPA_COVER, 0);
    lv_obj_set_clickable(v->full, true);
    lv_obj_add_event_cb(v->full, full_double_tap_cb, LV_EVENT_CLICKED, v);

    if (vis_canvas_init(&v->canvas, v->full, 0, 0, VIS_UI_W, VIS_UI_H) != 0) {
        lv_obj_delete(v->full);
        v->full = NULL;
        return;
    }

    common_footer_create(v);
    build_view(v);
    v->full_open = 1;
    vis_refresh_options(v);
    v->last_tick_ms = lv_tick_get();
    v->last_tap_ms = 0;
    if (v->timer) lv_timer_resume(v->timer);
    lv_obj_move_foreground(v->full);
    vis_update_footer(v);

    /* FFT is the first scene with a GPU path; everything else keeps the
     * software canvas.  The GPU scene draws its own text overlay, so the
     * LVGL children are hidden but the full-screen object stays for the
     * double-tap exit. */
    if (v->mode == VIS_MODE_FFT && v->gpu_allowed &&
        gpu_scene_claim(GPU_SCENE_VISUALIZER) == 0) {
        if (vis_gpu_fft_init(v) != 0) {
            gpu_scene_release(GPU_SCENE_VISUALIZER);
            return;
        }
        v->gpu_active = 1;
        display_set_gpu_render(1);
        uint32_t n = lv_obj_get_child_count(v->full);
        for (uint32_t i = 0; i < n; i++)
            lv_obj_add_flag(lv_obj_get_child(v->full, i), LV_OBJ_FLAG_HIDDEN);
    }
}

void vis_full_destroy(Visualizer *v) {
    if (!v) return;
    if (v->gpu_active) {
        vis_gpu_fft_shutdown(v);
        v->gpu_active = 0;
        display_set_gpu_render(0);
        gpu_scene_release(GPU_SCENE_VISUALIZER);
    }
    if (v->timer) lv_timer_pause(v->timer);
    vis_canvas_destroy(&v->tape.land);
    vis_canvas_destroy(&v->canvas);
    if (v->full) {
        lv_obj_delete(v->full);
        v->full = NULL;
    }
    v->full_open = 0;
    v->lbl_mode = v->lbl_stat = v->lbl_title = v->lbl_artist = NULL;
    v->lbl_elapsed = v->lbl_duration = v->lbl_hint = NULL;
    v->bar_bg = v->bar_fill = NULL;
    memset(&v->scope, 0, sizeof(v->scope));
    memset(&v->fft_ui, 0, sizeof(v->fft_ui));
    memset(&v->tape, 0, sizeof(v->tape));
    if (!display_is_paused()) display_force_redraw();
}

static void full_open_for_mode(Visualizer *v, int mode) {
    if (!v) return;
    vis_select_mode(v, mode);
    /* Rebuild the canvas content for the selected mode. */
    vis_full_build(v);
}

/* ------------------------------------------------------------------ */
/* footer                                                              */
/* ------------------------------------------------------------------ */

void vis_update_footer(Visualizer *v) {
    if (!v || !v->full_open) return;

    int elapsed = v->info.elapsed;
    if (elapsed < 0) elapsed = 0;
    if (v->demo) {
        /* The demo keeps a fixed frame for --dump. */
    } else if (v->info.playing && v->info.duration > 0) {
        uint32_t dt = lv_tick_get() - v->info_ms;
        if (dt > 0 && dt < 1200) elapsed += (int)(dt / 1000);
    }
    if (v->info.duration > 0 && elapsed > v->info.duration)
        elapsed = v->info.duration;

    char el[24], du[24];
    fmt_time(elapsed, el, sizeof(el));
    fmt_time(v->info.duration, du, sizeof(du));
    ui_label_set_if_changed(v->lbl_elapsed, el);
    ui_label_set_if_changed(v->lbl_duration, du);

    int w = 0;
    if (v->info.duration > 0)
        w = (int)((int64_t)elapsed * 424 / v->info.duration);
    if (w < 0) w = 0;
    if (w > 424) w = 424;
    lv_obj_set_width(v->bar_fill, w);

    ui_label_set_if_changed(v->lbl_title,
                            v->info.title[0] ? v->info.title : TR(STR_VIS_NOT_PLAYING));
    ui_label_set_if_changed(v->lbl_artist,
                            v->info.artist[0] ? v->info.artist : "—");
    ui_label_set_if_changed(v->lbl_stat, v->stat);
}

/* ------------------------------------------------------------------ */
/* frame driver                                                        */
/* ------------------------------------------------------------------ */

static void refresh_info(Visualizer *v) {
    if (!v || v->demo) return;
    uint32_t now = lv_tick_get();
    if (v->info_ms && (uint32_t)(now - v->info_ms) < 250) return;
    VisPlayback info;
    memset(&info, 0, sizeof(info));
    if (v->hooks.get_playback) v->hooks.get_playback(v->hooks.ctx, &info);
    v->info = info;
    if (v->info.sample_rate > 0) v->last_rate = v->info.sample_rate;
    v->info_ms = now;
}

int vis_demo_pcm(Visualizer *v, int16_t *dst, int max_frames, int rate) {
    if (!v || !dst || max_frames <= 0) return 0;
    int frames = rate / 2;
    if (frames > max_frames) frames = max_frames;
    double t0 = (double)v->demo_ms / 1000.0;
    double env = 0.72 + 0.20 * sin(2 * M_PI * 0.37 * t0);
    for (int i = 0; i < frames; i++) {
        double t = t0 + (double)i / rate;
        double l = 0.40 * sin(2 * M_PI * 220.0 * t);
        l += 0.22 * sin(2 * M_PI * 440.0 * t + 0.35);
        l += 0.11 * sin(2 * M_PI * 880.0 * t + 0.9);
        l += 0.07 * sin(2 * M_PI * 60.0 * t);
        double r = 0.38 * sin(2 * M_PI * 220.0 * t + 0.15);
        r += 0.20 * sin(2 * M_PI * 440.0 * t + 0.8);
        r += 0.10 * sin(2 * M_PI * 1760.0 * t + 0.2);
        r += 0.06 * sin(2 * M_PI * 60.0 * t);
        l *= env;
        r *= env;
        if (l > 1.0) l = 1.0;
        if (l < -1.0) l = -1.0;
        if (r > 1.0) r = 1.0;
        if (r < -1.0) r = -1.0;
        dst[i * 2] = (int16_t)(l * 32000.0);
        dst[i * 2 + 1] = (int16_t)(r * 32000.0);
    }
    return frames;
}

static void vis_frame(Visualizer *v, double dt) {
    if (!v || !v->full_open) return;
    refresh_info(v);

    int frames = 0;
    int rate = v->last_rate > 0 ? v->last_rate : 44100;
    int channels = 2;
    if (v->demo) {
        frames = vis_demo_pcm(v, v->pcm, VIS_PCM_FRAMES, rate);
    } else if (v->info.playing) {
        int r = 0, ch = 0;
        frames = ui_audio_tap_read(v->pcm, VIS_PCM_FRAMES, &r, &ch);
        if (r > 0) rate = r;
        if (ch > 0) channels = ch;
    }
    if (rate <= 0) rate = 44100;
    v->last_rate = rate;

    switch (v->mode) {
    case VIS_MODE_FFT:
        vis_fft_draw(v, v->pcm, frames, channels, rate);
        break;
    case VIS_MODE_TAPE:
        vis_tape_draw(v, v->pcm, frames, channels, rate, dt);
        break;
    case VIS_MODE_SCOPE:
    default:
        vis_scope_draw(v, v->pcm, frames, channels, rate);
        break;
    }
    vis_update_footer(v);
    vis_canvas_flush(&v->canvas);
}

static void vis_set_timer_period(Visualizer *v, uint32_t period) {
    if (!v || !v->timer || v->timer_period == period) return;
    v->timer_period = period;
    lv_timer_set_period(v->timer, period);
}

static void vis_refresh_options(Visualizer *v) {
    if (!v) return;
    VisOptions o = {0, 1};
    if (v->hooks.get_options) v->hooks.get_options(v->hooks.ctx, &o);
    v->options.high_fps = o.high_fps ? 1 : 0;
    v->options.keep_screen_on = o.keep_screen_on ? 1 : 0;
    if (v->bench_fps >= 0) v->options.high_fps = v->bench_fps;
    /* 16 ms is 60 fps; the old 1 ms period ran the whole software renderer
     * (PCM copy + 8192-point FFT + full canvas) up to a thousand times a
     * second for no visible benefit. */
    vis_set_timer_period(v, v->options.high_fps ? 16 : 33);
}

void visualizer_ui_set_bench_fps(Visualizer *v, int high_fps) {
    if (!v) return;
    v->bench_fps = high_fps < 0 ? -1 : (high_fps ? 1 : 0);
    vis_refresh_options(v);
}

static void vis_timer_cb(lv_timer_t *t) {
    Visualizer *v = (Visualizer *)lv_timer_get_user_data(t);
    if (!v || !v->full_open) return;
    /* Screen off: do not draw, and back the 1 ms high-performance timer off
     * to 1 s so it cannot keep waking the CPU while the panel is dark. */
    if (v->hooks.display_paused && v->hooks.display_paused(v->hooks.ctx)) {
        vis_set_timer_period(v, 1000);
        return;
    }
    vis_refresh_options(v);
    if (v->gpu_active) return;
    uint32_t now = lv_tick_get();
    double dt = (double)(now - v->last_tick_ms) / 1000.0;
    if (dt < 0.0) dt = 0.0;
    if (dt > 0.12) dt = 0.12;
    v->last_tick_ms = now;
    if (v->demo) v->demo_ms += 33;
    vis_frame(v, dt);
}

/* ------------------------------------------------------------------ */
/* public API                                                          */
/* ------------------------------------------------------------------ */

Visualizer *visualizer_ui_create(lv_obj_t *screen, const UiFonts *fonts,
                                 const VisualizerHooks *hooks) {
    if (!screen || !fonts) return NULL;
    Visualizer *v = calloc(1, sizeof(*v));
    if (!v) return NULL;
    v->screen = screen;
    v->fonts = fonts;
    if (hooks) v->hooks = *hooks;
    v->mode = VIS_MODE_SCOPE;
    v->bench_fps = -1;
    v->gpu_allowed = 1;
    v->last_rate = 44100;
    vis_spectrum_init(&v->spectrum, 44100);
    v->timer_period = 33;
    v->timer = lv_timer_create(vis_timer_cb, 33, v);
    if (v->timer) lv_timer_pause(v->timer);
    return v;
}

int visualizer_ui_is_open(const Visualizer *v) {
    return v && (v->chooser_open || v->full_open);
}

int visualizer_ui_is_fullscreen(const Visualizer *v) {
    return v && v->full_open;
}

int visualizer_ui_wants_max_fps(const Visualizer *v) {
    return v && v->full_open && v->options.high_fps;
}

int visualizer_ui_gpu_active(const Visualizer *v) {
    return v && v->gpu_active;
}

int visualizer_ui_gpu_frame(Visualizer *v, double now_ms) {
    if (!v || !v->gpu_active) return 0;
    /* The software timer path returns early while the GPU scene is active, so
     * this is the only place that refreshes the playback snapshot.  Without
     * it FFT kept the zeroed state (no PCM, no spectrum) or a track that was
     * current when the software path last ran. */
    refresh_info(v);
    return vis_gpu_fft_frame(v, now_ms);
}

void visualizer_ui_set_gpu_allowed(Visualizer *v, int on) {
    if (!v) return;
    v->gpu_allowed = on ? 1 : 0;
    if (!v->gpu_allowed && v->gpu_active) {
        /* The settings page cannot normally be open below a full-screen
         * visualizer, but keep the transition safe if the policy changes from
         * a future callback: hand the surface back and restore the software
         * canvas children. */
        vis_gpu_fft_shutdown(v);
        v->gpu_active = 0;
        display_set_gpu_render(0);
        gpu_scene_release(GPU_SCENE_VISUALIZER);
        uint32_t n = v->full ? lv_obj_get_child_count(v->full) : 0;
        for (uint32_t i = 0; i < n; i++)
            lv_obj_set_hidden(lv_obj_get_child(v->full, i), false);
        display_force_redraw();
    }
}

int visualizer_ui_keep_screen_on(const Visualizer *v) {
    return v && v->full_open && v->options.keep_screen_on;
}

void visualizer_ui_set_demo(Visualizer *v, const char *which) {
    if (!v) return;
    chooser_close(v);
    vis_full_destroy(v);
    if (which && strstr(which, "chooser")) {
        visualizer_ui_open_chooser(v);
        return;
    }
    if (which && (strstr(which, "fft") || strstr(which, "spectrum")))
        v->mode = VIS_MODE_FFT;
    else if (which && strstr(which, "tape"))
        v->mode = VIS_MODE_TAPE;
    else
        v->mode = VIS_MODE_SCOPE;

    v->demo = 1;
    v->demo_ms = 0;
    memset(&v->info, 0, sizeof(v->info));
    snprintf(v->info.title, sizeof(v->info.title), "Ghost Rule");
    snprintf(v->info.artist, sizeof(v->info.artist), "DECO*27");
    v->info.elapsed = 76;
    v->info.duration = 210;
    v->info.playing = 1;
    v->info.sample_rate = 44100;
    v->last_rate = 44100;
    v->info_ms = lv_tick_get();
    vis_spectrum_set_rate(&v->spectrum, 44100);
    vis_spectrum_reset(&v->spectrum);

    vis_full_build(v);
    if (!v->gpu_active) vis_frame(v, 0.0);
}

void visualizer_ui_close_full(Visualizer *v) {
    if (!v || !v->full_open) return;
    /* Quiet close: the power dialog is the user-visible result, so do not
     * emit the "已退出可视化" toast through on_exit here. */
    vis_full_destroy(v);
}

void visualizer_ui_destroy(Visualizer *v) {
    if (!v) return;
    chooser_close(v);
    vis_full_destroy(v);
    if (v->timer) {
        lv_timer_delete(v->timer);
        v->timer = NULL;
    }
    free(v);
}
