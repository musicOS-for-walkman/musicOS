/* visualizer/view_scope.c - the wave of both channels and how loud they are. */
#include "frontends/lvgl/visualizer/internal.h"
#include "shared/i18n.h"

#include <math.h>
#include <stdio.h>

#define LEFT_Y   100            /* "Left"; its wave starts below it */
#define NAME_H   24
#define WAVE_GAP 16
#define WAVE_H   176
#define WAVE_H_OPEN 136
#define ROW_H    26             /* one row of the meter */
#define ROW_GAP  12
#define METER_H  (2 * ROW_H + ROW_GAP)
#define CELLS    40
#define CELLS_X  (UI_MARGIN + 26)
#define CELLS_W  (VIS_WIDE - 26 - 66)
#define CELL_H   16
#define DB_MIN   (-20.0)
#define DB_MAX   3.0
#define TEXT_MS  120            /* a number that changes faster is a blur */

static float wave_h(float open) {
    return WAVE_H + (WAVE_H_OPEN - WAVE_H) * open;
}

static float right_y(float open) {
    return LEFT_Y + NAME_H + wave_h(open) + WAVE_GAP;
}

/* In the middle between the second wave and the song. */
static float meter_y(float open) {
    float top = right_y(open) + NAME_H + wave_h(open);
    float end = VIS_SONG_Y - VIS_ROOM * open;
    return floorf(top + (end - top - METER_H) / 2);
}

static void layout(Visualizer *v, float open) {
    lv_obj_set_y(v->scope.right, (int)right_y(open));
    lv_obj_set_y(v->scope.names, (int)meter_y(open));
    lv_obj_set_y(v->scope.values, (int)meter_y(open));
}

static lv_obj_t *part(Visualizer *v, int x, int y, int w, int h) {
    lv_obj_t *o = ui_obj_new(v->full, x, y, w, h);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    vis_add_part(v, o);
    return o;
}

static void build(Visualizer *v) {
    const UiFonts *f = v->fonts;
    VisScopeView *s = &v->scope;
    lv_obj_t *left = part(v, UI_MARGIN, LEFT_Y, 120, NAME_H + 4);
    ui_label_new_overflow(left, TR(STR_VIS_LEFT), f->text_xs, C_DIM, 0, 0);
    s->right = part(v, UI_MARGIN, 0, 120, NAME_H + 4);
    ui_label_new_overflow(s->right, TR(STR_VIS_RIGHT), f->text_xs, C_DIM, 0, 0);
    s->names = part(v, UI_MARGIN, 0, 16, METER_H);
    s->values = part(v, UI_SCREEN_W - UI_MARGIN - 64, 0, 64, METER_H);
    for (int ch = 0; ch < 2; ch++) {
        int y = ch * (ROW_H + ROW_GAP);
        ui_label_new_overflow(s->names, ch ? "R" : "L", f->text_xs,
                              ch ? C_SCOPE_R : C_ACCENT, 0, y);
        s->db[ch] = ui_label_new_overflow(s->values, "", f->text_xs, C_MUTED, 0, y);
        ui_label_dot_overflow(s->db[ch], 64, ROW_H, LV_TEXT_ALIGN_RIGHT);
        s->level[ch] = s->mark[ch] = DB_MIN;
    }
}

/* 20 ms across the width: each point is the mean of the samples under it. */
static void take_wave(Visualizer *v, int n, int window) {
    const int16_t *pcm = v->pcm + 2 * (n - window);
    for (int i = 0; i < VIS_WAVE_N; i++) {
        int a = (int)((int64_t)i * (window - 1) / (VIS_WAVE_N - 1));
        int b = (int)((int64_t)(i + 1) * (window - 1) / (VIS_WAVE_N - 1));
        if (b <= a) b = a + 1;
        if (b > window) b = window;
        int sum[2] = { 0, 0 };
        for (int k = a; k < b; k++) {
            sum[0] += pcm[2 * k];
            sum[1] += pcm[2 * k + 1];
        }
        for (int ch = 0; ch < 2; ch++)
            v->scope.wave[ch][i] = (float)sum[ch] / (float)(b - a) / 32768.0f;
    }
}

static int step_meter(VisScopeView *s, const VisLevels *in, double dt) {
    int moving = 0;
    for (int ch = 0; ch < 2; ch++) {
        double to = in ? vis_lin_to_db(in->rms[ch]) : DB_MIN;
        to = to < DB_MIN ? DB_MIN : to > DB_MAX ? DB_MAX : to;
        s->level[ch] += (to - s->level[ch]) * (1.0 - exp(-dt / UI_M_LEVEL_S));
        if (!in && s->level[ch] < DB_MIN + 0.05) s->level[ch] = DB_MIN;
        if (s->level[ch] >= s->mark[ch]) {
            s->mark[ch] = s->level[ch];
            s->wait[ch] = UI_M_HOLD_S;
        } else if ((s->wait[ch] -= dt) < 0) {
            s->mark[ch] -= dt * UI_M_DROP_DB;
            if (s->mark[ch] < s->level[ch]) s->mark[ch] = s->level[ch];
        }
        if (s->mark[ch] > DB_MIN) moving = 1;
    }
    return moving;
}

