/* settings/touch_test.c - full-screen touch test with a sampling-rate graph.
 *
 * Android's pointer-location overlay shows the current touch point and a
 * refresh-rate figure.  This page does the same for the player's single
 * pointer, but the graph is a game-FPS-style line of the *touch report rate*
 * over the last five seconds.
 *
 * Everything is derived from the per-frame timestamps the input backend
 * records (see MpTouchTrace in musicos_platform/input.h), never from "frames counted since
 * the page last ran": a 33 ms difference window holds 2.54 frames at 77 Hz, so
 * a count-based rate can only ever read 61 or 91 Hz and its minimum is just
 * the low tail of that quantisation.  With the timestamps the page can report
 * the real interval distribution (median / p99 / max), count genuinely late
 * frames, and plot a rate that does not move when the loop is busy.
 */
#include "frontends/lvgl/settings/touch_test.h"

#include "musicos_platform/input.h"
#include "shared/i18n.h"
#include "shared/log.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TT_W UI_SCREEN_W
#define TT_H UI_CONTENT_H
#define TT_TRAIL_MAX 256
#define TT_GRAPH_N 256
#define TT_GRAPH_MS 5000
#define TT_GRAPH_MAX_HZ 120.0f
#define TT_GRAPH_X 16
#define TT_GRAPH_Y 112
#define TT_GRAPH_W 420
#define TT_GRAPH_H 140
#define TT_RATE_MS 250          /* plot window: ~19 frames at 77 Hz */
#define TT_STAT_MS 1000         /* median / p99 / drops window */
#define TT_IDLE_MS 250          /* no frame for this long = finger is up */
#define TT_DROP_FACTOR 1.8f     /* one missing frame = 2x the median interval;
                                 * 1.8 leaves room for the delivery latency
                                 * (measured p99-med ~0.3 ms, worst ~9 ms) */

typedef struct {
    int x, y;
    uint32_t tick;
} TrailPoint;

typedef struct {
    uint32_t tick;
    float hz;
    uint32_t max_gap_us;    /* worst interval inside this sample window */
    uint32_t drops_cum;     /* page-lifetime count, differenced per window */
    int active;             /* finger was down / a frame arrived */
} RateSample;

struct TouchTest {
    lv_obj_t *root;
    lv_obj_t *canvas;
    lv_obj_t *pos_label;
    lv_obj_t *rate_label;
    lv_obj_t *low_label;
    lv_obj_t *gap_label;
    lv_timer_t *timer;
    uint16_t *pix;
    void (*on_close)(void *ctx);
    void *ctx;

    TrailPoint trail[TT_TRAIL_MAX];
    int trail_head;
    int trail_count;

    RateSample graph[TT_GRAPH_N];
    int graph_head;
    int graph_count;
    MpTouchTrace trace;
    uint32_t seen_seq;        /* gaps already folded into drops */
    uint32_t last_frames;
    uint32_t last_frame_tick; /* when a frame last arrived (page clock) */
    uint32_t drops;
    float ref_hz;
    float min_hz;
    uint32_t min_tick;
    uint32_t next_log;

    int down;
    int have_point;
    int screen_x, screen_y;   /* display coordinates shown to the user */
    int x, y;                 /* canvas-local coordinates */
    uint32_t last_activity;
    uint32_t last_draw;
};

/* Palette 0xRRGGBB -> RGB565 for the graph canvas. */
static inline uint16_t tt565_rgb(uint32_t rgb) {
    return (uint16_t)((((rgb >> 16) & 0xf8) << 8) |
                      (((rgb >> 8) & 0xfc) << 3) | ((rgb & 0xff) >> 3));
}

static inline uint16_t tt565(int r, int g, int b) {
    return (uint16_t)(((r & 0xf8) << 8) | ((g & 0xfc) << 3) | (b >> 3));
}

static void tt_px(TouchTest *t, int x, int y, uint16_t c) {
    if (!t || !t->pix || x < 0 || y < 0 || x >= TT_W || y >= TT_H) return;
    t->pix[(size_t)y * TT_W + x] = c;
}

