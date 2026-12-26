/* visualizer/view_scope.c - the older SPECTRA layout: dual scope strips and
 * two VU panels (AVG fill + peak hold).
 *
 * This intentionally follows visualizer/spectra_ui.c rather than the small
 * 432x190 input strip in ui/scope.c.  The geometry below is the 480x800
 * portrait layout of the standalone app: two 432x175 scope panels, a section
 * divider, and two 210x248 VU panels.  All text is baked into the one canvas,
 * so a frame is a single image and there are no per-label widgets to move.
 */
#include "frontends/lvgl/visualizer/internal.h"
#include "shared/i18n.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define SCOPE_X 24
#define SCOPE_W 432
#define SCOPE_H 175
#define SCOPE_L_Y 64
#define SCOPE_R_Y 269
#define SCOPE_HEAD 28
#define SCOPE_PLOT_TOP 34
#define SCOPE_PLOT_BOTTOM 146
#define SCOPE_TIME_Y 151

#define VU_Y VIS_VU_Y
#define VU_L_X 24
#define VU_R_X 246
#define VU_W 210
#define VU_H (248 + UI_PANEL_EXTRA)
#define VU_TRACK_X 43
#define VU_TRACK_W 28
#define VU_TRACK_TOP 94
#define VU_TRACK_BOTTOM (200 + UI_PANEL_EXTRA)

static uint32_t c_ink(void) { return vis_rgb(C_STRONG); }
static uint32_t c_muted(void) { return vis_rgb(C_MUTED); }
static uint32_t c_dim(void) { return vis_rgb(C_DIM); }
static uint32_t c_amber(void) { return vis_rgb(C_ACCENT); }
static uint32_t c_aqua(void) { return vis_rgb(C_SCOPE_R); }
static uint32_t c_red(void) { return vis_rgb(C_WARN); }

static double pcm_norm(int16_t v) {
    double x = (double)v / 32768.0;
    if (x > 1.0) x = 1.0;
    if (x < -1.0) x = -1.0;
    return x;
}

static double vu_fraction(double db) {
    static const double dbv[] = { -20, -10, -5, -3, 0, 3 };
    static const double atv[] = { 0.00, 0.28, 0.52, 0.63, 0.83, 1.00 };
    if (db <= dbv[0]) return 0;
    if (db >= dbv[5]) return 1;
    for (int i = 0; i < 5; i++) {
        if (db >= dbv[i] && db <= dbv[i + 1]) {
            double t = (db - dbv[i]) / (dbv[i + 1] - dbv[i]);
            return atv[i] + (atv[i + 1] - atv[i]) * t;
        }
    }
    return 0;
}

/* Panel surfaces follow the palette: the ink above them is themed, so a
 * hard-coded near-black panel turned the light theme into black-on-black
 * (2026-11-24 review MNT-03 ⑤). */
static uint32_t c_panel(void) { return C_BG_RGB; }
static uint32_t c_panel_line(void) { return C_LINE_RGB; }

static void draw_panel_bg(VisCanvas *c, int x, int y, int w, int h,
                          uint32_t accent) {
    vis_canvas_fill_rect(c, x, y, w, h, c_panel());
    vis_canvas_rect(c, x, y, w, h, c_panel_line());
    vis_canvas_fill_rect(c, x, y, 2, h, accent);
}

static void draw_scope_grid(VisCanvas *c, int x, int y, int ch) {
    uint32_t accent = ch == 0 ? c_amber() : c_aqua();
    int top = y + SCOPE_PLOT_TOP;
    int bottom = y + SCOPE_PLOT_BOTTOM;
    for (int i = 0; i <= 10; i++) {
        int xx = x + (int)((double)i / 10 * (SCOPE_W - 1));
        vis_canvas_vline(c, xx, top, bottom,
                         i == 5 ? c_panel_line() : C_LINE_SOFT_RGB);
    }
    for (int i = 0; i <= 4; i++) {
        int yy = top + (int)((double)i / 4 * (bottom - top));
        vis_canvas_hline(c, x, x + SCOPE_W - 1, yy,
                         i == 2 ? c_panel_line() : C_LINE_SOFT_RGB);
    }
    int tx = x + SCOPE_W / 2;
    vis_canvas_fill_rect(c, tx - 2, top, 5, 2, accent);
    for (int i = 0; i < 5; i++)
        vis_canvas_hline(c, tx - i, tx + i, top - i, accent);
}

