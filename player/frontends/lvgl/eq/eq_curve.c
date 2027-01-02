/* eq_curve.c - the response line of the two EQ pages.
 *
 * Line, fill and grid are one software canvas: 240 line segments as widgets
 * would be slower and could not fade.  The numbers and the five points are
 * widgets on top of it, so they use the page fonts.
 *
 * A drag keeps the distance between finger and point, maps the place back to
 * frequency and gain, and leaves the model to eq_ui.c.
 */
#include "frontends/lvgl/eq/eq_internal.h"

#include <math.h>
#include <stdlib.h>

#define PLOT_TOP  8
#define POINT_R   16
#define GRAB_R    48
#define LINE_W    3.0
#define FADE      0.38    /* of the fill, right below the line */
#define NUM_H     24

static double zero_y(const EqCurve *cv) {
    return (PLOT_TOP + cv->bottom) / 2.0;
}

static double y_of(const EqCurve *cv, double db) {
    const double px = (cv->bottom - PLOT_TOP) / 24.0;
    return zero_y(cv) - (db > 12.0 ? 12.0 : db < -12.0 ? -12.0 : db) * px;
}

static double x_of(double fc) { return log10(fc / 20.0) / 3.0 * EQ_CURVE_W; }

static void blend(uint32_t *p, uint32_t rgb, double a) {
    const int k = (int)(a * 255.0 + 0.5);
    if (k <= 0) return;
    uint32_t out = 0xff000000u;
    for (int s = 0; s < 24; s += 8) {
        const int d = (int)((*p >> s) & 255), c = (int)((rgb >> s) & 255);
        out |= (uint32_t)(d + (c - d) * k / 255) << s;
    }
    *p = out;
}

static uint32_t *row_at(const EqCurve *cv, int y) {
    return (uint32_t *)(void *)(cv->buf->data +
                                (size_t)y * cv->buf->header.stride);
}

/* A horizontal line `t` display pixels thick from display row `y`. */
static void hline(const EqCurve *cv, double y, int t, uint32_t rgb) {
    const int w = ui_sz(EQ_CURVE_W), y0 = (int)lround(y * ui_scale()) - t / 2;
    for (int i = y0; i < y0 + t; i++)
        for (int x = 0; x < w; x++) row_at(cv, i)[x] = 0xff000000u | rgb;
}

static void draw_line(const EqCurve *cv, const double *db) {
    const int w = ui_sz(EQ_CURVE_W), h = ui_sz(cv->h), k = ui_scale();
    const int floor_y = ui_sz(cv->bottom);
    static double y[2 * EQ_CURVE_W + 1];
    double top = floor_y;
    for (int x = 0; x <= w; x++) {
        const double at = (double)x / w * (EQ_GRID_N - 1);
        const int i = at >= EQ_GRID_N - 1 ? EQ_GRID_N - 2 : (int)at;
        y[x] = y_of(cv, db[i] + (db[i + 1] - db[i]) * (at - i)) * k;
        if (y[x] < top) top = y[x];
    }
    const uint32_t accent = C_ACCENT_RGB;
    for (int x = 0; x < w; x++) {
        for (int r = (int)y[x]; r < floor_y; r++)
            blend(row_at(cv, r) + x, accent,
                  FADE * (floor_y - r) / (floor_y - top + 1.0));
    }
    hline(cv, zero_y(cv), 2 * k, C_TRACK_RGB);
    for (int x = 0; x < w; x++) {
        /* The steeper the line, the taller its cut through this column. */
        const double rise = y[x + 1] - y[x], mid = (y[x] + y[x + 1]) / 2.0;
        const double half = LINE_W * k / 2.0 * sqrt(1.0 + rise * rise);
        for (int r = (int)floor(mid - half); r <= (int)(mid + half); r++) {
            const double a = fmin(r + 1, mid + half) - fmax(r, mid - half);
            if (r >= 0 && r < h) blend(row_at(cv, r) + x, accent, a);
        }
    }
}

static void place_points(EqCurve *cv, const EqState *st, int selected) {
    for (int i = 0; i < EQ_BANDS; i++) {
        lv_obj_t *o = cv->point[i];
        const int on = st->band[i].on, sel = i == selected;
        cv->px[i] = (int)lround(x_of(st->band[i].fc));
        cv->py[i] = (int)lround(y_of(cv, st->band[i].gain));
        lv_obj_set_pos(o, cv->x + cv->px[i] - POINT_R, cv->y + cv->py[i] - POINT_R);
        lv_obj_set_style_bg_color(o, sel ? C_STRONG : C_BG, 0);
        lv_obj_set_style_border_color(o, sel ? C_STRONG : on ? C_MUTED : C_DIVIDER, 0);
        lv_obj_set_style_text_color(lv_obj_get_child(o, 0),
                                    sel ? C_BG : on ? C_TEXT : C_CHEVRON, 0);
    }
    if (selected >= 0 && selected < EQ_BANDS)
        lv_obj_move_foreground(cv->point[selected]);
}

