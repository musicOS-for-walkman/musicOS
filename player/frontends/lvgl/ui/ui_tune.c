/* ui_tune.c - see ui_tune.h. */
#include "frontends/lvgl/ui/ui_tune.h"

#include "frontends/lvgl/ui/ui_controls.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#define VALUE_W   56
#define VALUE_W_L 92
#define COL_GAP   16
#define TEXT_H    29
#define HIT_H     60

UiTune ui_tune(lv_obj_t *parent, int y, const UiFonts *fonts, const char *name,
               int name_w, int min, int max, lv_event_cb_t slide_cb,
               lv_event_cb_t value_cb, void *user) {
    UiTune t = {0};
    const int vw = value_cb ? VALUE_W_L : VALUE_W;
    const int vx = UI_SCREEN_W - UI_MARGIN - vw;
    const int sx = UI_MARGIN + name_w + COL_GAP;
    t.row = ui_obj_new(parent, 0, y, UI_SCREEN_W, UI_TUNE_H);
    lv_obj_remove_flag(t.row, LV_OBJ_FLAG_CLICKABLE);
    t.name = ui_label_new(t.row, name, fonts->text_base, C_TEXT, UI_MARGIN,
                          (UI_TUNE_H - TEXT_H) / 2);
    ui_label_dot(t.name, name_w, TEXT_H, LV_TEXT_ALIGN_LEFT);
    if (ui_text_width(t.name, name) > name_w)
        lv_obj_set_style_text_font(t.name, fonts->text_xs, 0);

    t.slider = ui_slider(t.row, sx, (UI_TUNE_H - UI_SLIDER_H) / 2,
                         vx - COL_GAP - sx, min, max, min < 0 && max > 0 ? 0 : min);
    lv_obj_add_event_cb(t.slider, slide_cb, LV_EVENT_VALUE_CHANGED, user);

    if (value_cb) {
        /* Covers the whole column, so the small text is easy to hit. */
        t.hit = ui_obj_new(t.row, vx, (UI_TUNE_H - HIT_H) / 2, vw + UI_MARGIN, HIT_H);
        lv_obj_add_flag(t.hit, LV_OBJ_FLAG_CLICKABLE);
        ui_mark_interactive(t.hit);
        lv_obj_set_style_opa(t.hit, LV_OPA_50, LV_STATE_PRESSED);
        lv_obj_add_event_cb(t.hit, value_cb, LV_EVENT_CLICKED, user);
    }
    t.value = ui_label_new(t.hit ? t.hit : t.row, "", fonts->text_sm, C_MUTED, 0, 0);
    lv_obj_set_style_text_align(t.value, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_align(t.value, LV_ALIGN_RIGHT_MID, -UI_MARGIN, 0);
    if (value_cb) {
        lv_obj_set_style_border_side(t.value, LV_BORDER_SIDE_BOTTOM, 0);
        lv_obj_set_style_border_width(t.value, 1, 0);
        lv_obj_set_style_border_color(t.value, C_DIVIDER, 0);
        lv_obj_set_style_border_opa(t.value, LV_OPA_COVER, 0);
        lv_obj_set_style_pad_bottom(t.value, 2, 0);
    }
    return t;
}

void ui_tune_set(UiTune *t, int v, const char *text, int off) {
    if (!t || !t->slider) return;
    if (lv_slider_get_value(t->slider) != v)
        lv_slider_set_value(t->slider, v, LV_ANIM_OFF);
    ui_label_set_if_changed(t->value, text);
    if (lv_obj_has_state(t->slider, LV_STATE_DISABLED) == (off != 0)) return;
    ui_slider_set_disabled(t->slider, off);
    lv_obj_set_style_text_color(t->name, off ? C_DIM : C_TEXT, 0);
    lv_obj_set_style_text_color(t->value, off ? C_DIM : C_MUTED, 0);
    if (t->hit) lv_obj_set_state(t->hit, LV_STATE_DISABLED, off ? 1 : 0);
}
