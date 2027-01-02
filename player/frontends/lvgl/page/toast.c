/* page_toast.c - see page_toast.h. */
#include "frontends/lvgl/page/toast.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#include <stdlib.h>

struct Toast {
    lv_obj_t *label;
    lv_timer_t *timer;
};

static void toast_hide_cb(lv_timer_t *t) {
    Toast *toast = (Toast *)lv_timer_get_user_data(t);
    if (!toast) return;
    ui_set_hidden(toast->label, 1);
    lv_timer_pause(t);
}

Toast *toast_create(lv_obj_t *parent, const UiFonts *fonts) {
    if (!parent || !fonts) return NULL;
    Toast *t = calloc(1, sizeof(*t));
    if (!t) return NULL;

    lv_obj_t *l = ui_label_new_overflow(parent, "", fonts->text_xs, C_TEXT, 0, 0);
    lv_obj_set_style_bg_color(l, C_TRACK, 0);
    lv_obj_set_style_bg_opa(l, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(l, 1, 0);
    lv_obj_set_style_border_color(l, C_DIVIDER, 0);
    lv_obj_set_style_radius(l, UI_RADIUS_M, 0);
    lv_obj_set_style_pad_left(l, UI_MARGIN, 0);
    lv_obj_set_style_pad_right(l, UI_MARGIN, 0);
    lv_obj_set_style_pad_top(l, 16, 0);
    lv_obj_set_style_pad_bottom(l, 16, 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
    lv_obj_align(l, LV_ALIGN_BOTTOM_MID, 0, -UI_MARGIN);
    ui_set_hidden(l, 1);

    t->label = l;
    t->timer = lv_timer_create(toast_hide_cb, 1700, t);
    lv_timer_pause(t->timer);
    return t;
}

void toast_show(Toast *t, const char *text) {
    if (!t || !t->label) return;
    lv_label_set_text(t->label, text);
    ui_set_hidden(t->label, 0);
    lv_obj_align(t->label, LV_ALIGN_BOTTOM_MID, 0, -UI_MARGIN);
    if (t->timer) {
        lv_timer_reset(t->timer);
        lv_timer_resume(t->timer);
    }
}

void toast_raise(Toast *t) {
    if (t && t->label) lv_obj_move_foreground(t->label);
}

lv_obj_t *toast_obj(const Toast *t) { return t ? t->label : NULL; }

int toast_visible(const Toast *t) {
    return t && t->label && !lv_obj_has_flag(t->label, LV_OBJ_FLAG_HIDDEN);
}

void toast_destroy(Toast *t) {
    if (!t) return;
    /* The label belongs to the screen root, which ui.c deletes. */
    free(t);
}