static void draw_scope_trace(VisCanvas *c, int x, int y, int ch,
                             const int16_t *pcm, int frames, int channels,
                             int window) {
    int top = y + SCOPE_PLOT_TOP;
    int bottom = y + SCOPE_PLOT_BOTTOM;
    int mid = (top + bottom) / 2;
    double scale = (bottom - top) * 0.46;
    uint32_t col = ch == 0 ? c_amber() : c_aqua();
    if (frames <= 0 || window <= 0) {
        vis_canvas_hline(c, x + 1, x + SCOPE_W - 2, mid, col);
        return;
    }
    /* Fixed 20 ms (or the tap's capacity) axis: the newest sample is at the
     * right edge.  If the ring has not filled yet, the left part is empty and
     * the trace enters from the right instead of stretching the time base. */
    int base = frames - window;
    for (int px = 0; px < SCOPE_W - 1; px++) {
        int a = base + (int)((int64_t)px * window / (SCOPE_W - 1));
        int b = base + (int)((int64_t)(px + 1) * window / (SCOPE_W - 1));
        if (b <= 0) {
            vis_canvas_px(c, x + px, mid, 0x2a2d31);
            continue;
        }
        if (a < 0) a = 0;
        if (b <= a) b = a + 1;
        if (b > frames) b = frames;
        if (a >= b) {
            vis_canvas_px(c, x + px, mid, 0x2a2d31);
            continue;
        }
        int src = channels == 1 ? 0 : ch;
        int16_t mn = pcm[a * channels + src];
        int16_t mx = mn;
        for (int i = a + 1; i < b; i++) {
            int16_t v = pcm[i * channels + src];
            if (v < mn) mn = v;
            if (v > mx) mx = v;
        }
        int y0 = mid - (int)(pcm_norm(mx) * scale);
        int y1 = mid - (int)(pcm_norm(mn) * scale);
        if (y0 < top) y0 = top;
        if (y1 > bottom) y1 = bottom;
        if (y1 < y0) { int t = y0; y0 = y1; y1 = t; }
        vis_canvas_vline(c, x + px, y0, y1, col);
    }
}

static void draw_vu_scale(VisText *t, const UiFonts *fonts, int x, int panel_y) {
    int top = panel_y + VU_TRACK_TOP;
    int bottom = panel_y + VU_TRACK_BOTTOM;
    static const struct { double db; const char *label; } scale[] = {
        { -20, "-20" }, { -10, "-10" }, { -5, "-5" },
        { 0, "0" }, { 3, "+3" }
    };
    for (int i = 0; i < 5; i++) {
        double fr = scale[i].db == 0 ? 0.80 : vu_fraction(scale[i].db);
        int sy = bottom - (int)(fr * (bottom - top)) - 9;
        vis_text_draw(t, fonts->text_xs, c_dim(), x + 4, sy, 34,
                      scale[i].label, LV_TEXT_ALIGN_RIGHT);
    }
}

