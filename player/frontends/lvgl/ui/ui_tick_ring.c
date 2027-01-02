/* ui_tick_ring.c - see ui_tick_ring.h. */
#include "frontends/lvgl/ui/ui_tick_ring.h"

#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#include <math.h>
#include <stdlib.h>

#define TICKS    100
#define MID      (UI_TICK_RING / 2)
#define R_OUT    152
#define R_IN     132
#define R_IN_TEN 124        /* every tenth tick is longer */
#define TICK_W   3
#define STEP_MS  100        /* once around in ten seconds */
#define LIGHT    3          /* ticks in the travelling light */
#define CHECK    104        /* the 24 grid of the icons, this large */
#define CHECK_W  6.5f

typedef struct {
    lv_obj_t *obj;
    lv_timer_t *timer;      /* only while the light moves */
    int percent;
    UiRingKind kind;
    int head;
} Ring;

/* `i` may run past a full turn. */
static void tick_points(const lv_area_t *box, int i, lv_point_precise_t p[2]) {
    i = (i % TICKS + TICKS) % TICKS;
    const double a = i * 2.0 * M_PI / TICKS - M_PI / 2.0;
    const int r[2] = { i % 10 ? R_IN : R_IN_TEN, R_OUT };
    for (int k = 0; k < 2; k++) {
        p[k].x = (lv_value_precise_t)(box->x1 + ui_scale() * (MID + r[k] * cos(a)));
        p[k].y = (lv_value_precise_t)(box->y1 + ui_scale() * (MID + r[k] * sin(a)));
    }
}

static void redraw_ticks(Ring *r, int first, int count) {
    lv_area_t box, dirty;
    lv_obj_get_coords(r->obj, &box);
    for (int i = 0; i < count; i++) {
        lv_point_precise_t p[2];
        tick_points(&box, first + i, p);
        const int pad = ui_sz(TICK_W) + 1;
        dirty.x1 = (int32_t)LV_MIN(p[0].x, p[1].x) - pad;
        dirty.x2 = (int32_t)LV_MAX(p[0].x, p[1].x) + pad;
        dirty.y1 = (int32_t)LV_MIN(p[0].y, p[1].y) - pad;
        dirty.y2 = (int32_t)LV_MAX(p[0].y, p[1].y) + pad;
        lv_obj_invalidate_area(r->obj, &dirty);
    }
}

static void line(lv_layer_t *layer, lv_draw_line_dsc_t *d, const lv_point_precise_t p[2]) {
    d->p1 = p[0];
    d->p2 = p[1];
    lv_draw_line(layer, d);
}

static void draw_check(lv_layer_t *layer, const lv_area_t *box) {
    static const float at[3][2] = { { 5, 12.5f }, { 10, 17.5f }, { 19.5f, 7 } };
    lv_point_precise_t p[3];
    for (int i = 0; i < 3; i++) {
        p[i].x = (lv_value_precise_t)(box->x1 + ui_scale() *
                                      (MID + (at[i][0] - 12) * CHECK / 24.0));
        p[i].y = (lv_value_precise_t)(box->y1 + ui_scale() *
                                      (MID + (at[i][1] - 12) * CHECK / 24.0));
    }
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.width = (int32_t)(CHECK_W * ui_scale() + 0.5f);
    d.round_start = d.round_end = 1;
    d.color = C_STRONG;
    line(layer, &d, p);
    line(layer, &d, p + 1);
}

static void draw_cb(lv_event_t *e) {
    Ring *r = lv_event_get_user_data(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t box;
    lv_obj_get_coords(r->obj, &box);
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.width = ui_sz(TICK_W);
    d.round_start = d.round_end = 1;
    lv_point_precise_t p[2];
    for (int i = 0; i < TICKS; i++) {
        d.color = i >= r->percent ? C_DIVIDER
                  : r->kind == UI_RING_STOPPED ? C_MUTED : C_ACCENT;
        tick_points(&box, i, p);
        line(layer, &d, p);
    }
    static const lv_opa_t soft[LIGHT] = { LV_OPA_90, LV_OPA_50, LV_OPA_20 };
    d.color = C_STRONG;
    for (int i = 0; r->timer && i < LIGHT; i++) {
        d.opa = soft[i];
        tick_points(&box, r->head - i, p);
        line(layer, &d, p);
    }
    if (r->kind == UI_RING_DONE) draw_check(layer, &box);
}

static void step_cb(lv_timer_t *t) {
    Ring *r = lv_timer_get_user_data(t);
    r->head = (r->head + 1) % TICKS;
    redraw_ticks(r, r->head - LIGHT, LIGHT + 1);
}

static void delete_cb(lv_event_t *e) {
    Ring *r = lv_event_get_user_data(e);
    if (r->timer) lv_timer_delete(r->timer);
    free(r);
}

lv_obj_t *ui_tick_ring(lv_obj_t *parent, int x, int y) {
    Ring *r = calloc(1, sizeof(*r));
    if (!r) return NULL;
    r->obj = ui_obj_new(parent, x, y, UI_TICK_RING, UI_TICK_RING);
    lv_obj_remove_flag(r->obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_user_data(r->obj, r);
    r->head = TICKS - 1;
    lv_obj_add_event_cb(r->obj, draw_cb, LV_EVENT_DRAW_MAIN, r);
    lv_obj_add_event_cb(r->obj, delete_cb, LV_EVENT_DELETE, r);
    return r->obj;
}

void ui_tick_ring_set(lv_obj_t *ring, int percent, UiRingKind kind, int moving) {
    Ring *r = ring ? lv_obj_get_user_data(ring) : NULL;
    if (!r) return;
    percent = percent < 0 ? 0 : percent > TICKS ? TICKS : percent;
    if (!moving != !r->timer) {
        if (moving) {
            r->timer = lv_timer_create(step_cb, STEP_MS, r);
        } else {
            lv_timer_delete(r->timer);
            r->timer = NULL;
        }
        redraw_ticks(r, r->head - LIGHT + 1, LIGHT);
    }
    if (kind != r->kind) {
        lv_obj_invalidate(ring);
    } else if (percent != r->percent) {
        const int low = LV_MIN(percent, r->percent);
        redraw_ticks(r, low, LV_MAX(percent, r->percent) - low);
    }
    r->kind = kind;
    r->percent = percent;
}
