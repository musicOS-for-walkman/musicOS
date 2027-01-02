/* visualizer/ui.c - the full-screen layer, the clock of the song and the
 * frames.  See visualizer.h for what the user can do. */
#include "frontends/lvgl/visualizer/internal.h"
#include "frontends/lvgl/app/display_lvgl.h"
#include "frontends/lvgl/ui/gpu_scene.h"
#include "frontends/lvgl/ui/ui_audio.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RATE 44100

const VisView *vis_view(const Visualizer *v) {
    return v->mode == VIS_MODE_FFT ? &vis_spectrum_view
         : v->mode == VIS_MODE_TAPE ? &vis_tape_view : &vis_scope_view;
}

/* ------------------------------------------------------------------ */
/* the song                                                            */
/* ------------------------------------------------------------------ */

int vis_rate(const Visualizer *v) {
    return v->info.sample_rate > 0 ? v->info.sample_rate : RATE;
}

double vis_progress(const Visualizer *v) {
    if (v->info.duration <= 0) return 0;
    double at = v->pos_ms / (v->info.duration * 1000.0);
    return at < 0 ? 0 : at > 1 ? 1 : at;
}

/* The service reports the position now and then; between two reports the song
 * goes on by the clock. */
static void refresh_info(Visualizer *v) {
    if (v->demo) return;
    const uint32_t now = lv_tick_get();
    const int was_playing = v->info.playing;
    if (v->hooks.get_playback) v->hooks.get_playback(v->hooks.ctx, &v->info);
    const double passed = (double)(uint32_t)(now - v->pos_at);
    v->pos_at = now;
    if (v->held) return;
    if (v->info.playing && was_playing) v->pos_ms += passed;
    if (v->info.position_ms != v->seen_ms) {
        v->seen_ms = v->info.position_ms;
        const double off = (double)v->seen_ms - v->pos_ms;
        /* A report is a little old when it arrives: only a real difference
         * moves the tape at once. */
        v->pos_ms += fabs(off) > 700 || !v->info.playing ? off : off * 0.1;
    }
}

void vis_seek(Visualizer *v, double progress, int done) {
    progress = progress < 0 ? 0 : progress > 1 ? 1 : progress;
    v->pos_ms = progress * v->info.duration * 1000.0;
    v->held = !done;
    v->dirty = 1;
    if (!done) return;
    v->pos_at = lv_tick_get();
    if (v->hooks.on_seek) v->hooks.on_seek(v->hooks.ctx, (int64_t)v->pos_ms);
}

/* Something like music: many pitches, louder at the low end. */
static int demo_pcm(Visualizer *v, int frames) {
    static const double level[] = { .62, .74, .70, .55, .66, .58, .40, .52, .61,
                                    .47, .36, .50, .44, .30, .41, .35, .22, .30 };
    enum { N = sizeof level / sizeof level[0] };
    memset(v->pcm, 0, (size_t)frames * 4);
    for (int i = 0; i < N; i++) {
        const double hz = 36.0 * pow(1.38, i), amp = pow(10.0, level[i] * 3 - 3);
        for (int k = 0; k < frames; k++) {
            const double a = 2 * M_PI * hz * k / RATE + i * 1.7;
            v->pcm[2 * k] += (int16_t)(amp * 26000.0 * sin(a));
            v->pcm[2 * k + 1] += (int16_t)(amp * 21000.0 * sin(a + 0.6 + i * 0.3));
        }
    }
    return frames;
}

int vis_read_pcm(Visualizer *v, int frames) {
    if (!v->info.playing) return 0;
    if (frames > VIS_PCM_FRAMES) frames = VIS_PCM_FRAMES;
    return v->demo ? demo_pcm(v, frames)
                   : ui_audio_tap_read(v->pcm, frames, NULL, NULL);
}

/* ------------------------------------------------------------------ */
/* frames                                                              */
/* ------------------------------------------------------------------ */

