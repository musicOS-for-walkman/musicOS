/* visualizer/view_fft.c - full-screen log-frequency spectrum. */
#include "frontends/lvgl/visualizer/internal.h"
#include "shared/i18n.h"

#include <math.h>
#include <stdio.h>

#define FFT_X 48
#define FFT_Y 90
#define FFT_W 404
#define FFT_H VIS_FFT_H
#define FFT_BOTTOM (FFT_Y + FFT_H)

static uint32_t accent(void) { return vis_rgb(C_ACCENT); }
static uint32_t aqua(void) { return vis_rgb(C_SCOPE_R); }

static int freq_x(double hz) {
    int x = FFT_X + (int)(log(hz / VIS_FMIN) / log(VIS_FMAX / VIS_FMIN) * FFT_W);
    if (x < FFT_X) x = FFT_X;
    if (x > FFT_X + FFT_W) x = FFT_X + FFT_W;
    return x;
}

static int db_y(double db) {
    double frac = vis_db_frac(db);
    return FFT_Y + (int)((1.0 - frac) * FFT_H);
}

static void build_axis(Visualizer *v) {
    static const double hz[4] = {30.0, 100.0, 1000.0, 10000.0};
    static const char *const names[4] = {"30", "100", "1k", "10k"};
    for (int i = 0; i < 4; i++) {
        int x = freq_x(hz[i]);
        v->fft_ui.lbl_axis[i] = ui_label_new(v->full, names[i],
                                             v->fonts->text_xs, C_DIM, x - 20,
                                             VIS_FFT_LABEL_Y);
        ui_label_dot(v->fft_ui.lbl_axis[i], 40, 22, LV_TEXT_ALIGN_CENTER);
    }
    static const char *const db_names[4] = {"0", "-20", "-40", "-60"};
    static const double db_values[4] = {0.0, -20.0, -40.0, -60.0};
    for (int i = 0; i < 4; i++) {
        int y = db_y(db_values[i]) - 9;
        v->fft_ui.lbl_db[i] = ui_label_new(v->full, db_names[i],
                                           v->fonts->text_xs, C_DIM, 0, y);
        ui_label_dot(v->fft_ui.lbl_db[i], 42, 22, LV_TEXT_ALIGN_RIGHT);
    }
}

void vis_fft_build(Visualizer *v) {
    ui_set_hidden(v->lbl_title, 0);
    ui_set_hidden(v->lbl_artist, 0);
    ui_set_hidden(v->lbl_elapsed, 0);
    ui_set_hidden(v->lbl_duration, 0);
    ui_set_hidden(v->bar_bg, 0);
    ui_set_hidden(v->bar_fill, 0);
    vis_spectrum_reset(&v->spectrum);
    build_axis(v);
}

void vis_fft_draw(Visualizer *v, const int16_t *pcm, int frames,
                  int channels, int rate) {
    if (!v || !v->full_open) return;
    VisCanvas *c = &v->canvas;
    vis_spectrum_set_rate(&v->spectrum, rate);
    vis_spectrum_process(&v->spectrum, pcm, frames, channels);

    vis_canvas_fill_vgradient(c, 0, 0, UI_SCREEN_W, UI_SCREEN_H, C_ELEV_RGB,
                              C_BG_RGB);

    /* dB grid */
    for (int i = 0; i <= 6; i++) {
        int y = FFT_Y + FFT_H * i / 6;
        uint32_t line = i == 0 || i == 6 ? 0x34373c : 0x1c1e22;
        vis_canvas_hline(c, FFT_X, FFT_X + FFT_W, y, line);
    }
    const double vlines[3] = {100.0, 1000.0, 10000.0};
    for (int i = 0; i < 3; i++) {
        int x = freq_x(vlines[i]);
        vis_canvas_vline(c, x, FFT_Y, FFT_BOTTOM, 0x1c1e22);
    }
    vis_canvas_vline(c, FFT_X, FFT_Y, FFT_BOTTOM, 0x34373c);
    vis_canvas_vline(c, FFT_X + FFT_W, FFT_Y, FFT_BOTTOM, 0x34373c);

    for (int i = 0; i < VIS_FFT_BANDS; i++) {
        int x = FFT_X + VIS_FFT_X0 + i * (VIS_BAR_W + VIS_BAR_GAP);
        int bw = VIS_BAR_W;
        double db = vis_spectrum_band_db(&v->spectrum, i);
        double frac = vis_db_frac(db);
        int h = (int)(frac * FFT_H);
        if (h < 1) continue;
        int y = FFT_BOTTOM - h;
        double t = (double)i / (VIS_FFT_BANDS - 1);
        uint32_t col = vis_color_lerp(accent(), aqua(), t);
        col = vis_color_lerp(0x2a2118, col, 0.55 + 0.45 * frac);
        vis_canvas_fill_rect(c, x, y, bw, h, col);

        double pdb = vis_spectrum_band_peak_db(&v->spectrum, i);
        if (pdb > -59.0) {
            int py = FFT_BOTTOM - (int)(vis_db_frac(pdb) * FFT_H) - 2;
            if (py < FFT_Y) py = FFT_Y;
            vis_canvas_fill_rect(c, x, py, bw, 2, vis_rgb(C_STRONG));
        }
    }
    vis_canvas_hline(c, FFT_X, FFT_X + FFT_W, FFT_BOTTOM, 0x4a4d52);

    char stat[96];
    if (!v->info.playing) {
        snprintf(stat, sizeof(stat), "%s", TR(STR_VIS_PAUSED_SILENT));
    } else if (vis_spectrum_peak_hz(&v->spectrum) > 1.0) {
        snprintf(stat, sizeof(stat), TR(STR_VIS_PEAK_FMT),
                 (int)lround(vis_spectrum_peak_hz(&v->spectrum)),
                 (int)lround(vis_spectrum_peak_db(&v->spectrum)));
    } else {
        snprintf(stat, sizeof(stat), "— · %d dB",
                 (int)lround(vis_spectrum_level_db(&v->spectrum)));
    }
    vis_set_stat(v, stat);

    char mode[64];
    if (rate % 1000 == 0)
        snprintf(mode, sizeof(mode), TR(STR_VIS_FFT_MODE_INT_FMT), VIS_FFT_BANDS, rate / 1000);
    else
        snprintf(mode, sizeof(mode), TR(STR_VIS_FFT_MODE_FLT_FMT), VIS_FFT_BANDS, rate / 1000.0);
    ui_label_set_if_changed(v->lbl_mode, mode);
}
