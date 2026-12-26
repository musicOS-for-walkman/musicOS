/* eq_curve.c - software response curve for the EQ page.
 *
 * The curve is one ARGB8888 canvas (same technique as visualizer/canvas.c)
 * because drawing 240 line segments plus grid and nodes as LVGL widgets would
 * be both slower and less flexible.  Axis numbers are real labels on top of
 * the canvas, so they stay crisp and need no font baking.
 *
 * Node dragging maps the finger position back to log frequency / dB; the
 * actual model update and list expansion happen in eq_ui.c/eq_pro.c.
 */
#include "frontends/lvgl/eq/eq_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t rgb_of(lv_color_t c) {
    return ((uint32_t)c.red << 16) | ((uint32_t)c.green << 8) |
           (uint32_t)c.blue;
}

static void ec_clear(EqCanvas *c, uint32_t rgb) {
    if (!c || !c->data) return;
    uint32_t v = 0xff000000u | (rgb & 0xffffffu);
    int count = c->stride / 4 * c->ph;
    uint32_t *p = (uint32_t *)c->data;
    for (int i = 0; i < count; i++) p[i] = v;
}

static void ec_blend(EqCanvas *c, int x, int y, uint32_t rgb, int alpha) {
    if (!c || !c->data || alpha <= 0) return;
    if (x < 0 || y < 0 || x >= c->pw || y >= c->ph) return;
    if (alpha >= 255) {
        ((uint32_t *)(c->data + (size_t)y * (size_t)c->stride))[x] =
            0xff000000u | (rgb & 0xffffffu);
        return;
    }
    uint32_t *row = (uint32_t *)(c->data + (size_t)y * (size_t)c->stride);
    uint32_t dst = row[x];
    int dr = (dst >> 16) & 255, dg = (dst >> 8) & 255, db = dst & 255;
    int sr = (rgb >> 16) & 255, sg = (rgb >> 8) & 255, sb = rgb & 255;
    int r = (sr * alpha + dr * (255 - alpha)) / 255;
    int g = (sg * alpha + dg * (255 - alpha)) / 255;
    int b = (sb * alpha + db * (255 - alpha)) / 255;
    row[x] = 0xff000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) |
             (uint32_t)b;
}

static void ec_hline(EqCanvas *c, int x0, int x1, int y, uint32_t rgb) {
    x0 = ui_sz(x0);
    x1 = ui_sz(x1);
    y = ui_sz(y);
    if (x0 > x1) { int t = x0; x0 = x1; x1 = t; }
    if (y < 0 || y >= c->ph) return;
    if (x0 < 0) x0 = 0;
    if (x1 >= c->pw) x1 = c->pw - 1;
    uint32_t *row = (uint32_t *)(c->data + (size_t)y * (size_t)c->stride);
    uint32_t v = 0xff000000u | (rgb & 0xffffffu);
    for (int x = x0; x <= x1; x++) row[x] = v;
}

static void ec_vline(EqCanvas *c, int x, int y0, int y1, uint32_t rgb) {
    x = ui_sz(x);
    y0 = ui_sz(y0);
    y1 = ui_sz(y1);
    if (y0 > y1) { int t = y0; y0 = y1; y1 = t; }
    if (x < 0 || x >= c->pw) return;
    if (y0 < 0) y0 = 0;
    if (y1 >= c->ph) y1 = c->ph - 1;
    uint32_t v = 0xff000000u | (rgb & 0xffffffu);
    for (int y = y0; y <= y1; y++)
        ((uint32_t *)(c->data + (size_t)y * (size_t)c->stride))[x] = v;
}

/* Anti-aliased line.  `spread` widens the soft edge (0 = hairline used by the
 * per-section traces, 1 = main curve, 2 = glow pass). */
