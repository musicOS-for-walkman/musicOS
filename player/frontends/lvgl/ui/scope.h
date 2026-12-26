/* scope.h - the input oscilloscope + peak meter strip shared by the USB DAC
 * and the Bluetooth receiver pages.
 *
 * Both pages reserve the same 432x190 "input waveform" panel: two envelope
 * traces (L/R), per-channel level meters with peak hold, latchable overload
 * lamps and a window-size label.  The widget owns its 8192-frame PCM buffer
 * and is driven by the page's 33 ms timer; the page only supplies a source
 * callback (or demo mode) and tells it when the stream stopped.
 *
 * The widgets live under the caller's panel: call scope_view_free() before
 * deleting that panel (lv_obj_clean of an ancestor), never after.
 */
#ifndef PLAYER_UI_SCOPE_H
#define PLAYER_UI_SCOPE_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"

/* Plot geometry inside the 432x190 panel. */
#define SCOPE_COLS 208
#define SCOPE_POINTS SCOPE_COLS
#define SCOPE_PLOT_X 12
#define SCOPE_PLOT_Y 32
#define SCOPE_PLOT_W 374
#define SCOPE_PLOT_H 132
#define SCOPE_PCM_FRAMES 8192
#define SCOPE_METER_X 396
#define SCOPE_METER_Y 40
#define SCOPE_METER_W 8
#define SCOPE_METER_H 120
#define SCOPE_METER_GAP 4
#define SCOPE_CLIP_Y 20
#define SCOPE_CLIP_L_X SCOPE_METER_X
#define SCOPE_CLIP_R_X (SCOPE_METER_X + SCOPE_METER_W + SCOPE_METER_GAP)

typedef struct ScopeView ScopeView;

/* Reads interleaved S32 stereo frames.  Returns the frame count, or 0 when
 * the source is idle.  `rate`/`channels` describe the returned window. */
typedef int (*ScopeReadFn)(void *ctx, int32_t *dst, int max_frames,
                           int *rate, int *channels);

ScopeView *scope_view_create(lv_obj_t *panel, const UiFonts *fonts,
                             lv_color_t color_l, lv_color_t color_r);
void scope_view_free(ScopeView *s);

void scope_view_set_source(ScopeView *s, ScopeReadFn read, void *ctx);
/* 1: animate a synthetic waveform instead of reading PCM (host demo). */
void scope_view_set_demo(ScopeView *s, int demo);
/* 0..100 amplitude hint for the synthetic waveform. */
void scope_view_set_level(ScopeView *s, int level);
void scope_view_set_ms(ScopeView *s, int ms);
int  scope_view_ms(const ScopeView *s);

/* Idle drawing: flat traces and meters at -60 dB. */
void scope_view_flat(ScopeView *s);
/* Read one window and repaint.  Call from the page timer while streaming. */
void scope_view_tick(ScopeView *s);

#endif /* PLAYER_UI_SCOPE_H */
