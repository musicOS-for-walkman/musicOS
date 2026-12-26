/* visualizer/internal.h - private surface shared by the three views. */
#ifndef PLAYER_VISUALIZER_INTERNAL_H
#define PLAYER_VISUALIZER_INTERNAL_H

#include "frontends/lvgl/visualizer/visualizer.h"
#include "frontends/lvgl/visualizer/canvas.h"
#include "frontends/lvgl/visualizer/levels.h"
#include "frontends/lvgl/visualizer/spectrum.h"

#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#include <stdint.h>

#define VIS_PCM_FRAMES 32768
#define VIS_DOUBLE_TAP_MS 420

/* Common full-screen footer and the three scene areas, derived from the panel
 * profile.  At 800 px these are exactly the historical 664/700/730/740/770. */
#define VIS_FOOTER_TITLE_Y  (UI_SCREEN_H - 136)
#define VIS_FOOTER_ARTIST_Y (UI_SCREEN_H - 100)
#define VIS_FOOTER_BAR_Y    (UI_SCREEN_H - 70)
#define VIS_FOOTER_TIME_Y   (UI_SCREEN_H - 60)
#define VIS_FOOTER_HINT_Y   (UI_SCREEN_H - 30)

/* Scope: the two VU panels keep their 48 px bottom margin. */
#define VIS_SCOPE_DIVIDER_Y 470
#define VIS_SCOPE_TRACK_Y   (UI_SCREEN_H - 36)
#define VIS_VU_Y            504

/* FFT plot: 90 px top margin, the footer starts 190 px above the bottom, and
 * the axis labels sit 16 px under the plot. */
#define VIS_FFT_H           (UI_SCREEN_H - 280)
#define VIS_FFT_LABEL_Y     (90 + VIS_FFT_H + 16)

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

typedef struct {
    double vu_db[2];       /* smoothed AVG level, -20..+3 dB */
    double vu_peak_db[2];  /* peak hold, falls 0.9 dB/s */
    uint32_t last_ms;
} VisScopeState;

typedef struct {
    lv_obj_t *lbl_axis[4];
    lv_obj_t *lbl_db[4];
} VisFftState;

typedef struct {
    VisCanvas land;      /* 800x480 landscape scene, baked text included */
    double angle[2];
    double progress;     /* smoothed for the pack radii */
    float level_db[2];
    float peak_hold_db[2];
    uint32_t hint_until;
} VisTapeState;

struct Visualizer {
    const UiFonts *fonts;
    VisualizerHooks hooks;
    lv_obj_t *screen;

    lv_obj_t *chooser;
    int chooser_open;
    lv_obj_t *full;
    int full_open;
    VisCanvas canvas;

    int mode;
    int demo;
    VisOptions options;
    /* >= 0: force high_fps for --bench-visualizer; -1 uses the settings hook. */
    int bench_fps;
    /* GPU FFT scene: the surface is ours while full-screen. */
    int gpu_active;
    int gpu_allowed;
    uint32_t demo_ms;
    uint32_t last_tick_ms;
    uint32_t last_tap_ms;
    lv_point_t last_tap;
    lv_timer_t *timer;
    uint32_t timer_period;

    /* Common top bar and footer.  The tape view hides the footer title /
     * progress and uses its cassette label and tape counter instead. */
    lv_obj_t *lbl_mode;
    lv_obj_t *lbl_stat;
    lv_obj_t *lbl_title;
    lv_obj_t *lbl_artist;
    lv_obj_t *lbl_elapsed;
    lv_obj_t *lbl_duration;
    lv_obj_t *lbl_hint;
    lv_obj_t *bar_bg;
    lv_obj_t *bar_fill;

    VisPlayback info;
    uint32_t info_ms;
    int last_rate;
    char stat[96];

    VisScopeState scope;
    VisFftState fft_ui;
    VisTapeState tape;
    VisSpectrum spectrum;

    int16_t pcm[VIS_PCM_FRAMES * 2];
};

/* ---- ui.c ---- */
void vis_full_build(Visualizer *v);
void vis_full_destroy(Visualizer *v);
void vis_update_footer(Visualizer *v);
void vis_set_stat(Visualizer *v, const char *text);
int  vis_demo_pcm(Visualizer *v, int16_t *dst, int max_frames, int rate);

/* ---- view_scope.c ---- */
void vis_scope_build(Visualizer *v);
void vis_scope_draw(Visualizer *v, const int16_t *pcm, int frames,
                    int channels, int rate);

/* ---- view_fft.c ---- */
void vis_fft_build(Visualizer *v);
void vis_fft_draw(Visualizer *v, const int16_t *pcm, int frames,
                  int channels, int rate);

/* ---- gpu_fft.c ---- */
int  vis_gpu_fft_init(Visualizer *v);
void vis_gpu_fft_shutdown(Visualizer *v);
int  vis_gpu_fft_frame(Visualizer *v, double now_ms);

/* ---- view_tape.c ---- */
void vis_tape_build(Visualizer *v);
void vis_tape_draw(Visualizer *v, const int16_t *pcm, int frames,
                   int channels, int rate, double dt);

#endif /* PLAYER_VISUALIZER_INTERNAL_H */
