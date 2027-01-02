/* ui_level.c - see ui_level.h. */
#include "frontends/lvgl/ui/ui_level.h"

#include <stdio.h>
#include <stdlib.h>

#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#define PAD      16      /* half a cap and air above and below the scale */
#define STEP     2       /* one tick */
#define NUMBERED 20      /* a longer tick with its number */
#define NUM_W    38
#define LONG_X   48
#define SHORT_X  68
#define TICK_END 120
#define TICK_H   3
#define CAP_X    44
#define CAP_W    80
#define CAP_H    16
#define CAP_AIR  4       /* of the page color, so the cap reads on the ticks */

static void fill_rect(lv_layer_t *layer, int x0, int y0, int x1, int y1,
                      int radius, lv_color_t color, lv_opa_t opa) {
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = color;
    d.bg_opa = opa;
    d.radius = ui_sz(radius);
    const lv_area_t a = { x0, y0, x1 - 1, y1 - 1 };
    lv_draw_rect(layer, &d, &a);
}

/* ---- volume scale ------------------------------------------------------ */

struct UiVolumeScale {
    lv_obj_t *obj;
    const lv_font_t *font;
    int h;
    int max;
    int value;
    int held;
    int dim;
};

/* Distance of a value from the top of the object, design px. */
static int value_y(const UiVolumeScale *s, int v) {
    return s->h - PAD - v * (s->h - 2 * PAD) / s->max;
}

static void draw_scale(UiVolumeScale *s, lv_event_t *e) {
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(s->obj, &a);
    const int k = ui_scale();
    for (int v = 0; v <= s->max; v += STEP) {
        const int big = v % NUMBERED == 0;
        const int y = a.y1 + value_y(s, v) * k;
        const int top = y - TICK_H * k / 2;
        if (top > layer->_clip_area.y2 + 20 * k ||
            top < layer->_clip_area.y1 - 20 * k) continue;
        /* Below the cap the accent color, fainter towards the bottom. */
        const int on = v <= s->value;
        const int opa = 140 + v * 115 * 2 / s->max;
        fill_rect(layer, a.x1 + (big ? LONG_X : SHORT_X) * k, top,
                  a.x1 + TICK_END * k, top + TICK_H * k, TICK_H,
                  on ? C_ACCENT : C_DISABLED,
                  on ? (lv_opa_t)(opa > 255 ? 255 : opa) : LV_OPA_COVER);
        if (!big) continue;
        char num[8];
        snprintf(num, sizeof(num), "%d", v);
        lv_draw_label_dsc_t d;
        lv_draw_label_dsc_init(&d);
        d.font = s->font;
        d.color = C_MUTED;
        d.align = LV_TEXT_ALIGN_RIGHT;
        d.text = num;
        d.text_local = 1;
        const int lh = lv_font_get_line_height(s->font);
        const lv_area_t t = { a.x1, y - lh / 2, a.x1 + NUM_W * k, y - lh / 2 + lh };
        lv_draw_label(layer, &d, &t);
    }
    const int y = a.y1 + value_y(s, s->value) * k;
    fill_rect(layer, a.x1 + (CAP_X - CAP_AIR) * k,
              y - (CAP_H / 2 + CAP_AIR) * k, a.x1 + (CAP_X + CAP_W + CAP_AIR) * k,
              y + (CAP_H / 2 + CAP_AIR) * k, CAP_H, C_BG, LV_OPA_COVER);
    fill_rect(layer, a.x1 + CAP_X * k, y - CAP_H / 2 * k,
              a.x1 + (CAP_X + CAP_W) * k, y + CAP_H / 2 * k, CAP_H,
              s->dim ? C_DIM : C_STRONG, LV_OPA_COVER);
}

static void move_to(UiVolumeScale *s, int v) {
    v = v < 0 ? 0 : v > s->max ? s->max : v;
    if (v == s->value) return;
    lv_area_t a;
    lv_obj_get_coords(s->obj, &a);
    const int y0 = value_y(s, v > s->value ? v : s->value);
    const int y1 = value_y(s, v > s->value ? s->value : v);
    s->value = v;
    a.y2 = a.y1 + (y1 + PAD) * ui_scale();
    a.y1 += (y0 - PAD) * ui_scale();
    lv_obj_invalidate_area(s->obj, &a);
}

