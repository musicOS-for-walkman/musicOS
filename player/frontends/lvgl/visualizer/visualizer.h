/* visualizer/visualizer.h - full-screen audio visualizer page.
 *
 * The main-menu "可视化" tile opens a small chooser.  Picking a mode enters a
 * full-screen overlay that covers the global status bar.  The overlay has no
 * controls and no page stack: the only touch gesture it accepts is a
 * double-tap, which returns to the player.  Playback continues underneath, so
 * the visualizer is a view of the current stream, not a player mode.
 *
 * The page never touches ALSA.  It reads the writer-side tap
 * (audio_read_pcm_stereo()) and draws into one software canvas.
 */
#ifndef PLAYER_VISUALIZER_H
#define PLAYER_VISUALIZER_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"

typedef struct Visualizer Visualizer;

typedef enum {
    VIS_MODE_SCOPE = 0,
    VIS_MODE_FFT,
    VIS_MODE_TAPE,
    VIS_MODE_COUNT
} VisualizerMode;

typedef struct {
    char title[128];
    char artist[128];
    int elapsed;
    int duration;
    int playing;
    int sample_rate;
} VisPlayback;

typedef struct {
    int high_fps;       /* no 30 fps cap */
    int keep_screen_on; /* suppress dim/screen-off while full-screen */
} VisOptions;

typedef struct {
    /* Called before the chooser/full-screen layer needs playback metadata. */
    void (*get_playback)(void *ctx, VisPlayback *out);
    /* Full-screen entered/left.  ui.c uses these for the entry toast; `mode`
     * is a VisualizerMode, so the tape view can use its own landscape
     * banner instead of a portrait toast. */
    void (*on_enter)(void *ctx, int mode);
    void (*on_exit)(void *ctx, int mode);
    /* 1 while the display is paused (screen off); skip canvas work then. */
    int (*display_paused)(void *ctx);
    /* Current display/visualizer options from the settings page. */
    void (*get_options)(void *ctx, VisOptions *out);
    void *ctx;
} VisualizerHooks;

/* `screen` is the LVGL screen root: the visualizer must cover the status bar. */
Visualizer *visualizer_ui_create(lv_obj_t *screen, const UiFonts *fonts,
                                 const VisualizerHooks *hooks);
void visualizer_ui_open_chooser(Visualizer *v);
/* 1 while the chooser or the full-screen layer is visible. */
int visualizer_ui_is_open(const Visualizer *v);
int visualizer_ui_is_fullscreen(const Visualizer *v);
int visualizer_ui_wants_max_fps(const Visualizer *v);
int visualizer_ui_keep_screen_on(const Visualizer *v);
/* Close the full-screen layer (e.g. before opening a global modal that must
 * be visible).  No-op when not full-screen. */
void visualizer_ui_close_full(Visualizer *v);
void visualizer_ui_destroy(Visualizer *v);

/* Deterministic --dump states: "scope", "fft"/"spectrum", "tape".  Opens the
 * full-screen layer with synthetic PCM and one fixed frame; never used by the
 * live UI. */
void visualizer_ui_set_demo(Visualizer *v, const char *which);

/* --bench-visualizer only: force the 30 fps cap on/off regardless of the
 * settings page (high_fps < 0 restores the settings-driven value). */
void visualizer_ui_set_bench_fps(Visualizer *v, int high_fps);

/* GPU FFT scene: 1 while it owns the whole surface, and the per-frame tick
 * the app loop calls when it does.  Returns 1 when a frame was presented. */
int  visualizer_ui_gpu_active(const Visualizer *v);
int  visualizer_ui_gpu_frame(Visualizer *v, double now_ms);
/* --dump and the host harness must keep the software canvas. */
void visualizer_ui_set_gpu_allowed(Visualizer *v, int on);

#endif /* PLAYER_VISUALIZER_H */