static void ec_line_aa(EqCanvas *c, int x0, int y0, int x1, int y1,
                       uint32_t rgb, int alpha, int spread) {
    int X0 = ui_sz(x0), Y0 = ui_sz(y0);
    int X1 = ui_sz(x1), Y1 = ui_sz(y1);
    int dx = abs(X1 - X0), dy = abs(Y1 - Y0);
    if (dx == 0 && dy == 0) {
        ec_blend(c, X0, Y0, rgb, alpha);
        return;
    }
    if (dx >= dy) {
        int step = X0 <= X1 ? 1 : -1;
        for (int x = X0;; x += step) {
            double t = X1 == X0 ? 0.0 : (double)(x - X0) / (double)(X1 - X0);
            double yv = Y0 + (Y1 - Y0) * t;
            int yi = (int)floor(yv);
            double f = yv - yi;
            for (int oy = -spread; oy <= spread + 1; oy++) {
                int a = oy == 0 ? alpha : (oy < 0 ? alpha * 42 / 255
                                                   : alpha * 22 / 255);
                if (oy == spread + 1) a = alpha * 10 / 255;
                if (a > 255) a = 255;
                if (f < 0.001) {
                    ec_blend(c, x, yi + oy, rgb, oy == 0 ? alpha : a);
                } else {
                    int aa = (int)(alpha * (1.0 - f));
                    int ab = (int)(alpha * f);
                    if (oy == 0) {
                        ec_blend(c, x, yi, rgb, aa);
                        ec_blend(c, x, yi + 1, rgb, ab);
                    } else {
                        ec_blend(c, x, yi + oy, rgb, a);
                    }
                }
            }
            if (x == X1) break;
        }
    } else {
        int step = Y0 <= Y1 ? 1 : -1;
        for (int y = Y0;; y += step) {
            double t = Y1 == Y0 ? 0.0 : (double)(y - Y0) / (double)(Y1 - Y0);
            double xv = X0 + (X1 - X0) * t;
            int xi = (int)floor(xv);
            double f = xv - xi;
            int aa = (int)(alpha * (1.0 - f));
            int ab = (int)(alpha * f);
            ec_blend(c, xi, y, rgb, aa);
            ec_blend(c, xi + 1, y, rgb, ab);
            if (y == Y1) break;
        }
    }
}

/* 4x4 supersampling for the small node discs; without it a 10 px circle at
 * 1x looks like a square (the prototype is CSS-antialiased). */
static void ec_disc(EqCanvas *c, int cx, int cy, int radius, int inner,
                    uint32_t rgb, int alpha) {
    int R = ui_sz(radius);
    int RI = ui_sz(inner);
    if (RI < 0) RI = 0;
    int CX = ui_sz(cx), CY = ui_sz(cy);
    int r2 = R * R;
    int ri2 = RI * RI;
    for (int y = -R; y <= R; y++) {
        for (int x = -R; x <= R; x++) {
            int cov = 0;
            for (int sy = 0; sy < 4; sy++) {
                double py = (double)y - 0.5 + ((double)sy + 0.5) / 4.0;
                for (int sx = 0; sx < 4; sx++) {
                    double px = (double)x - 0.5 + ((double)sx + 0.5) / 4.0;
                    double d = px * px + py * py;
                    if (d <= (double)r2 && d >= (double)ri2) cov++;
                }
            }
            if (cov > 0)
                ec_blend(c, CX + x, CY + y, rgb, alpha * cov / 16);
        }
    }
}

static void ec_fill_circle(EqCanvas *c, int cx, int cy, int radius,
                           uint32_t rgb, int alpha) {
    ec_disc(c, cx, cy, radius, 0, rgb, alpha);
}

static void ec_ring(EqCanvas *c, int cx, int cy, int radius, int width,
                    uint32_t rgb, int alpha) {
    int inner = radius - width;
    if (inner < 0) inner = 0;
    ec_disc(c, cx, cy, radius, inner, rgb, alpha);
}

static int x_of(double f, int w) {
    double t = log10(f / 20.0) / 3.0;
    if (t < 0.0) t = 0.0;
    if (t > 1.0) t = 1.0;
    return EQ_GRID_L + (int)lround(t * (double)(w - EQ_GRID_L - EQ_GRID_R));
}

