/* visualizer/internal.h - private surface shared by the page, the controls and
 * the three views. */
#ifndef PLAYER_VISUALIZER_INTERNAL_H
#define PLAYER_VISUALIZER_INTERNAL_H

#include "frontends/lvgl/visualizer/visualizer.h"
#include "frontends/lvgl/visualizer/canvas.h"
#include "frontends/lvgl/visualizer/cassette.h"
#include "frontends/lvgl/visualizer/levels.h"
#include "frontends/lvgl/visualizer/scene.h"
#include "frontends/lvgl/visualizer/spectrum.h"

#include "frontends/lvgl/ui/overlay_tex.h"
#include "frontends/lvgl/ui/ui_geometry.h"
#include "frontends/lvgl/ui/ui_motion.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_transport.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#include <stddef.h>
#include <stdint.h>

#define VIS_PCM_FRAMES 19200       /* 0.1 s at 192 kHz; the spectrum needs 8192 */
#define VIS_DOUBLE_TAP_MS 420
#define VIS_WIDE (UI_SCREEN_W - 2 * UI_MARGIN)

/* The controls: a bar that comes down, the song at the bottom, and the
 * buttons that come up below it. */
#define VIS_BAR_H    96            /* top bar, and the bottom bar sideways */
#define VIS_ROOM     84            /* what the song gives to the buttons */
#define VIS_SONG_H   112
#define VIS_SONG_Y   UI_FROM_BOTTOM(UI_MARGIN + VIS_SONG_H)

#define VIS_WAVE_STEP 2
#define VIS_WAVE_N    (VIS_WIDE / VIS_WAVE_STEP + 1)

typedef struct {
    lv_obj_t *right, *names, *values, *db[2];
    float wave[2][VIS_WAVE_N];     /* the last one stays while it sinks */
    double amp;
    double level[2], mark[2], wait[2];     /* dB, dB, s */
    uint32_t text_ms;
} VisScopeView;

typedef struct {
    lv_obj_t *head, *state, *axis;
    int playing_seen;
} VisSpectrumView;

typedef struct {
    Cassette cassette;
    VisCanvas canvas[3];           /* texts: above the band, below it, time */
    VisImage text[3];
    char label[400];
    double at;                     /* where the tape is, 0..1 */
    double from, to, u, secs;      /* winding while secs > 0 */
    double speed;                  /* 0..1, wheels starting and stopping */
    double ink;                    /* label opacity */
    float turn[2];
    int second;
    int busy;
} VisTapeView;

typedef struct {
    lv_obj_t *top, *song, *buttons;    /* song: NULL in the cassette view */
    lv_obj_t *title, *credit;
    lv_obj_t *seek, *fill, *thumb, *now, *left;
    int seek_w;
    UiTransport transport;
    int on;                        /* asked for */
    int open;                      /* 0..1000, on its way */
    int shrink;                    /* 0..1000, the cassette making room */
    int second, mode, playing;
    char shown[400];
} VisControls;

struct Visualizer {
    const UiFonts *fonts;
    VisualizerHooks hooks;
    UiTransportHooks keys;
    lv_obj_t *screen;              /* the root: above the status bar */
    lv_obj_t *content;             /* the pages */

    lv_obj_t *page;                /* the chooser */
    VisCanvas preview[3];
    lv_obj_t *full;
    VisCanvas canvas;              /* without the GPU */

    int mode;
    int demo;
    VisOptions options;
    int bench_fps;                 /* >= 0: forced by --bench-visualizer */
    int gpu_active;
    int gpu_allowed;
    int dirty;                     /* something outside the view changed */
    int idle;                      /* nothing moved in the last frame */
    double last_frame;
    uint32_t last_tap_ms;
    lv_point_t last_tap;
    lv_timer_t *timer;
    uint32_t timer_period;

    VisPlayback info;
    int64_t seen_ms;               /* last position the service sent */
    double pos_ms;                 /* and where the song is now */
    uint32_t pos_at;
    int held;                      /* a finger drags the position */

    VisControls controls;
    VisScopeView scope;
    VisSpectrumView bars;
    VisTapeView tape;
    VisSpectrum spectrum;

    int16_t pcm[VIS_PCM_FRAMES * 2];
};

/* One view.  `open` is 0..1, how far the controls are out. */
typedef struct {
    void (*build)(Visualizer *v);
    void (*destroy)(Visualizer *v);
    void (*layout)(Visualizer *v, float open);
    int  (*step)(Visualizer *v, double dt);    /* 1: the picture changed */
    void (*draw)(Visualizer *v, VisScene *s);
} VisView;

extern const VisView vis_scope_view, vis_spectrum_view, vis_tape_view;

/* ---- ui.c ---- */
const VisView *vis_view(const Visualizer *v);
int    vis_read_pcm(Visualizer *v, int frames);   /* newest samples in v->pcm */
int    vis_rate(const Visualizer *v);
double vis_progress(const Visualizer *v);         /* 0..1 */
void   vis_seek(Visualizer *v, double progress, int done);
void   vis_show(Visualizer *v, int mode);
void   vis_leave(Visualizer *v, int to_chooser);
void   vis_add_part(Visualizer *v, lv_obj_t *obj);

/* ---- controls.c ---- */
void vis_controls_build(Visualizer *v);
void vis_controls_destroy(Visualizer *v);
void vis_controls_show(Visualizer *v, int on, int animate);
void vis_controls_tick(Visualizer *v);            /* texts, and hides them */
void vis_time_text(char *out, size_t cap, int seconds, int left);

/* ---- chooser.c ---- */
void vis_chooser_open(Visualizer *v, int animate);
void vis_chooser_close(Visualizer *v);

#endif /* PLAYER_VISUALIZER_INTERNAL_H */