static void tt_line(TouchTest *t, int x0, int y0, int x1, int y1, uint16_t c) {
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        tt_px(t, x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

static void tt_fill_rect(TouchTest *t, int x, int y, int w, int h, uint16_t c) {
    for (int yy = y; yy < y + h; yy++)
        for (int xx = x; xx < x + w; xx++)
            tt_px(t, xx, yy, c);
}

static void tt_circle(TouchTest *t, int cx, int cy, int r, uint16_t c) {
    int x = r, y = 0, err = 1 - r;
    while (x >= y) {
        tt_px(t, cx + x, cy + y, c);
        tt_px(t, cx + y, cy + x, c);
        tt_px(t, cx - y, cy + x, c);
        tt_px(t, cx - x, cy + y, c);
        tt_px(t, cx - x, cy - y, c);
        tt_px(t, cx - y, cy - x, c);
        tt_px(t, cx + y, cy - x, c);
        tt_px(t, cx + x, cy - y, c);
        y++;
        if (err < 0) err += 2 * y + 1;
        else { x--; err += 2 * (y - x) + 1; }
    }
}

static void tt_add_point(TouchTest *t) {
    if (!t) return;
    TrailPoint *p = &t->trail[t->trail_head];
    p->x = t->x;
    p->y = t->y;
    p->tick = lv_tick_get();
    t->trail_head = (t->trail_head + 1) % TT_TRAIL_MAX;
    if (t->trail_count < TT_TRAIL_MAX) t->trail_count++;
}

static int tt_graph_y(float hz) {
    if (hz < 0.0f) hz = 0.0f;
    if (hz > TT_GRAPH_MAX_HZ) hz = TT_GRAPH_MAX_HZ;
    return TT_GRAPH_Y + TT_GRAPH_H -
           (int)(hz * (float)TT_GRAPH_H / TT_GRAPH_MAX_HZ);
}

static void tt_graph_push(TouchTest *t, uint32_t tick, float hz, int active,
                          uint32_t max_gap_us, uint32_t drops_cum) {
    if (!t) return;
    RateSample *s = &t->graph[t->graph_head];
    s->tick = tick;
    s->hz = hz;
    s->active = active;
    s->max_gap_us = max_gap_us;
    s->drops_cum = drops_cum;
    t->graph_head = (t->graph_head + 1) % TT_GRAPH_N;
    if (t->graph_count < TT_GRAPH_N) t->graph_count++;
}

static uint16_t tt_rate_color(const TouchTest *t, const RateSample *s) {
    if (!s->active) return tt565(72, 72, 78);
    float ref = t->ref_hz > 1.0f ? t->ref_hz : 60.0f;
    if (s->hz < ref * 0.75f) return tt565(238, 105, 92);
    if (s->hz < ref * 0.90f) return tt565(230, 184, 92);
    return tt565(217, 172, 120);
}

/* The graph is drawn into an RGB565 canvas, so its colours cannot come from
 * lv_color_t tokens directly; derive them from the palette so the light theme
 * does not paint a black box inside a paper-white page (MNT-03 ⑤). */
static void tt_draw_graph(TouchTest *t, uint32_t now) {
    const uint16_t bg = tt565_rgb(C_BG_RGB);
    const uint16_t border = tt565_rgb(C_LINE_RGB);
    const uint16_t grid = tt565_rgb(C_LINE_SOFT_RGB);
    const uint16_t grid60 = tt565_rgb(C_DIM_RGB);
    tt_fill_rect(t, TT_GRAPH_X, TT_GRAPH_Y, TT_GRAPH_W, TT_GRAPH_H, bg);
    for (int i = 0; i <= 4; i++) {
        int y = TT_GRAPH_Y + TT_GRAPH_H - i * TT_GRAPH_H / 4;
        tt_line(t, TT_GRAPH_X, y, TT_GRAPH_X + TT_GRAPH_W - 1, y,
                i == 2 ? grid60 : grid);
    }
    tt_line(t, TT_GRAPH_X, TT_GRAPH_Y, TT_GRAPH_X, TT_GRAPH_Y + TT_GRAPH_H - 1, border);
    tt_line(t, TT_GRAPH_X, TT_GRAPH_Y + TT_GRAPH_H - 1,
            TT_GRAPH_X + TT_GRAPH_W - 1, TT_GRAPH_Y + TT_GRAPH_H - 1, border);
    tt_line(t, TT_GRAPH_X + TT_GRAPH_W - 1, TT_GRAPH_Y,
            TT_GRAPH_X + TT_GRAPH_W - 1, TT_GRAPH_Y + TT_GRAPH_H - 1, border);

    uint32_t start = now > TT_GRAPH_MS ? now - TT_GRAPH_MS : 0;
    int first = (t->graph_head - t->graph_count + TT_GRAPH_N) % TT_GRAPH_N;
    int have_prev = 0;
    int prev_x = 0, prev_y = 0;
    uint32_t prev_tick = 0;
    for (int i = 0; i < t->graph_count; i++) {
        const RateSample *s = &t->graph[(first + i) % TT_GRAPH_N];
        if ((int32_t)(s->tick - start) < 0) continue;
        int x = TT_GRAPH_X;
        if (now > start)
            x += (int)((s->tick - start) * (uint32_t)(TT_GRAPH_W - 1) / (now - start));
        if (x >= TT_GRAPH_X + TT_GRAPH_W) x = TT_GRAPH_X + TT_GRAPH_W - 1;
        int y = tt_graph_y(s->hz);
        if (have_prev && (int32_t)(s->tick - prev_tick) <= 200)
            tt_line(t, prev_x, prev_y, x, y, tt_rate_color(t, s));
        else
            tt_px(t, x, y, tt_rate_color(t, s));
        prev_x = x;
        prev_y = y;
        prev_tick = s->tick;
        have_prev = 1;
    }
    if (t->min_hz >= 0.0f) {
        int x = TT_GRAPH_X;
        if (now > start)
            x += (int)((t->min_tick - start) * (uint32_t)(TT_GRAPH_W - 1) / (now - start));
        if (x >= TT_GRAPH_X + TT_GRAPH_W) x = TT_GRAPH_X + TT_GRAPH_W - 1;
        tt_circle(t, x, tt_graph_y(t->min_hz), 4, tt565(245, 120, 105));
    }
}

static void tt_redraw(TouchTest *t) {
    if (!t || !t->pix) return;
    memset(t->pix, 0, (size_t)TT_W * TT_H * 2);
    uint32_t now = lv_tick_get();
    int start = (t->trail_head - t->trail_count + TT_TRAIL_MAX) % TT_TRAIL_MAX;
    for (int i = 1; i < t->trail_count; i++) {
        TrailPoint *a = &t->trail[(start + i - 1) % TT_TRAIL_MAX];
        TrailPoint *b = &t->trail[(start + i) % TT_TRAIL_MAX];
        uint32_t age = now - b->tick;
        if (age > 1000) continue;
        float f = 1.0f - (float)age / 1000.0f;
        int r = 90 + (int)(140.0f * f);
        int g = 80 + (int)(100.0f * f);
        int bcol = 60 + (int)(70.0f * f);
        tt_line(t, a->x, a->y, b->x, b->y, tt565(r, g, bcol));
    }
    tt_draw_graph(t, now);
    if (t->have_point) {
        uint16_t white = tt565(245, 242, 235);
        uint16_t dim = tt565(120, 115, 108);
        tt_circle(t, t->x, t->y, 13, white);
        tt_circle(t, t->x, t->y, 14, dim);
        tt_line(t, t->x - 22, t->y, t->x - 7, t->y, white);
        tt_line(t, t->x + 7, t->y, t->x + 22, t->y, white);
        tt_line(t, t->x, t->y - 22, t->x, t->y - 7, white);
        tt_line(t, t->x, t->y + 7, t->x, t->y + 22, white);
    }
    lv_obj_invalidate(t->canvas);
}

/* Rate over the newest `span_us` of frames, from the intervals themselves:
 * the value does not depend on when this page happened to run, only on when
 * the panel produced the frames. */
static float tt_window_hz(const MpTouchTrace *tr, uint32_t span_us) {
    uint64_t sum = 0;
    int n = 0;
    for (int i = 0; i < tr->count; i++) {
        int idx = (tr->head - 1 - i + MP_TOUCH_TRACE_MAX) % MP_TOUCH_TRACE_MAX;
        sum += tr->gap_us[idx];
        n++;
        if (sum >= span_us) break;
    }
    if (n < 2 || sum == 0) return 0.0f;
    return (float)n * 1000000.0f / (float)sum;
}

/* Newest gaps that fall inside `span_us`; returns how many were written. */
static int tt_window_gaps(const MpTouchTrace *tr, uint32_t span_us,
                          uint32_t *out, int max) {
    uint64_t sum = 0;
    int n = 0;
    for (int i = 0; i < tr->count && n < max; i++) {
        int idx = (tr->head - 1 - i + MP_TOUCH_TRACE_MAX) % MP_TOUCH_TRACE_MAX;
        out[n++] = tr->gap_us[idx];
        sum += tr->gap_us[idx];
        if (sum >= span_us) break;
    }
    return n;
}

/* Sorts `v` in place (insertion sort: ~77 entries per call at 77 Hz). */
static uint32_t tt_percentile(uint32_t *v, int n, float p) {
    for (int i = 1; i < n; i++) {
        uint32_t k = v[i];
        int j = i - 1;
        while (j >= 0 && v[j] > k) { v[j + 1] = v[j]; j--; }
        v[j + 1] = k;
    }
    int idx = (int)(p * (float)(n - 1) + 0.5f);
    if (idx < 0) idx = 0;
    if (idx >= n) idx = n - 1;
    return v[idx];
}

static void tt_update(TouchTest *t, uint32_t now) {
    MpTouchTrace tr;
    mp_input_touch_trace(&tr);
    int new_frames = (int)(tr.frames - t->last_frames);
    t->last_frames = tr.frames;
    if (new_frames > 0) t->last_frame_tick = now;
    int active = tr.down || (now - t->last_frame_tick) < TT_IDLE_MS;
    if (active) t->last_activity = now;
    t->trace = tr;

    uint32_t gaps[128], tmp[128];
    int ng = tt_window_gaps(&tr, TT_STAT_MS * 1000u, gaps, 128);
    uint32_t med = 0, p99 = 0, max_gap = 0;
    if (ng >= 2) {
        memcpy(tmp, gaps, (size_t)ng * sizeof(tmp[0]));
        med = tt_percentile(tmp, ng, 0.50f);
        memcpy(tmp, gaps, (size_t)ng * sizeof(tmp[0]));
        p99 = tt_percentile(tmp, ng, 0.99f);
        for (int i = 0; i < ng; i++)
            if (gaps[i] > max_gap) max_gap = gaps[i];
    }

    /* Fold only the intervals that arrived since the previous sample into the
     * drop counter, so the ring can wrap without double counting. */
    uint32_t newg = tr.seq - t->seen_seq;
    if (newg > (uint32_t)tr.count) newg = (uint32_t)tr.count;
    uint32_t thr = med ? (uint32_t)((float)med * TT_DROP_FACTOR) : 0;
    uint32_t sample_max = 0;
    for (uint32_t k = newg; k > 0; k--) {
        int idx = ((tr.head - (int)k) % MP_TOUCH_TRACE_MAX +
                   MP_TOUCH_TRACE_MAX) % MP_TOUCH_TRACE_MAX;
        uint32_t g = tr.gap_us[idx];
        if (g > sample_max) sample_max = g;
        if (thr && g > thr) t->drops++;
    }
    t->seen_seq = tr.seq;

    float hz_1s = active ? tt_window_hz(&tr, TT_STAT_MS * 1000u) : 0.0f;
    float hz_plot = active ? tt_window_hz(&tr, TT_RATE_MS * 1000u) : 0.0f;
    tt_graph_push(t, now, hz_plot, active, sample_max, t->drops);

    float min_hz = -1.0f, ref_sum = 0.0f;
    int ref_n = 0;
    uint32_t min_tick = 0, worst = 0;
    uint32_t drops_lo = t->drops, drops_hi = 0;
    int first = (t->graph_head - t->graph_count + TT_GRAPH_N) % TT_GRAPH_N;
    for (int i = 0; i < t->graph_count; i++) {
        const RateSample *s = &t->graph[(first + i) % TT_GRAPH_N];
        uint32_t age = now - s->tick;
        if (age > TT_GRAPH_MS) continue;
        if (s->active && s->hz > 0.0f) {
            ref_sum += s->hz;
            ref_n++;
            if (min_hz < 0.0f || s->hz < min_hz) {
                min_hz = s->hz;
                min_tick = s->tick;
            }
        }
        if (s->max_gap_us > worst) worst = s->max_gap_us;
        if (s->drops_cum < drops_lo) drops_lo = s->drops_cum;
        if (s->drops_cum > drops_hi) drops_hi = s->drops_cum;
    }
    t->ref_hz = ref_n ? ref_sum / (float)ref_n : 60.0f;
    t->min_hz = min_hz;
    t->min_tick = min_tick;

    char buf[96];
    if (active)
        snprintf(buf, sizeof(buf), TR(STR_SET_TT_RATE_FMT), hz_1s);
    else
        snprintf(buf, sizeof(buf), "%s", TR(STR_SET_TT_RATE_IDLE));
    ui_label_set_if_changed(t->rate_label, buf);

    if (active) {
        snprintf(buf, sizeof(buf), TR(STR_SET_TT_GAP_FMT),
                 (double)med / 1000.0, (double)p99 / 1000.0,
                 (double)max_gap / 1000.0);
    } else {
        snprintf(buf, sizeof(buf), "%s", TR(STR_SET_TT_GAP_IDLE));
    }
    ui_label_set_if_changed(t->gap_label, buf);

    if (min_hz >= 0.0f)
        snprintf(buf, sizeof(buf), TR(STR_SET_TT_LOW_FMT),
                 (double)min_hz, drops_hi - drops_lo, (double)worst / 1000.0);
    else
        snprintf(buf, sizeof(buf), TR(STR_SET_TT_LOW_IDLE_FMT), drops_hi - drops_lo);
    ui_label_set_if_changed(t->low_label, buf);

    /* Hard numbers in player.log: the page is the only place that can touch
     * the panel, so keep a line the shell can read back without the user
     * having to read the screen. */
    if ((int32_t)(now - t->next_log) >= 0) {
        t->next_log = now + 3000;
        LOG_I("touchtest", "1s=%.1fHz med=%.1fms p99=%.1fms max=%.1fms "
              "drops=%u frames=%u down=%d\n",
              (double)hz_1s, (double)med / 1000.0, (double)p99 / 1000.0,
              (double)max_gap / 1000.0, t->drops, t->last_frames, tr.down);
    }
}

static void tt_timer_cb(lv_timer_t *timer) {
    TouchTest *t = (TouchTest *)lv_timer_get_user_data(timer);
    if (!t) return;
    uint32_t now = lv_tick_get();
    tt_update(t, now);
    char buf[64];
    snprintf(buf, sizeof(buf), "X %d   Y %d", t->screen_x, t->screen_y);
    ui_label_set_if_changed(t->pos_label, buf);
    /* The 5 s graph keeps scrolling when idle, but a full-screen canvas
     * memset + repaint at 30 Hz is only needed while the finger is drawing.
     * Idle drops to 10 Hz; a touch immediately restores the 30 Hz path. The
     * measurement itself no longer depends on this timer. */
    int active = (now - t->last_activity) < 1000;
    if (!active && (now - t->last_draw) < 100) return;
    t->last_draw = now;
    tt_redraw(t);
}

static void tt_touch_cb(lv_event_t *e) {
    TouchTest *t = (TouchTest *)lv_event_get_user_data(e);
    if (!t) return;
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESS_LOST) {
        t->down = 0;
        return;
    }
    if (code != LV_EVENT_PRESSED && code != LV_EVENT_PRESSING &&
        code != LV_EVENT_RELEASED)
        return;

    lv_indev_t *indev = lv_indev_active();
    if (!indev) return;
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    lv_area_t a;
    lv_obj_get_coords(t->canvas, &a);
    int lx = p.x - a.x1;
    int ly = p.y - a.y1;
    if (lx < 0 || ly < 0 || lx >= TT_W || ly >= TT_H) return;

    t->screen_x = p.x;
    t->screen_y = p.y;
    t->x = lx;
    t->y = ly;
    t->last_activity = lv_tick_get();
    t->have_point = 1;
    t->down = (code != LV_EVENT_RELEASED);
    tt_add_point(t);
    /* No redraw here: one full-screen canvas repaint per LVGL tick (60 Hz) on
     * top of the 30 Hz timer was the page's own main cost, and the trail is
     * indistinguishable at 30 Hz. The timer picks the new point up. */
}

static void tt_close_cb(lv_event_t *e) {
    TouchTest *t = (TouchTest *)lv_event_get_user_data(e);
    if (t && t->on_close) t->on_close(t->ctx);
}

TouchTest *touch_test_create(lv_obj_t *parent, const UiFonts *fonts,
                             void (*on_close)(void *ctx), void *ctx) {
    if (!parent || !fonts) return NULL;
    TouchTest *t = calloc(1, sizeof(*t));
    if (!t) return NULL;
    t->pix = calloc((size_t)TT_W * TT_H, 2);
    if (!t->pix) { free(t); return NULL; }
    t->on_close = on_close;
    t->ctx = ctx;
    t->ref_hz = 60.0f;
    mp_input_touch_trace(&t->trace);
    t->last_frames = t->trace.frames;
    t->seen_seq = t->trace.seq;      /* ignore whatever happened before open */
    t->last_frame_tick = lv_tick_get();
    t->next_log = lv_tick_get() + 3000;

    t->root = ui_obj_new(parent, 0, 0, TT_W, TT_H);
    lv_obj_set_style_bg_color(t->root, C_BG, 0);
    lv_obj_set_style_bg_opa(t->root, LV_OPA_COVER, 0);

    t->canvas = lv_canvas_create(t->root);
    lv_canvas_set_buffer(t->canvas, t->pix, TT_W, TT_H, LV_COLOR_FORMAT_RGB565);
    lv_obj_set_pos(t->canvas, 0, 0);
    lv_obj_set_size(t->canvas, TT_W, TT_H);
    lv_obj_set_style_bg_opa(t->canvas, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(t->canvas, 0, 0);
    lv_obj_set_style_pad_all(t->canvas, 0, 0);
    lv_obj_add_flag(t->canvas, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(t->canvas);
    lv_obj_add_event_cb(t->canvas, tt_touch_cb, LV_EVENT_ALL, t);

    t->pos_label = ui_label_new(t->root, "X ---   Y ---",
                                fonts->text_lg, C_STRONG, 16, 10);
    t->rate_label = ui_label_new(t->root, TR(STR_SET_TT_RATE_IDLE),
                                 fonts->text_base, C_ACCENT, 16, 42);
    t->gap_label = ui_label_new(t->root, TR(STR_SET_TT_GAP_IDLE),
                                fonts->text_sm, C_TEXT, 16, 68);
    t->low_label = ui_label_new(t->root, TR(STR_SET_TT_LOW_INIT),
                                fonts->text_xs, C_DIM, 16, 90);
    ui_label_new(t->root, TR(STR_SET_TT_FOOTER),
                 fonts->text_xs, C_DIM, 16, TT_H - 28);

    lv_obj_t *g120 = ui_label_new(t->root, "120", fonts->text_xs, C_DIM,
                                  TT_GRAPH_X + TT_GRAPH_W + 4, TT_GRAPH_Y - 4);
    lv_obj_t *g60 = ui_label_new(t->root, "60", fonts->text_xs, C_DIM,
                                 TT_GRAPH_X + TT_GRAPH_W + 4,
                                 TT_GRAPH_Y + TT_GRAPH_H / 2 - 9);
    lv_obj_t *g0 = ui_label_new(t->root, "0", fonts->text_xs, C_DIM,
                                TT_GRAPH_X + TT_GRAPH_W + 4,
                                TT_GRAPH_Y + TT_GRAPH_H - 14);
    (void)g120; (void)g60; (void)g0;

    lv_obj_t *close = ui_obj_new(t->root, TT_W - 56, 8, 48, 48);
    lv_obj_add_flag(close, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(close);
    lv_obj_set_style_radius(close, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(close, C_ELEV, 0);
    lv_obj_set_style_bg_opa(close, LV_OPA_80, 0);
    ui_style_pressed(close, C_HOVER);
    lv_obj_add_event_cb(close, tt_close_cb, LV_EVENT_CLICKED, t);
    lv_obj_t *cl = ui_label_new(close, LV_SYMBOL_CLOSE,
                                fonts->icon_lg, C_TEXT, 0, 0);
    lv_obj_center(cl);

    t->timer = lv_timer_create(tt_timer_cb, 33, t);
    tt_redraw(t);
    return t;
}

void touch_test_destroy(TouchTest *t) {
    if (!t) return;
    if (t->timer) {
        lv_timer_delete(t->timer);
        t->timer = NULL;
    }
    if (t->root) {
        lv_obj_delete(t->root);
        t->root = NULL;
    }
    free(t->pix);
    free(t);
}

lv_obj_t *touch_test_obj(const TouchTest *t) {
    return t ? t->root : NULL;
}