static void draw_scene(VisScene *s, void *ctx) {
    Visualizer *v = ctx;
    vis_scene_clear(s, C_BG_RGB);
    vis_view(v)->draw(v, s);
}

/* 1 when the picture has to be drawn again. */
static int advance(Visualizer *v, double now) {
    double dt = (now - v->last_frame) / 1000.0;
    v->last_frame = now;
    if (dt < 0.001) dt = 0.001;
    if (dt > 0.12) dt = 0.12;
    int moved = v->demo ? 0 : vis_view(v)->step(v, dt);
    if (v->dirty) moved = 1;
    v->dirty = 0;
    return moved;
}

static void refresh_options(Visualizer *v) {
    VisOptions o = { 0, 1 };
    if (v->hooks.get_options) v->hooks.get_options(v->hooks.ctx, &o);
    if (v->bench_fps >= 0) o.high_fps = v->bench_fps;
    v->options = o;
    /* The GPU scene is called from the main loop; the timer only draws the
     * software picture.  With the screen off it has nothing to do. */
    uint32_t period = v->options.high_fps ? 16 : 33;
    if (v->gpu_active || (v->hooks.display_paused &&
                          v->hooks.display_paused(v->hooks.ctx))) period = 1000;
    if (v->timer && v->timer_period != period) {
        v->timer_period = period;
        lv_timer_set_period(v->timer, period);
    }
}

static void timer_cb(lv_timer_t *t) {
    Visualizer *v = lv_timer_get_user_data(t);
    if (!v->full) return;
    refresh_options(v);
    if (v->gpu_active || v->timer_period == 1000) return;
    refresh_info(v);
    vis_controls_tick(v);
    if (!advance(v, lv_tick_get())) return;
    VisScene s = { .canvas = &v->canvas };
    draw_scene(&s, v);
    vis_canvas_flush(&v->canvas);
}

int visualizer_ui_gpu_frame(Visualizer *v, double now_ms) {
    if (!v || !v->gpu_active || display_is_paused()) return 0;
    if (vis_gpu_context_lost()) {
        /* Suspend and resume made a new context: every picture is gone. */
        vis_show(v, v->mode);
        if (!v->gpu_active) return 0;
    }
    /* The loop calls this every few ms. */
    const double since = now_ms - v->last_frame;
    if (since >= 0 && since < (v->options.high_fps ? 15.0 : 32.0)) return 0;
    refresh_info(v);
    vis_controls_tick(v);
    if (!advance(v, now_ms) && !overlay_tex_visible() && !overlay_tex_parts_stale()) {
        v->idle = 1;
        return 0;
    }
    v->idle = 0;
    return vis_gpu_frame(now_ms, draw_scene, v);
}

/* ------------------------------------------------------------------ */
/* the full-screen layer                                               */
/* ------------------------------------------------------------------ */

void vis_add_part(Visualizer *v, lv_obj_t *obj) {
    if (v->gpu_active) overlay_tex_add_part(obj);
}

static void drop_parts(Visualizer *v) {
    for (uint32_t i = 0; i < lv_obj_get_child_count(v->full); i++)
        overlay_tex_drop(lv_obj_get_child(v->full, (int32_t)i));
}

static void tap_cb(lv_event_t *e) {
    Visualizer *v = lv_event_get_user_data(e);
    uint32_t now = lv_tick_get();
    lv_point_t p = { 0, 0 };
    lv_indev_t *in = lv_event_get_indev(e);
    if (in) lv_indev_get_point(in, &p);
    const int dx = ui_un(p.x - v->last_tap.x), dy = ui_un(p.y - v->last_tap.y);
    if (v->last_tap_ms && now - v->last_tap_ms <= VIS_DOUBLE_TAP_MS &&
        dx * dx + dy * dy <= 70 * 70) {
        vis_leave(v, 0);
        return;
    }
    v->last_tap_ms = now;
    v->last_tap = p;
    vis_controls_show(v, !v->controls.on, 1);
}

