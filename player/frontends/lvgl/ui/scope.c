/* scope.c - shared oscilloscope + meter strip (see scope.h). */
#include "frontends/lvgl/ui/scope.h"
#include "shared/i18n.h"

#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct ScopeView {
    lv_obj_t *panel;
    lv_obj_t *line_l;
    lv_obj_t *line_r;
    lv_obj_t *ms_label;

    lv_obj_t *meter_fill[2];
    lv_obj_t *meter_peak[2];
    lv_obj_t *clip_led[2];

    lv_point_precise_t pts_l[SCOPE_POINTS];
    lv_point_precise_t pts_r[SCOPE_POINTS];

    int32_t *pcm;
    int cap;
    int ms;
    int demo;
    int level;

    ScopeReadFn read;
    void *read_ctx;

    uint32_t clip_until[2];
    double peak_hold_db[2];
};

static lv_obj_t *scope_line_new(lv_obj_t *panel, lv_color_t color) {
    lv_obj_t *line = lv_line_create(panel);
    lv_obj_remove_style_all(line);
    lv_obj_set_pos(line, 0, 0);
    lv_obj_set_size(line, 432, 190);
    lv_obj_clear_flag(line, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_line_width(line, 1, 0);
    lv_obj_set_style_line_color(line, color, 0);
    lv_obj_set_style_line_opa(line, LV_OPA_COVER, 0);
    lv_obj_set_style_line_rounded(line, true, 0);
    return line;
}

/* lv_line_set_points() is not covered by ui_scale.h, so the design-unit point
 * arrays must be scaled here.  Without it the 2x trace collapsed into the
 * top-left quarter of the plot (2026-11-26 review P1-06). */
static lv_point_precise_t g_pts_scale[2][SCOPE_POINTS];

static void scope_set_points(ScopeView *s) {
    if (!s->line_l || !s->line_r) return;
    int f = ui_scale();
    if (f == 1) {
        lv_line_set_points(s->line_l, s->pts_l, SCOPE_POINTS);
        lv_line_set_points(s->line_r, s->pts_r, SCOPE_POINTS);
        return;
    }
    for (int c = 0; c < SCOPE_POINTS; c++) {
        g_pts_scale[0][c].x = s->pts_l[c].x * f;
        g_pts_scale[0][c].y = s->pts_l[c].y * f;
        g_pts_scale[1][c].x = s->pts_r[c].x * f;
        g_pts_scale[1][c].y = s->pts_r[c].y * f;
    }
    lv_line_set_points(s->line_l, g_pts_scale[0], SCOPE_POINTS);
    lv_line_set_points(s->line_r, g_pts_scale[1], SCOPE_POINTS);
}

static double db_to_frac(double db) {
    if (db < -60.0) db = -60.0;
    if (db > 0.0) db = 0.0;
    return (db + 60.0) / 60.0;
}

static void meter_bar(ScopeView *s, int ch, double rms_db, double hold_db) {
    lv_obj_t *fill = s->meter_fill[ch];
    lv_obj_t *peak = s->meter_peak[ch];
    if (!fill || !peak) return;

    int y = SCOPE_METER_Y;
    int h = SCOPE_METER_H;
    int fh = (int)(db_to_frac(rms_db) * h);
    if (fh < 1) fh = 1;
    if (fh > h) fh = h;
    lv_obj_set_y(fill, y + h - fh);
    lv_obj_set_height(fill, fh);

    if (hold_db <= -59.0) {
        ui_set_hidden(peak, 1);
    } else {
        ui_set_hidden(peak, 0);
        int ph = (int)(db_to_frac(hold_db) * h);
        int py = y + h - ph - 1;
        if (py < y) py = y;
        if (py > y + h - 1) py = y + h - 1;
        lv_obj_set_y(peak, py);
    }
}

static void meter_update(ScopeView *s, const double rms_db[2],
                         const double peak_db[2], const int clip[2]) {
    uint32_t now = lv_tick_get();
    for (int ch = 0; ch < 2; ch++) {
        if (peak_db[ch] >= s->peak_hold_db[ch])
            s->peak_hold_db[ch] = peak_db[ch];
        else {
            s->peak_hold_db[ch] -= 0.5;
            if (s->peak_hold_db[ch] < -60.0) s->peak_hold_db[ch] = -60.0;
        }
        meter_bar(s, ch, rms_db[ch], s->peak_hold_db[ch]);
        if (clip[ch]) s->clip_until[ch] = now + 1000;
        int on = s->clip_until[ch] &&
                 (int32_t)(s->clip_until[ch] - now) > 0;
        ui_set_hidden(s->clip_led[ch], !on);
    }
}

static void scope_flat_lines(ScopeView *s) {
    int mid = SCOPE_PLOT_Y + SCOPE_PLOT_H / 2;
    for (int c = 0; c < SCOPE_COLS; c++) {
        int x = SCOPE_PLOT_X + (int)((int64_t)c * SCOPE_PLOT_W / (SCOPE_COLS - 1));
        s->pts_l[c] = (lv_point_precise_t){ x, mid };
        s->pts_r[c] = (lv_point_precise_t){ x, mid };
    }
    scope_set_points(s);
}

/* Synthetic dual-sine band in the same amber/aqua language as SPECTRA; used by
 * --dump and while there is no PCM window yet. */
static void scope_synthetic(ScopeView *s) {
    double t = (double)lv_tick_get() / 1000.0;
    double amp = s->level > 0 ? (double)s->level / 100.0 : 0.55;
    if (amp < 0.12) amp = 0.12;
    int mid = SCOPE_PLOT_Y + SCOPE_PLOT_H / 2;
    double scale = SCOPE_PLOT_H * 0.42 * amp;
    for (int c = 0; c < SCOPE_COLS; c++) {
        double p = (double)c / (SCOPE_COLS - 1);
        double v = 0.62 * sin(2 * 3.141592653589793 * (4.4 * p + t * 0.35));
        v += 0.20 * sin(2 * 3.141592653589793 * (9.1 * p - t * 0.23));
        if (v > 0.95) v = 0.95;
        if (v < -0.95) v = -0.95;
        int y = mid - (int)(v * scale);
        if (y < SCOPE_PLOT_Y) y = SCOPE_PLOT_Y;
        if (y > SCOPE_PLOT_Y + SCOPE_PLOT_H) y = SCOPE_PLOT_Y + SCOPE_PLOT_H;
        int x = SCOPE_PLOT_X + (int)((int64_t)c * SCOPE_PLOT_W / (SCOPE_COLS - 1));
        s->pts_l[c] = (lv_point_precise_t){ x, y };
        s->pts_r[c] = (lv_point_precise_t){ x, mid - (y - mid) };
    }
    scope_set_points(s);
}

ScopeView *scope_view_create(lv_obj_t *panel, const UiFonts *fonts,
                             lv_color_t color_l, lv_color_t color_r) {
    if (!panel) return NULL;
    ScopeView *s = calloc(1, sizeof(*s));
    if (!s) return NULL;
    s->panel = panel;
    s->cap = SCOPE_PCM_FRAMES;
    s->pcm = malloc((size_t)s->cap * 2 * sizeof(int32_t));
    if (!s->pcm) s->cap = 0;
    s->ms = 20;
    s->peak_hold_db[0] = s->peak_hold_db[1] = -60.0;

    ui_label_new(panel, TR(STR_UI_SCOPE_INPUT), fonts->text_sm, C_DIM, 12, 10);
    s->ms_label = ui_label_new(panel, "20 ms", fonts->text_xs, C_DIM, 300, 10);

    for (int ch = 0; ch < 2; ch++) {
        int cx = ch == 0 ? SCOPE_CLIP_L_X : SCOPE_CLIP_R_X;
        lv_obj_t *socket = ui_obj_new(panel, cx - 1, SCOPE_CLIP_Y - 1, 10, 10);
        lv_obj_set_style_radius(socket, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(socket, 1, 0);
        lv_obj_set_style_border_color(socket, C_LINE, 0);
        lv_obj_set_style_border_opa(socket, LV_OPA_COVER, 0);

        lv_obj_t *led = ui_obj_new(panel, cx, SCOPE_CLIP_Y, 8, 8);
        lv_obj_set_style_radius(led, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(led, C_WARN, 0);
        lv_obj_set_style_bg_opa(led, LV_OPA_COVER, 0);
        ui_set_hidden(led, 1);
        s->clip_led[ch] = led;
    }

    for (int i = 1; i < 4; i++) {
        int x = SCOPE_PLOT_X + SCOPE_PLOT_W * i / 4;
        lv_obj_t *v = ui_obj_new(panel, x, SCOPE_PLOT_Y, 1, SCOPE_PLOT_H);
        lv_obj_set_style_bg_color(v, C_LINE_SOFT, 0);
        lv_obj_set_style_bg_opa(v, LV_OPA_COVER, 0);
    }
    lv_obj_t *mid = ui_obj_new(panel, SCOPE_PLOT_X,
                               SCOPE_PLOT_Y + SCOPE_PLOT_H / 2,
                               SCOPE_PLOT_W, 1);
    lv_obj_set_style_bg_color(mid, C_LINE_SOFT, 0);
    lv_obj_set_style_bg_opa(mid, LV_OPA_COVER, 0);

    for (int ch = 0; ch < 2; ch++) {
        int x = SCOPE_METER_X + ch * (SCOPE_METER_W + SCOPE_METER_GAP);
        lv_obj_t *track = ui_obj_new(panel, x, SCOPE_METER_Y,
                                     SCOPE_METER_W, SCOPE_METER_H);
        lv_obj_set_style_bg_color(track, C_LINE_SOFT, 0);
        lv_obj_set_style_bg_opa(track, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(track, 1, 0);

        lv_obj_t *fill = ui_obj_new(panel, x, SCOPE_METER_Y + SCOPE_METER_H - 1,
                                    SCOPE_METER_W, 1);
        lv_obj_set_style_bg_color(fill, ch == 0 ? C_ACCENT : C_SCOPE_R, 0);
        lv_obj_set_style_bg_opa(fill, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(fill, 1, 0);

        lv_obj_t *peak = ui_obj_new(panel, x, SCOPE_METER_Y, SCOPE_METER_W, 1);
        lv_obj_set_style_bg_color(peak, C_STRONG, 0);
        lv_obj_set_style_bg_opa(peak, LV_OPA_80, 0);
        ui_set_hidden(peak, 1);

        s->meter_fill[ch] = fill;
        s->meter_peak[ch] = peak;
    }

    ui_label_new(panel, "L", fonts->text_xs, C_ACCENT, SCOPE_METER_X, 164);
    ui_label_new(panel, "R", fonts->text_xs, C_SCOPE_R,
                 SCOPE_METER_X + SCOPE_METER_W + SCOPE_METER_GAP, 164);

    s->line_l = scope_line_new(panel, color_l);
    s->line_r = scope_line_new(panel, color_r);
    scope_flat_lines(s);
    return s;
}

void scope_view_free(ScopeView *s) {
    if (!s) return;
    free(s->pcm);
    free(s);
}

void scope_view_set_source(ScopeView *s, ScopeReadFn read, void *ctx) {
    if (!s) return;
    s->read = read;
    s->read_ctx = ctx;
}

void scope_view_set_demo(ScopeView *s, int demo) {
    if (s) s->demo = demo ? 1 : 0;
}

void scope_view_set_level(ScopeView *s, int level) {
    if (!s) return;
    if (level < 0) level = 0;
    if (level > 100) level = 100;
    s->level = level;
}

void scope_view_set_ms(ScopeView *s, int ms) {
    if (!s) return;
    if (ms < 1) ms = 1;
    s->ms = ms;
    if (s->ms_label) {
        char buf[24];
        snprintf(buf, sizeof(buf), "%d ms", ms);
        lv_label_set_text(s->ms_label, buf);
    }
}

int scope_view_ms(const ScopeView *s) {
    return s ? s->ms : 0;
}

void scope_view_flat(ScopeView *s) {
    if (!s) return;
    const double zero[2] = { -60.0, -60.0 };
    const int no_clip[2] = { 0, 0 };
    s->peak_hold_db[0] = s->peak_hold_db[1] = -60.0;
    scope_flat_lines(s);
    meter_update(s, zero, zero, no_clip);
}

void scope_view_tick(ScopeView *s) {
    if (!s) return;

    int n = 0, rate = 0, channels = 0;
    if (!s->demo && s->read && s->pcm && s->cap > 0)
        n = s->read(s->read_ctx, s->pcm, s->cap, &rate, &channels);

    if (n < 2) {
        if (s->demo || s->level > 0) {
            scope_synthetic(s);
            const double rms[2] = { -18.0, -18.0 };
            const double pk[2] = { -10.0, -10.0 };
            const int no_clip[2] = { 0, 0 };
            meter_update(s, rms, pk, no_clip);
        } else {
            scope_view_flat(s);
        }
        return;
    }

    if (channels < 1) channels = 2;
    if (rate <= 0) rate = 48000;
    int window = rate * s->ms / 1000;
    if (window < 1) window = 1;
    if (window > n) window = n;
    if (window < SCOPE_COLS) window = SCOPE_COLS;
    int start = n > window ? n - window : 0;
    int frames = n - start;

    int mid = SCOPE_PLOT_Y + SCOPE_PLOT_H / 2;
    double scale = SCOPE_PLOT_H * 0.46;

    double sum_sq[2] = { 0.0, 0.0 };
    double peak_abs[2] = { 0.0, 0.0 };

    for (int c = 0; c < SCOPE_COLS; c++) {
        int idx = start + (int)((int64_t)c * (frames - 1) / (SCOPE_COLS - 1));
        if (idx < start) idx = start;
        if (idx >= n) idx = n - 1;
        int x = SCOPE_PLOT_X + (int)((int64_t)c * SCOPE_PLOT_W / (SCOPE_COLS - 1));
        for (int ch = 0; ch < 2; ch++) {
            int src = channels == 1 ? 0 : ch;
            double v = (double)s->pcm[idx * channels + src] / 2147483648.0;
            if (v > 1.0) v = 1.0;
            if (v < -1.0) v = -1.0;
            int y = mid - (int)(v * scale);
            if (y < SCOPE_PLOT_Y) y = SCOPE_PLOT_Y;
            if (y > SCOPE_PLOT_Y + SCOPE_PLOT_H) y = SCOPE_PLOT_Y + SCOPE_PLOT_H;
            lv_point_precise_t *pts = ch == 0 ? s->pts_l : s->pts_r;
            pts[c] = (lv_point_precise_t){ x, y };
        }
    }

    for (int i = start; i < n; i++) {
        for (int ch = 0; ch < 2; ch++) {
            int src = channels == 1 ? 0 : ch;
            double v = (double)s->pcm[i * channels + src] / 2147483648.0;
            sum_sq[ch] += v * v;
            double a = v < 0 ? -v : v;
            if (a > peak_abs[ch]) peak_abs[ch] = a;
        }
    }

    double rms_db[2], peak_db[2];
    int clip[2] = { 0, 0 };
    for (int ch = 0; ch < 2; ch++) {
        double rms = sqrt(sum_sq[ch] / (double)frames);
        rms_db[ch] = 20.0 * log10(rms + 1e-12);
        peak_db[ch] = 20.0 * log10(peak_abs[ch] + 1e-12);
        if (peak_abs[ch] >= 0.999) clip[ch] = 1;
    }

    scope_set_points(s);
    meter_update(s, rms_db, peak_db, clip);
}