static int y_of(double db, int h) {
    if (db > 12.0) db = 12.0;
    if (db < -12.0) db = -12.0;
    return EQ_GRID_T + (int)lround((12.0 - db) / 24.0 *
                                   (double)(h - EQ_GRID_T - EQ_GRID_B));
}

static void draw_grid(EqCurve *cv) {
    EqCanvas *c = &cv->canvas;
    int w = c->w, h = c->h;
    uint32_t grid = rgb_of(C_GRID);
    uint32_t zero = rgb_of(C_TRACK);
    uint32_t vgrid = rgb_of(C_GRID_SOFT);

    static const int freqs[] = {20, 50, 100, 200, 500, 1000, 2000, 5000,
                                10000, 20000};
    for (size_t i = 0; i < sizeof(freqs) / sizeof(freqs[0]); i++) {
        int x = x_of((double)freqs[i], w);
        ec_vline(c, x, EQ_GRID_T, h - EQ_GRID_B, vgrid);
    }
    static const int dbs[] = {12, 6, 0, -6, -12};
    for (size_t i = 0; i < sizeof(dbs) / sizeof(dbs[0]); i++) {
        int y = y_of((double)dbs[i], h);
        ec_hline(c, EQ_GRID_L, w - EQ_GRID_R, y,
                 dbs[i] == 0 ? zero : grid);
    }
}

static void draw_section(EqCurve *cv, const double *db, const double *grid,
                         int n) {
    int w = cv->canvas.w, h = cv->canvas.h;
    uint32_t col = rgb_of(C_SCOPE_R);
    int prev_x = x_of(grid[0], w), prev_y = y_of(db[0], h);
    for (int i = 1; i < n; i++) {
        int x = x_of(grid[i], w), y = y_of(db[i], h);
        ec_line_aa(&cv->canvas, prev_x, prev_y, x, y, col, 92, 0);
        prev_x = x;
        prev_y = y;
    }
}

static void draw_combined(EqCurve *cv, const double *db, const double *grid,
                          int n) {
    int w = cv->canvas.w, h = cv->canvas.h;
    uint32_t col = rgb_of(C_ACCENT);
    int prev_x = x_of(grid[0], w), prev_y = y_of(db[0], h);
    for (int i = 1; i < n; i++) {
        int x = x_of(grid[i], w), y = y_of(db[i], h);
        ec_line_aa(&cv->canvas, prev_x, prev_y, x, y, col, 26, 2);
        prev_x = x;
        prev_y = y;
    }
    prev_x = x_of(grid[0], w);
    prev_y = y_of(db[0], h);
    for (int i = 1; i < n; i++) {
        int x = x_of(grid[i], w), y = y_of(db[i], h);
        ec_line_aa(&cv->canvas, prev_x, prev_y, x, y, col, 255, 1);
        prev_x = x;
        prev_y = y;
    }
}

static void draw_nodes(EqCurve *cv, const EqState *st) {
    cv->node_count = 0;
    if (!cv->pro || !st) return;
    int w = cv->canvas.w, h = cv->canvas.h;
    uint32_t dark = rgb_of(C_PANEL_DEEP);
    int selected = cv->ui ? cv->ui->selected : 0;
    for (int i = 0; i < EQ_BANDS; i++) {
        if (!st->band[i].on) continue;
        int x = x_of(st->band[i].fc, w);
        int y = y_of(st->band[i].gain, h);
        int sel = i == selected;
        if (sel)
            ec_ring(&cv->canvas, x, y, 11, 1, rgb_of(C_ACCENT_HI), 90);
        ec_fill_circle(&cv->canvas, x, y, sel ? 6 : 5, dark, 255);
        ec_ring(&cv->canvas, x, y, sel ? 6 : 5, 2,
                rgb_of(sel ? C_ACCENT_HI : C_ACCENT), 255);
        cv->node[cv->node_count].index = i;
        cv->node[cv->node_count].x = x;
        cv->node[cv->node_count].y = y;
        cv->node_count++;
    }
}