static void draw_vu_panel(VisCanvas *c, VisText *t, const UiFonts *fonts,
                          int x, int panel_y, int ch, double avg, double peak) {
    uint32_t accent = ch == 0 ? c_amber() : c_aqua();
    const char *name = ch == 0 ? "VU L" : "VU R";

    draw_panel_bg(c, x, panel_y, VU_W, VU_H, accent);
    int track_x = x + VU_TRACK_X;
    int top = panel_y + VU_TRACK_TOP;
    int bottom = panel_y + VU_TRACK_BOTTOM;
    int h = bottom - top;

    vis_canvas_fill_rect(c, track_x, top, VU_TRACK_W, h, 0x101113);
    vis_canvas_rect(c, track_x, top, VU_TRACK_W, h, 0x24262a);

    double f = vu_fraction(avg);
    int fill_h = (int)(f * h);
    int fill_y = bottom - fill_h;
    if (fill_h > 0) {
        vis_canvas_fill_rect(c, track_x + 1, fill_y, VU_TRACK_W - 2, fill_h,
                             accent);
        int red_h = fill_h < 8 ? fill_h : 8;
        vis_canvas_fill_rect(c, track_x + 1, bottom - red_h,
                             VU_TRACK_W - 2, red_h, c_red());
        for (int sy = bottom - 7; sy >= top; sy -= 7)
            vis_canvas_fill_rect_blend(c, track_x + 1, sy,
                                       VU_TRACK_W - 2, 1, C_TRACK_RGB, 190);
    }

    double pf = vu_fraction(peak);
    int cap_top = top + 2;
    int cap_bottom = bottom - 2;
    int py = cap_bottom - (int)(pf * (cap_bottom - cap_top));
    vis_canvas_fill_rect(c, track_x - 6, py, VU_TRACK_W + 12, 2, c_ink());
    vis_canvas_fill_rect(c, track_x + VU_TRACK_W + 5, py - 3, 4, 7, accent);
    int ay = cap_bottom - (int)(f * (cap_bottom - cap_top));
    vis_canvas_fill_rect(c, track_x - 6, ay - 3, 3, 7, accent);

    char num[24], pk[32];
    snprintf(num, sizeof(num), "%+05.1f", avg);
    snprintf(pk, sizeof(pk), "%+05.1f dB", peak);

    vis_text_draw(t, fonts->text_sm, c_muted(), x + 13, panel_y + 8, 120,
                  name, LV_TEXT_ALIGN_LEFT);
    vis_text_draw(t, fonts->text_xs, c_dim(), x + 110, panel_y + 9, 88,
                  "AVG dB", LV_TEXT_ALIGN_RIGHT);
    vis_text_draw(t, fonts->text_xl, c_ink(), x + 44, panel_y + 32, 152,
                  num, LV_TEXT_ALIGN_LEFT);

    vis_text_draw(t, fonts->text_xs, c_dim(), x + 82, panel_y + 112, 110,
                  "AVG FILL", LV_TEXT_ALIGN_LEFT);
    vis_text_draw(t, fonts->text_xs, c_dim(), x + 82, panel_y + 176, 110,
                  "PK HOLD", LV_TEXT_ALIGN_LEFT);

    vis_canvas_hline(c, x + 12, x + VU_W - 13, panel_y + VU_H - 32, 0x1c1e22);
    vis_text_draw(t, fonts->text_xs, c_dim(), x + 13, panel_y + VU_H - 28, 30,
                  "PK", LV_TEXT_ALIGN_LEFT);
    vis_text_draw(t, fonts->text_xs, c_ink(), x + 90, panel_y + VU_H - 28, 106,
                  pk, LV_TEXT_ALIGN_RIGHT);

    draw_vu_scale(t, fonts, x, panel_y);
}

void vis_scope_build(Visualizer *v) {
    ui_set_hidden(v->lbl_title, 1);
    ui_set_hidden(v->lbl_artist, 1);
    ui_set_hidden(v->lbl_elapsed, 1);
    ui_set_hidden(v->lbl_duration, 1);
    ui_set_hidden(v->lbl_hint, 1);
    ui_set_hidden(v->bar_bg, 1);
    ui_set_hidden(v->bar_fill, 1);
    v->scope.vu_db[0] = v->scope.vu_db[1] = -20.0;
    v->scope.vu_peak_db[0] = v->scope.vu_peak_db[1] = -20.0;
    v->scope.last_ms = 0;
}