static int claim_gpu(Visualizer *v) {
    if (!v->gpu_allowed || gpu_scene_claim(GPU_SCENE_VISUALIZER) != 0) return 0;
    if (vis_gpu_open() != 0) {
        gpu_scene_release(GPU_SCENE_VISUALIZER);
        return 0;
    }
    return 1;
}

static void close_full(Visualizer *v) {
    if (!v->full) return;
    vis_controls_destroy(v);
    drop_parts(v);
    if (vis_view(v)->destroy) vis_view(v)->destroy(v);
    if (v->gpu_active) {
        vis_gpu_close();
        v->gpu_active = 0;
        display_set_gpu_render(0);
        gpu_scene_release(GPU_SCENE_VISUALIZER);
    }
    lv_timer_pause(v->timer);
    vis_canvas_destroy(&v->canvas);
    lv_obj_delete(v->full);
    v->full = NULL;
    v->held = 0;
    memset(&v->scope, 0, sizeof v->scope);
    memset(&v->bars, 0, sizeof v->bars);
    memset(&v->tape, 0, sizeof v->tape);
    if (v->hooks.on_cover) v->hooks.on_cover(v->hooks.ctx, 0);
    if (!display_is_paused()) display_force_redraw();
}

void vis_show(Visualizer *v, int mode) {
    const int keys = v->full && v->controls.on;
    close_full(v);
    v->mode = mode;
    if (v->hooks.on_cover) v->hooks.on_cover(v->hooks.ctx, 1);
    v->full = ui_obj_new(v->screen, 0, 0, UI_SCREEN_W, UI_SCREEN_H);
    lv_obj_set_style_bg_color(v->full, C_BG, 0);
    lv_obj_set_style_bg_opa(v->full, LV_OPA_COVER, 0);
    lv_obj_add_flag(v->full, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(v->full, tap_cb, LV_EVENT_CLICKED, v);
    v->gpu_active = claim_gpu(v);
    if (!v->gpu_active &&
        vis_canvas_init(&v->canvas, v->full, 0, 0, UI_SCREEN_W, UI_SCREEN_H) != 0) {
        close_full(v);
        return;
    }
    v->seen_ms = -1;
    v->pos_at = lv_tick_get();
    refresh_info(v);
    vis_view(v)->build(v);
    vis_controls_build(v);
    if (keys) vis_controls_show(v, 1, 0);   /* changed from the bar: it stays */
    /* The volume popup and messages stay above. */
    lv_obj_move_to_index(v->full, lv_obj_get_index(v->content) + 1);
    if (v->gpu_active) display_set_gpu_render(1);
    v->last_frame = 0;
    v->last_tap_ms = 0;
    v->dirty = 1;
    v->idle = 0;
    refresh_options(v);
    lv_timer_resume(v->timer);
}

void vis_leave(Visualizer *v, int to_chooser) {
    close_full(v);
    if (to_chooser) vis_chooser_open(v, 0);
    else vis_chooser_close(v);
}

/* ------------------------------------------------------------------ */
/* public API                                                          */
/* ------------------------------------------------------------------ */

static void queue_cb(void *ctx) {
    Visualizer *v = ctx;
    vis_leave(v, 0);
    if (v->hooks.on_queue) v->hooks.on_queue(v->hooks.ctx);
}

static void prev_cb(void *c) { Visualizer *v = c; if (v->hooks.on_prev) v->hooks.on_prev(v->hooks.ctx); }
static void toggle_cb(void *c) { Visualizer *v = c; if (v->hooks.on_toggle) v->hooks.on_toggle(v->hooks.ctx); }
static void next_cb(void *c) { Visualizer *v = c; if (v->hooks.on_next) v->hooks.on_next(v->hooks.ctx); }
static void mode_cb(void *c) { Visualizer *v = c; if (v->hooks.on_mode) v->hooks.on_mode(v->hooks.ctx); }

Visualizer *visualizer_ui_create(lv_obj_t *screen, lv_obj_t *content,
                                 const UiFonts *fonts,
                                 const VisualizerHooks *hooks) {
    if (!screen || !content || !fonts) return NULL;
    Visualizer *v = calloc(1, sizeof(*v));
    if (!v) return NULL;
    v->screen = screen;
    v->content = content;
    v->fonts = fonts;
    if (hooks) v->hooks = *hooks;
    v->keys = (UiTransportHooks){ queue_cb, prev_cb, toggle_cb, next_cb, mode_cb, v };
    v->bench_fps = -1;
    v->gpu_allowed = 1;
    vis_spectrum_init(&v->spectrum, RATE);
    v->timer_period = 33;
    v->timer = lv_timer_create(timer_cb, 33, v);
    lv_timer_pause(v->timer);
    return v;
}

void visualizer_ui_open_chooser(Visualizer *v) {
    if (v && !v->full) vis_chooser_open(v, 1);
}

int visualizer_ui_is_open(const Visualizer *v) { return v && (v->page || v->full); }
int visualizer_ui_is_fullscreen(const Visualizer *v) { return v && v->full; }

int visualizer_ui_wants_max_fps(const Visualizer *v) {
    return v && v->full && v->options.high_fps;
}

int visualizer_ui_keep_screen_on(const Visualizer *v) {
    return v && v->full && v->options.keep_screen_on;
}

int visualizer_ui_gpu_active(const Visualizer *v) { return v && v->gpu_active; }
int visualizer_ui_gpu_idle(const Visualizer *v) { return v && v->gpu_active && v->idle; }

void visualizer_ui_set_gpu_allowed(Visualizer *v, int on) {
    if (!v) return;
    v->gpu_allowed = on ? 1 : 0;
    if (!on && v->gpu_active) vis_show(v, v->mode);
}

void visualizer_ui_set_bench_fps(Visualizer *v, int high_fps) {
    if (!v) return;
    v->bench_fps = high_fps < 0 ? -1 : (high_fps ? 1 : 0);
    refresh_options(v);
}

void visualizer_ui_set_demo(Visualizer *v, const char *which) {
    if (!v) return;
    if (!which) which = "";
    vis_leave(v, 0);
    v->demo = 1;
    v->info = (VisPlayback){ .title = "Ghost Rule", .artist = "DECO*27",
        .album = "Ghost", .codec = "FLAC", .format = "96 kHz / 24 bit",
        .duration = 210, .mode = 2, .sample_rate = RATE, .playing = 1 };
    v->pos_ms = 76000;
    if (strstr(which, "chooser")) {
        vis_chooser_open(v, 0);
        return;
    }
    vis_show(v, strstr(which, "fft") || strstr(which, "spectrum") ? VIS_MODE_FFT
              : strstr(which, "tape") ? VIS_MODE_TAPE : VIS_MODE_SCOPE);
    if (!v->full) return;
    for (int i = 0; i < 40; i++) vis_view(v)->step(v, 0.033);
    if (strstr(which, "paused")) {
        v->info.playing = 0;
        for (int i = 0; i < 20; i++) vis_view(v)->step(v, 0.033);
    }
    vis_controls_tick(v);
    if (strstr(which, "keys")) vis_controls_show(v, 1, 0);
    if (!v->gpu_active) {
        VisScene s = { .canvas = &v->canvas };
        draw_scene(&s, v);
        vis_canvas_flush(&v->canvas);
    }
}

void visualizer_ui_close_full(Visualizer *v) {
    if (v && v->full) vis_leave(v, 0);
}

void visualizer_ui_destroy(Visualizer *v) {
    if (!v) return;
    vis_leave(v, 0);
    lv_timer_delete(v->timer);
    free(v);
}