static void scale_cb(lv_event_t *e) {
    UiVolumeScale *s = (UiVolumeScale *)lv_event_get_user_data(e);
    switch (lv_event_get_code(e)) {
    case LV_EVENT_DRAW_MAIN:
        draw_scale(s, e);
        break;
    case LV_EVENT_PRESSED:
    case LV_EVENT_PRESSING: {
        lv_indev_t *indev = lv_event_get_indev(e);
        if (!indev) break;
        lv_point_t p;
        lv_area_t a;
        lv_indev_get_point(indev, &p);
        lv_obj_get_coords(s->obj, &a);
        s->held = 1;
        const int span = s->h - 2 * PAD;
        const int up = s->h - PAD - ui_un(p.y - a.y1);
        const int before = s->value;
        move_to(s, (up * s->max + span / 2) / span);
        if (s->value != before)
            lv_obj_send_event(s->obj, LV_EVENT_VALUE_CHANGED, NULL);
        break;
    }
    case LV_EVENT_RELEASED:
    case LV_EVENT_PRESS_LOST:
        s->held = 0;
        break;
    case LV_EVENT_DELETE:
        free(s);
        break;
    default:
        break;
    }
}

UiVolumeScale *ui_vscale_new(lv_obj_t *parent, int x, int y, int h, int max,
                             const UiFonts *fonts, lv_event_cb_t cb, void *user) {
    UiVolumeScale *s = calloc(1, sizeof(*s));
    if (!s) return NULL;
    s->font = fonts->text_xs;
    s->h = h;
    s->max = max;
    s->obj = ui_obj_new(parent, x, y, UI_VSCALE_W, h);
    lv_obj_add_flag(s->obj, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(s->obj);
    static const lv_event_code_t codes[] = { LV_EVENT_DRAW_MAIN, LV_EVENT_PRESSED,
        LV_EVENT_PRESSING, LV_EVENT_RELEASED, LV_EVENT_PRESS_LOST,
        LV_EVENT_DELETE };
    for (unsigned i = 0; i < sizeof(codes) / sizeof(codes[0]); i++)
        lv_obj_add_event_cb(s->obj, scale_cb, codes[i], s);
    if (cb) lv_obj_add_event_cb(s->obj, cb, LV_EVENT_VALUE_CHANGED, user);
    return s;
}

lv_obj_t *ui_vscale_obj(const UiVolumeScale *s) { return s ? s->obj : NULL; }

void ui_vscale_set_height(UiVolumeScale *s, int h) {
    if (!s || s->h == h) return;
    s->h = h;
    lv_obj_set_height(s->obj, h);
    lv_obj_invalidate(s->obj);
}

void ui_vscale_set(UiVolumeScale *s, int value) {
    if (s && !s->held) move_to(s, value);
}

int ui_vscale_value(const UiVolumeScale *s) { return s ? s->value : 0; }

int ui_vscale_held(const UiVolumeScale *s) { return s && s->held; }

void ui_vscale_set_dim(UiVolumeScale *s, int dim) {
    if (!s || s->dim == dim) return;
    s->dim = dim;
    lv_obj_invalidate(s->obj);
}

/* ---- level meter ------------------------------------------------------- */

static void meter_cb(lv_event_t *e) {
    lv_obj_t *o = lv_event_get_target(e);
    const int on = (int)(intptr_t)lv_obj_get_user_data(o);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    const int k = ui_scale();
    for (int i = 0; i < UI_METER_CELLS; i++) {
        const int x = a.x1 + i * 16 * k;
        fill_rect(layer, x, a.y1, x + 12 * k, a.y1 + UI_METER_H * k, 2,
                  i < on ? C_SCOPE_R : C_ELEV, LV_OPA_COVER);
    }
}

lv_obj_t *ui_meter_new(lv_obj_t *parent, int x, int y) {
    lv_obj_t *o = ui_obj_new(parent, x, y, UI_METER_W, UI_METER_H);
    lv_obj_add_event_cb(o, meter_cb, LV_EVENT_DRAW_MAIN, NULL);
    return o;
}

void ui_meter_set(lv_obj_t *meter, int cells) {
    const int old = (int)(intptr_t)lv_obj_get_user_data(meter);
    cells = cells < 0 ? 0 : cells > UI_METER_CELLS ? UI_METER_CELLS : cells;
    if (cells == old) return;
    lv_obj_set_user_data(meter, (void *)(intptr_t)cells);
    lv_area_t a;
    lv_obj_get_coords(meter, &a);
    const int x = a.x1, k = ui_scale();
    a.x1 = x + (cells < old ? cells : old) * 16 * k;
    a.x2 = x + (cells < old ? old : cells) * 16 * k;
    lv_obj_invalidate_area(meter, &a);
}