static void ec_canvas_flush(EqCanvas *c) {
    if (c && c->obj) lv_obj_invalidate(c->obj);
}

void eq_curve_draw(EqCurve *cv, const EqChain *chain) {
    if (!cv || !chain) return;
    EqCanvas *c = &cv->canvas;
    if (!c->data || !c->obj) return;

    ec_clear(c, rgb_of(C_BG));
    draw_grid(cv);
    if (cv->pro) {
        for (int b = 0; b < EQ_BANDS; b++) {
            if (!chain->enabled[b]) continue;
            draw_section(cv, chain->section_db[b], chain->grid, EQ_GRID_N);
        }
    }
    draw_combined(cv, chain->combined, chain->grid, EQ_GRID_N);
    draw_nodes(cv, cv->ui ? &cv->ui->st : NULL);
    ec_canvas_flush(c);
}

/* ------------------------------------------------------------------ */
/* node drag                                                           */
/* ------------------------------------------------------------------ */

static void curve_pressed(lv_event_t *e) {
    EqCurve *cv = (EqCurve *)lv_event_get_user_data(e);
    if (!cv || !cv->pro || !cv->ui) return;
    lv_indev_t *indev = lv_event_get_indev(e);
    if (!indev) return;
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    lv_area_t a;
    lv_obj_get_coords(cv->canvas.obj, &a);
    int x = ui_un(p.x - a.x1);
    int y = ui_un(p.y - a.y1);
    int best = -1;
    int best_d = EQ_NODE_HIT * EQ_NODE_HIT;
    for (int i = 0; i < cv->node_count; i++) {
        int dx = cv->node[i].x - x;
        int dy = cv->node[i].y - y;
        int d = dx * dx + dy * dy;
        if (d <= best_d) {
            best_d = d;
            best = cv->node[i].index;
        }
    }
    if (best < 0) return;
    cv->drag = best;
    eq_ui_curve_press(cv->ui, best);
}

static void curve_pressing(lv_event_t *e) {
    EqCurve *cv = (EqCurve *)lv_event_get_user_data(e);
    if (!cv || cv->drag < 0 || !cv->ui) return;
    lv_indev_t *indev = lv_event_get_indev(e);
    if (!indev) return;
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    lv_area_t a;
    lv_obj_get_coords(cv->canvas.obj, &a);
    int x = ui_un(p.x - a.x1);
    int y = ui_un(p.y - a.y1);
    int w = cv->canvas.w, h = cv->canvas.h;
    double fx = (double)(x - EQ_GRID_L) /
                (double)(w - EQ_GRID_L - EQ_GRID_R);
    double fy = (double)(y - EQ_GRID_T) /
                (double)(h - EQ_GRID_T - EQ_GRID_B);
    if (fx < 0.0) fx = 0.0;
    if (fx > 1.0) fx = 1.0;
    if (fy < 0.0) fy = 0.0;
    if (fy > 1.0) fy = 1.0;
    double fc = 20.0 * pow(1000.0, fx);
    double gain = 12.0 - fy * 24.0;
    eq_ui_curve_drag(cv->ui, cv->drag, fc, gain);
}

static void curve_released(lv_event_t *e) {
    EqCurve *cv = (EqCurve *)lv_event_get_user_data(e);
    if (!cv) return;
    if (cv->drag >= 0 && cv->ui) eq_ui_curve_release(cv->ui);
    cv->drag = -1;
}

/* ------------------------------------------------------------------ */
/* create / destroy                                                    */
/* ------------------------------------------------------------------ */

