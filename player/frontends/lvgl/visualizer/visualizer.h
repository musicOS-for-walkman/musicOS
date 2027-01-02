/* visualizer/visualizer.h - three ways to watch the music.
 *
 * The "Visualizer" tile opens a page with a card for each view.  A view covers
 * the whole screen.  One tap brings out the controls (back, the three views,
 * the position in the song, the playback buttons); they leave after a few
 * seconds without a touch.  A double tap leaves for the player.
 *
 * Playback goes on underneath: a visualizer shows the current stream and is
 * not a player mode.  It never touches ALSA, it reads the writer-side tap.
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
    char album[128];
    char codec[16];         /* FLAC */
    char format[48];        /* 96 kHz / 24 bit */
    int64_t position_ms;    /* as last reported, not guessed */
    int duration;           /* s */
    int playing;
    int mode;               /* see ui_transport_set_mode() */
    int sample_rate;
} VisPlayback;

typedef struct {
    int high_fps;       /* no 30 fps cap */
    int keep_screen_on; /* suppress dim/screen-off while full-screen */
} VisOptions;

typedef struct {
    void (*get_playback)(void *ctx, VisPlayback *out);
    /* The page with the three cards opened or closed. */
    void (*on_page)(void *ctx, int open);
    /* A view covers everything: 1 before it opens, 0 after it closed.  What is
     * below can stop drawing. */
    void (*on_cover)(void *ctx, int covered);
    /* 1 while the display is paused (screen off). */
    int (*display_paused)(void *ctx);
    /* Current display/visualizer options from the settings page. */
    void (*get_options)(void *ctx, VisOptions *out);
    void (*on_toggle)(void *ctx);
    void (*on_prev)(void *ctx);
    void (*on_next)(void *ctx);
    void (*on_mode)(void *ctx);
    void (*on_queue)(void *ctx);    /* called after the visualizer has closed */
    void (*on_seek)(void *ctx, int64_t position_ms);
    void *ctx;
} VisualizerHooks;

/* `screen` is the LVGL screen root: a view must cover the status bar.
 * `content` is the page layer below it. */
Visualizer *visualizer_ui_create(lv_obj_t *screen, lv_obj_t *content,
                                 const UiFonts *fonts,
                                 const VisualizerHooks *hooks);
void visualizer_ui_open_chooser(Visualizer *v);
/* 1 while the chooser or the full-screen layer is visible. */
int visualizer_ui_is_open(const Visualizer *v);
int visualizer_ui_is_fullscreen(const Visualizer *v);
int visualizer_ui_wants_max_fps(const Visualizer *v);
int visualizer_ui_keep_screen_on(const Visualizer *v);
/* Close the view and the page behind it (e.g. before opening a global modal
 * that must be visible).  No-op when not full-screen. */
void visualizer_ui_close_full(Visualizer *v);
void visualizer_ui_destroy(Visualizer *v);

/* Deterministic --dump states: "chooser", "scope", "fft"/"spectrum", "tape",
 * with "-keys" for the controls and "-paused".  Synthetic PCM, one picture that
 * stands still; never used by the live UI. */
void visualizer_ui_set_demo(Visualizer *v, const char *which);

/* --bench-visualizer only: force the 30 fps cap on/off regardless of the
 * settings page (high_fps < 0 restores the settings-driven value). */
void visualizer_ui_set_bench_fps(Visualizer *v, int high_fps);

/* 1 while a view draws on the GPU, and the per-frame tick the app loop calls
 * then.  Returns 1 when a frame was presented. */
int  visualizer_ui_gpu_active(const Visualizer *v);
/* 1 while the picture stands still: the loop can look less often. */
int  visualizer_ui_gpu_idle(const Visualizer *v);
int  visualizer_ui_gpu_frame(Visualizer *v, double now_ms);
/* --dump and the host harness must keep the software canvas. */
void visualizer_ui_set_gpu_allowed(Visualizer *v, int on);

#endif /* PLAYER_VISUALIZER_H */
