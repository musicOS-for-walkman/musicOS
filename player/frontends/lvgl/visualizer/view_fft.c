/* visualizer/view_fft.c - 36 bars, from low to high pitches. */
#include "frontends/lvgl/visualizer/internal.h"
#include "shared/i18n.h"

#include <math.h>

#define HEAD_Y   12
#define HEAD_H   72
#define BARS_Y   (HEAD_Y + HEAD_H)
#define BARS_H   (496 + UI_PANEL_EXTRA)
#define AXIS_GAP 12
#define AXIS_H   24
#define ROOM     6      /* the loudest bar ends this far below the top */

static void layout(Visualizer *v, float open) {
    lv_obj_set_y(v->bars.axis, BARS_Y + BARS_H + AXIS_GAP -
                                   (int)lroundf(open * VIS_ROOM));
}

static void build(Visualizer *v) {
    static const struct { const char *text; int x; } mark[] = {
        { "30", 0 }, { "100", 83 }, { "1k", 241 }, { "10k", 400 },
    };
    const UiFonts *f = v->fonts;
    VisSpectrumView *b = &v->bars;
    b->head = ui_obj_new(v->full, 0, HEAD_Y, UI_SCREEN_W, HEAD_H);
    lv_obj_remove_flag(b->head, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *l = ui_label_new_overflow(b->head, TR(STR_VIS_MODE_FFT), f->text_sm,
                                        C_MUTED, 0, 0);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, UI_MARGIN, 0);
    b->state = ui_label_new_overflow(b->head, "", f->text_xs, C_DIM, 0, 0);
    lv_obj_align(b->state, LV_ALIGN_RIGHT_MID, -UI_MARGIN, 0);
    b->playing_seen = -1;
    b->axis = ui_obj_new(v->full, 0, 0, UI_SCREEN_W, AXIS_H);
    lv_obj_remove_flag(b->axis, LV_OBJ_FLAG_CLICKABLE);
    for (int i = 0; i < 4; i++) {
        l = ui_label_new_overflow(b->axis, mark[i].text, f->text_xs, C_DIM,
                                  UI_MARGIN + mark[i].x - (i ? 30 : 0), 0);
        ui_label_dot_overflow(l, 60, AXIS_H, i ? LV_TEXT_ALIGN_CENTER
                                               : LV_TEXT_ALIGN_LEFT);
    }
    vis_add_part(v, b->head);
    vis_add_part(v, b->axis);
    vis_spectrum_reset(&v->spectrum);
}

static int step(Visualizer *v, double dt) {
    VisSpectrumView *b = &v->bars;
    if (b->playing_seen != v->info.playing) {
        b->playing_seen = v->info.playing;
        lv_label_set_text(b->state, TR(v->info.playing ? STR_VIS_PLAYING
                                                       : STR_VIS_PAUSED));
    }
    int n = vis_read_pcm(v, VIS_FFT_SIZE);
    vis_spectrum_set_rate(&v->spectrum, vis_rate(v));
    vis_spectrum_process(&v->spectrum, v->pcm, n, 2, dt);
    return vis_spectrum_moving(&v->spectrum);
}

static void draw(Visualizer *v, VisScene *s) {
    const float h = BARS_H - VIS_ROOM * (float)v->controls.open / 1000.0f;
    const float pitch = (float)VIS_WIDE / VIS_FFT_BANDS;
    const float w = roundf(pitch * 0.68f);
    for (int i = 0; i < VIS_FFT_BANDS; i++) {
        const float x = UI_MARGIN + roundf((float)i * pitch);
        const uint32_t rgb = vis_color_lerp(C_ACCENT_RGB, C_SCOPE_R_RGB,
                                            (double)i / (VIS_FFT_BANDS - 1));
        float up = (float)vis_db_frac(vis_spectrum_band_db(&v->spectrum, i)) *
                   (h - ROOM);
        if (up < 2) up = 2;
        const float y = BARS_Y + h - up;
        vis_scene_rect(s, x, y, w, up, rgb, 0.75f, 0.06f);
        vis_scene_rect(s, x, y, w, up < 3 ? up : 3, rgb, 1, 1);
        float mark = (float)vis_db_frac(vis_spectrum_band_peak_db(&v->spectrum, i));
        if (mark < 0.01f) continue;
        float my = BARS_Y + h - mark * (h - ROOM) - 7;
        vis_scene_rect(s, x, my < BARS_Y ? BARS_Y : my, w, 2, C_STRONG_RGB, 0.8f, 0.8f);
    }
}

const VisView vis_spectrum_view = { build, NULL, layout, step, draw };