static int step(Visualizer *v, double dt) {
    VisScopeView *s = &v->scope;
    const int rate = vis_rate(v);
    int n = vis_read_pcm(v, rate / 20), window = rate / 50;
    VisLevels lv;
    if (n > 0) {
        if (window > n) window = n;
        if (window > 1) take_wave(v, n, window);
        vis_pcm_levels(v->pcm, n, 2, &lv);
        s->amp += (1.0 - s->amp) * (1.0 - exp(-dt / UI_M_RISE_S));
    } else {
        s->amp *= exp(-dt / UI_M_FALL_S);
        if (s->amp < 0.004) s->amp = 0;
    }
    int moving = step_meter(s, n > 0 ? &lv : NULL, dt) || s->amp > 0;
    uint32_t now = lv_tick_get();
    if (!moving || now - s->text_ms >= TEXT_MS) {
        s->text_ms = now;
        for (int ch = 0; ch < 2; ch++) {
            char t[16];
            if (s->level[ch] <= DB_MIN)     /* below the scale: no number */
                snprintf(t, sizeof t, "\xE2\x80\x93");
            else
                snprintf(t, sizeof t, "%s%.1f",
                         s->level[ch] < -0.05 ? "\xE2\x88\x92" : "",
                         fabs(s->level[ch]));
            ui_label_set_if_changed(s->db[ch], t);
        }
    }
    return moving;
}

/* A line 2.5 wide with soft edges.  A steep piece is taller, not thicker. */
static void line(VisScene *s, float x0, float y0, float x1, float y1, uint32_t rgb) {
    const float slope = (y1 - y0) / (x1 - x0), k = sqrtf(1 + slope * slope);
    const float half = 0.9f * k, soft = 0.8f * k;
    vis_scene_slice(s, &(VisSlice){ x0, x1, y0 - half - soft, y0 - half,
                                    y1 - half - soft, y1 - half, rgb, 0, 1 });
    vis_scene_slice(s, &(VisSlice){ x0, x1, y0 - half, y0 + half, y1 - half,
                                    y1 + half, rgb, 1, 1 });
    vis_scene_slice(s, &(VisSlice){ x0, x1, y0 + half, y0 + half + soft,
                                    y1 + half, y1 + half + soft, rgb, 1, 0 });
}

/* From the wave to the middle line, fading out on the way. */
static void fill(VisScene *s, float x0, float y0, float x1, float y1, float mid,
                 float half, uint32_t rgb) {
    if ((y0 - mid) * (y1 - mid) < 0) {
        float x = x0 + (x1 - x0) * (mid - y0) / (y1 - y0);
        if (x - x0 > 0.01f) fill(s, x0, y0, x, mid, mid, half, rgb);
        if (x1 - x > 0.01f) fill(s, x, mid, x1, y1, mid, half, rgb);
        return;
    }
    const float a = 0.42f * fabsf((y0 + y1) / 2 - mid) / half;
    if (y0 + y1 < 2 * mid)
        vis_scene_slice(s, &(VisSlice){ x0, x1, y0, mid, y1, mid, rgb, a, 0 });
    else
        vis_scene_slice(s, &(VisSlice){ x0, x1, mid, y0, mid, y1, rgb, 0, a });
}

static void draw_wave(VisScene *s, const float *wave, double amp, float top,
                      float h, uint32_t rgb) {
    const float mid = top + h / 2, k = (float)amp * (h / 2 - 4);
    vis_scene_rect(s, UI_MARGIN, floorf(mid), VIS_WIDE, 1, C_LINE_RGB, 1, 1);
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i + 1 < VIS_WAVE_N; i++) {
            float x = (float)(UI_MARGIN + i * VIS_WAVE_STEP);
            float y0 = mid - wave[i] * k, y1 = mid - wave[i + 1] * k;
            if (pass) line(s, x, y0, x + VIS_WAVE_STEP, y1, rgb);
            else fill(s, x, y0, x + VIS_WAVE_STEP, y1, mid, h / 2, rgb);
        }
}

static void draw(Visualizer *v, VisScene *s) {
    const VisScopeView *p = &v->scope;
    const float open = (float)v->controls.open / 1000.0f, h = wave_h(open);
    draw_wave(s, p->wave[0], p->amp, LEFT_Y + NAME_H, h, C_ACCENT_RGB);
    draw_wave(s, p->wave[1], p->amp, right_y(open) + NAME_H, h, C_SCOPE_R_RGB);
    for (int ch = 0; ch < 2; ch++) {
        const double span = DB_MAX - DB_MIN;
        int lit = (int)lround((p->level[ch] - DB_MIN) / span * CELLS);
        int mark = (int)lround((p->mark[ch] - DB_MIN) / span * CELLS);
        if (mark > CELLS - 1) mark = CELLS - 1;
        float y = meter_y(open) + (float)(ch * (ROW_H + ROW_GAP) + (ROW_H - CELL_H) / 2);
        for (int i = 0; i < CELLS; i++) {
            float x0 = roundf(CELLS_X + (float)i * (CELLS_W + 3) / CELLS);
            float x1 = roundf(CELLS_X + (float)(i + 1) * (CELLS_W + 3) / CELLS) - 3;
            uint32_t rgb = i < lit ? (ch ? C_SCOPE_R_RGB : C_ACCENT_RGB)
                         : i == mark && mark > 0 ? C_STRONG_RGB : C_ELEV_RGB;
            vis_scene_rect(s, x0, y, x1 - x0, CELL_H, rgb, 1, 1);
        }
    }
}

const VisView vis_scope_view = { build, NULL, layout, step, draw };