void eq_curve_draw(EqCurve *cv, const EqState *st, const EqChain *chain,
                   int selected) {
    if (!cv) return;
    const int w = ui_sz(EQ_CURVE_W), h = ui_sz(cv->h), k = ui_scale();
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) row_at(cv, y)[x] = 0xff000000u | C_BG_RGB;
    const uint32_t edge = cv->graph ? C_LINE_SOFT_RGB : C_LINE_RGB;
    if (cv->graph) hline(cv, PLOT_TOP, k, edge);
    hline(cv, cv->bottom, k, edge);
    for (int i = 0; cv->graph && i < 3; i++) {
        const int x = (int)lround((i + log10(5.0)) / 3.0 * EQ_CURVE_W) * k;
        for (int y = PLOT_TOP * k; y < cv->bottom * k; y++)
            for (int t = 0; t < k; t++) row_at(cv, y)[x + t] = 0xff000000u | edge;
    }
    /* The line goes through the points; the preamp moves all of it, so it only
     * counts while it is being set. */
    double db[EQ_GRID_N];
    const double off = selected == EQ_TAB_PRE ? 0.0 : chain->preamp;
    for (int i = 0; i < EQ_GRID_N; i++) db[i] = chain->combined[i] - off;
    draw_line(cv, db);
    if (cv->graph) place_points(cv, st, selected);
    lv_obj_invalidate(cv->canvas);
}

/* ---- drag -------------------------------------------------------------- */

static int finger(const EqCurve *cv, lv_event_t *e, int *x, int *y) {
    lv_indev_t *indev = lv_event_get_indev(e);
    if (!indev) return 0;
    lv_point_t p;
    lv_area_t a;
    lv_indev_get_point(indev, &p);
    lv_obj_get_coords(cv->canvas, &a);
    *x = ui_un(p.x - a.x1);
    *y = ui_un(p.y - a.y1);
    return 1;
}

static void drag_cb(lv_event_t *e) {
    EqCurve *cv = (EqCurve *)lv_event_get_user_data(e);
    const lv_event_code_t code = lv_event_get_code(e);
    int x, y;
    if (code == LV_EVENT_PRESSED) {
        cv->drag = -1;
        if (!finger(cv, e, &x, &y)) return;
        int best = GRAB_R * GRAB_R + 1;
        for (int i = 0; i < EQ_BANDS; i++) {
            const int dx = cv->px[i] - x, dy = cv->py[i] - y;
            if (dx * dx + dy * dy >= best) continue;
            best = dx * dx + dy * dy;
            cv->drag = i;
            cv->grab_x = dx;
            cv->grab_y = dy;
        }
        if (cv->drag < 0) return;
        /* A point, not the page, moves with this finger. */
        lv_obj_remove_flag(cv->canvas, LV_OBJ_FLAG_SCROLL_CHAIN_VER);
        cv->from_x = x;
        cv->from_y = y;
        cv->moved = 0;
        eq_ui_select(cv->ui, cv->drag);
    } else if (code == LV_EVENT_PRESSING) {
        if (cv->drag < 0 || !finger(cv, e, &x, &y)) return;
        /* A tap only selects. */
        if (!cv->moved && abs(x - cv->from_x) < 4 && abs(y - cv->from_y) < 4) return;
        cv->moved = 1;
        double fx = (double)(x + cv->grab_x) / EQ_CURVE_W;
        fx = fx < 0.0 ? 0.0 : fx > 1.0 ? 1.0 : fx;
        const double px = (cv->bottom - PLOT_TOP) / 24.0;
        eq_ui_curve_drag(cv->ui, cv->drag, 20.0 * pow(1000.0, fx),
                         (zero_y(cv) - y - cv->grab_y) / px);
    } else {
        cv->drag = -1;
        lv_obj_add_flag(cv->canvas, LV_OBJ_FLAG_SCROLL_CHAIN_VER);
    }
}

/* ---- create / destroy --------------------------------------------------- */

