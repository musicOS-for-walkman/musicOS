/* ui_unlock.c - see ui_unlock.h. */
#include "frontends/lvgl/ui/ui_unlock.h"

#include <stdlib.h>

#include "frontends/lvgl/ui/ui_motion.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#define W        (UI_SCREEN_W - 2 * UI_MARGIN)
#define KNOB     UI_UNLOCK_H
#define TRAVEL   (W - KNOB)
#define LINE_H   4
#define LINE_Y   ((KNOB - LINE_H) / 2)
#define UNLOCKED (TRAVEL * 65 / 100)
#define REACH    40   /* a finger this far beside the knob still takes it */

struct UiUnlock {
    lv_obj_t *box;
    lv_obj_t *trail;     /* accent line behind the knob */
    lv_obj_t *hint;
    lv_obj_t *knob;
    lv_obj_t *arrow;
    void (*done)(void *ctx);
    void *ctx;
    int x;
    int held;
    int press_px;
    int press_x;
};

static void place(UiUnlock *u, int x) {
    x = x < 0 ? 0 : x > TRAVEL ? TRAVEL : x;
    u->x = x;
    lv_obj_set_x(u->knob, x);
    lv_obj_set_width(u->trail, x > 0 ? x : 1);
    ui_set_hidden(u->trail, x == 0);
    const int opa = 255 - 255 * x * 3 / (2 * TRAVEL);
    lv_obj_set_style_opa(u->hint, (lv_opa_t)(opa > 0 ? opa : 0), 0);
    /* In the accent color once it has left its place. */
    lv_obj_set_style_bg_color(u->knob, x ? C_ACCENT : C_STRONG, 0);
    lv_obj_set_style_text_color(u->arrow, x ? C_ON_ACCENT : C_BG, 0);
}

static void glide_cb(void *var, int32_t x) { place((UiUnlock *)var, (int)x); }

void ui_unlock_reset(UiUnlock *u, int animate) {
    if (!u) return;
    lv_anim_delete(u, glide_cb);
    u->held = 0;
    if (!animate || !u->x) {
        place(u, 0);
        return;
    }
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, u);
    lv_anim_set_values(&a, u->x, 0);
    lv_anim_set_duration(&a, UI_T_BASE);
    lv_anim_set_path_cb(&a, UI_EASE_OUT);
    lv_anim_set_exec_cb(&a, glide_cb);
    lv_anim_start(&a);
}

static void input_cb(lv_event_t *e) {
    UiUnlock *u = (UiUnlock *)lv_event_get_user_data(e);
    const lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_DELETE) {
        lv_anim_delete(u, glide_cb);
        free(u);
        return;
    }
    if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        if (!u->held) return;
        u->held = 0;
        if (u->x < UNLOCKED) {
            ui_unlock_reset(u, 1);
            return;
        }
        place(u, TRAVEL);
        if (u->done) u->done(u->ctx);
        return;
    }
    lv_indev_t *indev = lv_event_get_indev(e);
    if (!indev) return;
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    if (code == LV_EVENT_PRESSED) {
        lv_area_t a;
        lv_obj_get_coords(u->box, &a);
        if (ui_un(p.x - a.x1) > u->x + KNOB + REACH) return;
        lv_anim_delete(u, glide_cb);
        u->held = 1;
        u->press_px = p.x;
        u->press_x = u->x;
    } else if (code == LV_EVENT_PRESSING && u->held) {
        place(u, u->press_x + ui_un(p.x - u->press_px));
    }
}

static lv_obj_t *line(lv_obj_t *parent, int x, int w, lv_color_t color) {
    lv_obj_t *l = ui_obj_new(parent, x, LINE_Y, w, LINE_H);
    lv_obj_set_style_radius(l, LINE_H / 2, 0);
    lv_obj_set_style_bg_color(l, color, 0);
    lv_obj_set_style_bg_opa(l, LV_OPA_COVER, 0);
    lv_obj_set_clickable(l, false);
    return l;
}

UiUnlock *ui_unlock_new(lv_obj_t *parent, int y, const UiFonts *fonts,
                        const char *hint, void (*done)(void *ctx), void *ctx) {
    UiUnlock *u = calloc(1, sizeof(*u));
    if (!u) return NULL;
    u->done = done;
    u->ctx = ctx;
    u->box = ui_obj_new(parent, UI_MARGIN, y, W, KNOB);
    lv_obj_set_clickable(u->box, true);
    ui_mark_interactive(u->box);

    line(u->box, KNOB, W - 2 * KNOB, C_TRACK);
    u->trail = line(u->box, KNOB / 2, 1, C_ACCENT);
    lv_obj_set_style_bg_grad_color(u->trail, C_ACCENT, 0);
    lv_obj_set_style_bg_grad_dir(u->trail, LV_GRAD_DIR_HOR, 0);
    lv_obj_set_style_bg_main_opa(u->trail, 0, 0);

    lv_obj_t *ring = ui_obj_new(u->box, W - KNOB, 0, KNOB, KNOB);
    lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(ring, 2, 0);
    lv_obj_set_style_border_color(ring, C_DIVIDER, 0);
    lv_obj_set_clickable(ring, false);

    /* The text stands in a gap of the line. */
    u->hint = ui_label_new(u->box, hint, fonts->text_base, C_MUTED, 0, 0);
    lv_obj_set_style_bg_color(u->hint, C_BG, 0);
    lv_obj_set_style_bg_opa(u->hint, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(u->hint, 16, 0);
    lv_obj_center(u->hint);

    u->knob = ui_obj_new(u->box, 0, 0, KNOB, KNOB);
    lv_obj_set_style_radius(u->knob, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(u->knob, LV_OPA_COVER, 0);
    lv_obj_set_clickable(u->knob, false);
    u->arrow = ui_label_new(u->knob, LV_SYMBOL_RIGHT, ui_icon(32), C_BG, 0, 0);
    lv_obj_center(u->arrow);

    static const lv_event_code_t codes[] = { LV_EVENT_PRESSED, LV_EVENT_PRESSING,
        LV_EVENT_RELEASED, LV_EVENT_PRESS_LOST, LV_EVENT_DELETE };
    for (unsigned i = 0; i < sizeof(codes) / sizeof(codes[0]); i++)
        lv_obj_add_event_cb(u->box, input_cb, codes[i], u);
    place(u, 0);
    return u;
}