void vis_scope_draw(Visualizer *v, const int16_t *pcm, int frames,
                    int channels, int rate) {
    if (!v || !v->full_open) return;
    VisCanvas *c = &v->canvas;
    const UiFonts *fonts = v->fonts;

    /* The fullscreen backdrop and its frame follow the palette.  With the dark
     * constants hard-coded, the light theme drew dark ink on a near-black page
     * (2026-11-26 review P1-06). */
    vis_canvas_fill_vgradient(c, 0, 0, UI_SCREEN_W, UI_SCREEN_H, C_ELEV_RGB,
                              C_BG_RGB);
    vis_canvas_rect(c, 14, 14, UI_SCREEN_W - 28, UI_SCREEN_H - 22, C_LINE_RGB);
    vis_canvas_hline(c, 14, 24, 14, c_amber());
    vis_canvas_vline(c, 14, 14, 24, c_amber());

    int window = rate / 50; /* 20 ms, or what the tap can hold */
    if (window > VIS_PCM_FRAMES) window = VIS_PCM_FRAMES;
    if (window < 1) window = 1;
    int ms = (int)((int64_t)window * 1000 / rate);
    if (ms < 1) ms = 1;

    for (int ch = 0; ch < 2; ch++) {
        int y = ch == 0 ? SCOPE_L_Y : SCOPE_R_Y;
        uint32_t accent = ch == 0 ? c_amber() : c_aqua();
        draw_panel_bg(c, SCOPE_X, y, SCOPE_W, SCOPE_H, accent);
        vis_canvas_hline(c, SCOPE_X, SCOPE_X + SCOPE_W - 1,
                         y + SCOPE_HEAD - 1, C_LINE_RGB);
        draw_scope_grid(c, SCOPE_X, y, ch);
        draw_scope_trace(c, SCOPE_X, y, ch, pcm, frames, channels, window);
    }

    vis_canvas_hline(c, SCOPE_X, UI_SCREEN_W - SCOPE_X, VIS_SCOPE_DIVIDER_Y, 0x1c1e22);
    vis_canvas_hline(c, SCOPE_X, 47, VIS_SCOPE_DIVIDER_Y, c_amber());
    int section_top = VIS_SCOPE_DIVIDER_Y + 7;
    int section_dot_top = section_top + (lv_font_get_line_height(fonts->text_xs) - 4) / 2;
    vis_canvas_fill_rect(c, 36, section_dot_top, 4, 4, c_amber());

    VisLevels lv;
    int vu_n = rate / 20;
    if (vu_n > frames) vu_n = frames;
    if (vu_n < 1) vu_n = 0;
    const int16_t *vu_pcm = pcm;
    if (vu_n > 0 && frames > vu_n)
        vu_pcm = pcm + (size_t)(frames - vu_n) * channels;
    vis_pcm_levels(vu_pcm, vu_n, channels, &lv);

    uint32_t now = lv_tick_get();
    int first = v->scope.last_ms == 0;
    double dt = first ? 0.016 : (double)(now - v->scope.last_ms) / 1000.0;
    if (dt < 0.001) dt = 0.016;
    if (dt > 0.2) dt = 0.2;
    v->scope.last_ms = now;

    for (int ch = 0; ch < 2; ch++) {
        double target = v->info.playing ? vis_lin_to_db(lv.rms[ch]) : -20.0;
        if (target > 3.0) target = 3.0;
        if (target < -20.0) target = -20.0;
        if (first) {
            v->scope.vu_db[ch] = target;
            v->scope.vu_peak_db[ch] = target;
        } else {
            double a = 1.0 - exp(-dt * 8.0);
            v->scope.vu_db[ch] += (target - v->scope.vu_db[ch]) * a;
            if (v->scope.vu_db[ch] > v->scope.vu_peak_db[ch])
                v->scope.vu_peak_db[ch] = v->scope.vu_db[ch];
            else
                v->scope.vu_peak_db[ch] -= dt * 0.9;
        }
        if (v->scope.vu_peak_db[ch] < -20.0) v->scope.vu_peak_db[ch] = -20.0;
        if (v->scope.vu_db[ch] < -20.0) v->scope.vu_db[ch] = -20.0;
        if (v->scope.vu_db[ch] > 3.0) v->scope.vu_db[ch] = 3.0;
    }

    VisText text;
    vis_text_begin(c, &text);

    int head_title_h = lv_font_get_line_height(fonts->text_sm);
    int head_meta_h = lv_font_get_line_height(fonts->text_xs);
    int title_top = (SCOPE_HEAD - head_title_h) / 2;
    int meta_top = (SCOPE_HEAD - head_meta_h) / 2;
    int dot_top = (SCOPE_HEAD - 4) / 2;
    for (int ch = 0; ch < 2; ch++) {
        int y = ch == 0 ? SCOPE_L_Y : SCOPE_R_Y;
        uint32_t accent = ch == 0 ? c_amber() : c_aqua();
        vis_canvas_fill_rect(c, SCOPE_X + 12, y + dot_top, 4, 4, accent);
        vis_text_draw(&text, fonts->text_sm, c_muted(), SCOPE_X + 22,
                      y + title_top, 120, ch == 0 ? "SCOPE L" : "SCOPE R",
                      LV_TEXT_ALIGN_LEFT);
        char meta[64];
        int div = ms / 10 < 1 ? 1 : ms / 10;
        snprintf(meta, sizeof(meta), "PCM · %d MS · %d MS/DIV", ms, div);
        vis_text_draw(&text, fonts->text_xs, c_dim(), SCOPE_X + 170,
                      y + meta_top, SCOPE_W - 182, meta, LV_TEXT_ALIGN_RIGHT);
        for (int i = 0; i <= 5; i++) {
            char lab[24];
            if (i == 5) snprintf(lab, sizeof(lab), "%d MS", ms);
            else snprintf(lab, sizeof(lab), "%d", ms * i / 5);
            int xx = SCOPE_X + (int)((double)i / 5 * (SCOPE_W - 1));
            int bx = xx - 30, bw = 60;
            lv_text_align_t al = LV_TEXT_ALIGN_CENTER;
            if (i == 0) { bx = SCOPE_X; bw = 60; al = LV_TEXT_ALIGN_LEFT; }
            if (i == 5) {
                bx = SCOPE_X + SCOPE_W - 60;
                bw = 60;
                al = LV_TEXT_ALIGN_RIGHT;
            }
            vis_text_draw(&text, fonts->text_xs, c_dim(), bx, y + SCOPE_TIME_Y,
                          bw, lab, al);
        }
    }

    vis_text_draw(&text, fonts->text_xs, c_muted(), 48, section_top, 168,
                  "OUTPUT / VU", LV_TEXT_ALIGN_LEFT);
    vis_text_draw(&text, fonts->text_xs, c_dim(), 260, section_top, 196,
                  "DUAL · AVG + PEAK HOLD", LV_TEXT_ALIGN_RIGHT);

    draw_vu_panel(c, &text, fonts, VU_L_X, VU_Y, 0, v->scope.vu_db[0],
                  v->scope.vu_peak_db[0]);
    draw_vu_panel(c, &text, fonts, VU_R_X, VU_Y, 1, v->scope.vu_db[1],
                  v->scope.vu_peak_db[1]);

    char track[320];
    if (v->info.title[0] && v->info.artist[0])
        snprintf(track, sizeof(track), "%s · %s", v->info.title, v->info.artist);
    else if (v->info.title[0])
        snprintf(track, sizeof(track), "%s", v->info.title);
    else
        snprintf(track, sizeof(track), "%s", TR(STR_VIS_NOT_PLAYING));
    vis_text_draw(&text, fonts->text_xs, c_dim(), 24, VIS_SCOPE_TRACK_Y, 248, track,
                  LV_TEXT_ALIGN_LEFT);
    vis_text_draw(&text, fonts->text_xs, c_dim(), 280, VIS_SCOPE_TRACK_Y, 176,
                  "AVG 50 MS · PK 1.8S", LV_TEXT_ALIGN_RIGHT);
    vis_text_end(&text);

    ui_label_set_if_changed(v->lbl_mode, TR(STR_VIS_MODE_SCOPE));

    char stat[64];
    if (rate % 1000 == 0)
        snprintf(stat, sizeof(stat), "%s · %d kHz",
                 v->info.playing ? "LIVE" : "PAUSE", rate / 1000);
    else
        snprintf(stat, sizeof(stat), "%s · %.1f kHz",
                 v->info.playing ? "LIVE" : "PAUSE", rate / 1000.0);
    vis_set_stat(v, stat);
    ui_label_set_if_changed(v->lbl_stat, stat);
}