static void axis(EqCurve *cv, lv_obj_t *parent, const char *text, double x, int y,
                 lv_text_align_t align) {
    const int w = 64;
    int lx = cv->x + (int)lround(x);
    if (align == LV_TEXT_ALIGN_RIGHT) lx -= w;
    if (align == LV_TEXT_ALIGN_CENTER) lx -= w / 2;
    lv_obj_t *l = ui_label_new(parent, text, cv->ui->fonts->text_xs, C_DIM, lx,
                               cv->y + y);
    lv_obj_set_size(l, w, NUM_H);
    lv_obj_set_style_text_align(l, align, 0);
}

static lv_obj_t *make_point(EqCurve *cv, lv_obj_t *parent, int i) {
    static const char *const num[EQ_BANDS] = { "1", "2", "3", "4", "5" };
    lv_obj_t *o = ui_obj_new(parent, 0, 0, 2 * POINT_R, 2 * POINT_R);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(o, 2, 0);
    lv_obj_set_style_border_opa(o, LV_OPA_COVER, 0);
    lv_obj_center(ui_label_new(o, num[i], cv->ui->fonts->text_xs, C_TEXT, 0, 0));
    return o;
}

EqCurve *eq_curve_create(EqUI *ui, lv_obj_t *parent, int x, int y, int graph) {
    EqCurve *cv = calloc(1, sizeof(*cv));
    if (!cv) return NULL;
    cv->ui = ui;
    cv->graph = graph;
    cv->x = x;
    cv->y = y;
    cv->h = graph ? EQ_GRAPH_H : EQ_CURVE_H;
    cv->bottom = graph ? 176 : 104;
    cv->drag = -1;
    cv->buf = lv_draw_buf_create((uint32_t)ui_sz(EQ_CURVE_W), (uint32_t)ui_sz(cv->h),
                                 LV_COLOR_FORMAT_ARGB8888, 0);
    cv->canvas = cv->buf ? lv_canvas_create(parent) : NULL;
    if (!cv->canvas) {
        eq_curve_destroy(cv);
        return NULL;
    }
    lv_obj_remove_style_all(cv->canvas);
    lv_obj_set_pos(cv->canvas, x, y);
    lv_obj_set_size(cv->canvas, EQ_CURVE_W, cv->h);
    lv_canvas_set_draw_buf(cv->canvas, cv->buf);
    lv_obj_remove_flag(cv->canvas, LV_OBJ_FLAG_SCROLLABLE);
    if (!graph) {
        lv_obj_remove_flag(cv->canvas, LV_OBJ_FLAG_CLICKABLE);
        axis(cv, parent, "20 Hz", 0, cv->bottom - NUM_H - 2, LV_TEXT_ALIGN_LEFT);
        axis(cv, parent, "20 kHz", EQ_CURVE_W, cv->bottom - NUM_H - 2,
             LV_TEXT_ALIGN_RIGHT);
        return cv;
    }
    axis(cv, parent, "+12", EQ_CURVE_W, PLOT_TOP + 3, LV_TEXT_ALIGN_RIGHT);
    axis(cv, parent, "\xE2\x88\x92" "12", EQ_CURVE_W, cv->bottom - NUM_H - 2,
         LV_TEXT_ALIGN_RIGHT);
    axis(cv, parent, "20", 0, cv->bottom + 8, LV_TEXT_ALIGN_LEFT);
    axis(cv, parent, "100", x_of(100), cv->bottom + 8, LV_TEXT_ALIGN_CENTER);
    axis(cv, parent, "1k", x_of(1000), cv->bottom + 8, LV_TEXT_ALIGN_CENTER);
    axis(cv, parent, "10k", x_of(10000), cv->bottom + 8, LV_TEXT_ALIGN_CENTER);
    for (int i = 0; i < EQ_BANDS; i++) cv->point[i] = make_point(cv, parent, i);
    lv_obj_add_flag(cv->canvas, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(cv->canvas);
    static const lv_event_code_t codes[] = { LV_EVENT_PRESSED, LV_EVENT_PRESSING,
        LV_EVENT_RELEASED, LV_EVENT_PRESS_LOST };
    for (unsigned i = 0; i < sizeof(codes) / sizeof(codes[0]); i++)
        lv_obj_add_event_cb(cv->canvas, drag_cb, codes[i], cv);
    return cv;
}

/* The numbers and points belong to the page and go with it. */
void eq_curve_destroy(EqCurve *cv) {
    if (!cv) return;
    if (cv->canvas) lv_obj_delete(cv->canvas);
    if (cv->buf) lv_draw_buf_destroy(cv->buf);
    free(cv);
}