static lv_obj_t *axis_label(lv_obj_t *parent, const char *text, int x, int y,
                            int w, int h, lv_text_align_t align) {
    lv_obj_t *l = ui_label_new(parent, text, &lv_font_montserrat_14,
                               C_CHEVRON, x, y);
    lv_obj_set_size(l, w, h);
    lv_obj_set_style_text_align(l, align, 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
    return l;
}

static void make_axis(EqCurve *cv, lv_obj_t *parent, int x, int y, int w,
                      int h) {
    static const int dbs[5] = {12, 6, 0, -6, -12};
    static const char *const db_text[5] = {"+12", "+6", "0", "-6", "-12"};
    /* Four frequency labels, not five: the native 14 px face cannot fit 10k
     * and 20k side by side at the right edge.  The 10k grid line remains. */
    static const int freqs[4] = {20, 100, 1000, 20000};
    static const char *const freq_text[4] = {"20", "100", "1k", "20k"};

    for (int i = 0; i < 5; i++) {
        int ly = y + y_of((double)dbs[i], h) - 8;
        cv->axis[i] = axis_label(parent, db_text[i], x + 1, ly, 27, 16,
                                 LV_TEXT_ALIGN_RIGHT);
    }
    for (int i = 0; i < 4; i++) {
        int lx = x + x_of((double)freqs[i], w) - 22;
        if (lx < x + 1) lx = x + 1;
        if (lx > x + w - 44) lx = x + w - 44;
        cv->axis[5 + i] = axis_label(parent, freq_text[i], lx,
                                     y + h - EQ_GRID_B + 1, 44, 16,
                                     LV_TEXT_ALIGN_CENTER);
    }
}

EqCurve *eq_curve_create(EqUI *ui, lv_obj_t *parent, int x, int y,
                         int w, int h) {
    if (!ui || !parent || w <= 0 || h <= 0) return NULL;
    EqCurve *cv = calloc(1, sizeof(*cv));
    if (!cv) return NULL;
    cv->ui = ui;
    cv->drag = -1;

    EqCanvas *c = &cv->canvas;
    c->w = w;
    c->h = h;
    c->pw = ui_sz(w);
    c->ph = ui_sz(h);
    c->buf = lv_draw_buf_create((uint32_t)c->pw, (uint32_t)c->ph,
                                LV_COLOR_FORMAT_ARGB8888, 0);
    if (!c->buf) {
        free(cv);
        return NULL;
    }
    c->data = c->buf->data;
    c->stride = (int)c->buf->header.stride;
    c->obj = lv_canvas_create(parent);
    if (!c->obj) {
        lv_draw_buf_destroy(c->buf);
        free(cv);
        return NULL;
    }
    lv_obj_remove_style_all(c->obj);
    lv_obj_set_pos(c->obj, x, y);
    lv_obj_set_size(c->obj, w, h);
    lv_canvas_set_draw_buf(c->obj, c->buf);
    lv_obj_set_scrollable(c->obj, false);
    lv_obj_add_flag(c->obj, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(c->obj);
    lv_obj_add_event_cb(c->obj, curve_pressed, LV_EVENT_PRESSED, cv);
    lv_obj_add_event_cb(c->obj, curve_pressing, LV_EVENT_PRESSING, cv);
    lv_obj_add_event_cb(c->obj, curve_released, LV_EVENT_RELEASED, cv);
    lv_obj_add_event_cb(c->obj, curve_released, LV_EVENT_PRESS_LOST, cv);

    make_axis(cv, parent, x, y, w, h);
    return cv;
}

void eq_curve_destroy(EqCurve *cv) {
    if (!cv) return;
    for (int i = 0; i < 10; i++) {
        if (cv->axis[i]) {
            lv_obj_delete(cv->axis[i]);
            cv->axis[i] = NULL;
        }
    }
    if (cv->canvas.obj) {
        lv_obj_delete(cv->canvas.obj);
        cv->canvas.obj = NULL;
    }
    if (cv->canvas.buf) {
        lv_draw_buf_destroy(cv->canvas.buf);
        cv->canvas.buf = NULL;
    }
    free(cv);
}

lv_obj_t *eq_curve_obj(const EqCurve *cv) {
    return cv ? cv->canvas.obj : NULL;
}
