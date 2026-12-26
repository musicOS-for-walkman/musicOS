/* ui_widgets.c - see ui_widgets.h. */
#include "frontends/lvgl/ui/ui_widgets.h"
#include "frontends/lvgl/ui/ui_theme.h"

#include <string.h>

lv_obj_t *ui_obj_new(lv_obj_t *parent, int x, int y, int w, int h) {
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_pad_all(o, 0, 0);
    return o;
}

lv_obj_t *ui_label_new(lv_obj_t *parent, const char *text, const lv_font_t *font,
                       lv_color_t color, int x, int y) {
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, color, 0);
    lv_obj_set_style_pad_all(l, 0, 0);
    lv_obj_set_pos(l, x, y);
    return l;
}

lv_obj_t *ui_label_new_overflow(lv_obj_t *parent, const char *text,
                                const lv_font_t *font, lv_color_t color,
                                int x, int y) {
    lv_obj_t *l = ui_label_new(parent, text, font, color, x, y);
    lv_obj_add_flag(l, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    return l;
}

void ui_label_set_if_changed(lv_obj_t *label, const char *text) {
    if (!label) return;
    if (!text) text = "";
    const char *cur = lv_label_get_text(label);
    if (!cur || strcmp(cur, text) != 0) lv_label_set_text(label, text);
}

void ui_label_dot(lv_obj_t *label, int w, int h, lv_text_align_t align) {
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    lv_obj_set_size(label, w, h);
    lv_obj_set_style_text_align(label, align, 0);
    lv_obj_clear_flag(label, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
}

void ui_label_dot_overflow(lv_obj_t *label, int w, int h, lv_text_align_t align) {
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    lv_obj_set_size(label, w, h);
    lv_obj_set_style_text_align(label, align, 0);
}

void ui_set_hidden(lv_obj_t *obj, int hidden) {
    if (!obj) return;
    if (hidden) lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_clear_flag(obj, LV_OBJ_FLAG_HIDDEN);
}

void ui_set_layered_opa(lv_obj_t *obj, lv_opa_t opa) {
    if (obj) lv_obj_set_style_opa_layered(obj, opa, 0);
}

void ui_mark_interactive(lv_obj_t *obj) {
    if (obj) lv_obj_add_flag(obj, LV_OBJ_FLAG_USER_1);
}

void ui_style_pressed(lv_obj_t *obj, lv_color_t bg) {
    lv_obj_set_style_bg_color(obj, bg, LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_STATE_PRESSED);
}

static int obj_pressed_deep(lv_obj_t *obj, int depth) {
    if (!obj || depth > 8) return 0;
    if (lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN)) return 0;
    if (lv_obj_has_state(obj, LV_STATE_PRESSED)) return 1;
    uint32_t n = lv_obj_get_child_count(obj);
    for (uint32_t i = 0; i < n; i++)
        if (obj_pressed_deep(lv_obj_get_child(obj, (int32_t)i), depth + 1))
            return 1;
    return 0;
}

int ui_obj_pressed_deep(lv_obj_t *obj) { return obj_pressed_deep(obj, 0); }

lv_obj_t *ui_button(lv_obj_t *parent, int x, int y, int w, int h,
                    const char *text, const lv_font_t *font, UiButtonKind kind,
                    lv_event_cb_t cb, void *user) {
    lv_obj_t *btn = ui_obj_new(parent, x, y, w, h);
    lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(btn);
    lv_obj_set_style_radius(btn, 4, 0);

    lv_color_t label_color;
    if (kind == UI_BTN_OUTLINE) {
        lv_obj_set_style_border_width(btn, 1, 0);
        lv_obj_set_style_border_color(btn, C_LINE, 0);
        lv_obj_set_style_border_opa(btn, LV_OPA_COVER, 0);
        ui_style_pressed(btn, C_HOVER);
        label_color = C_TEXT;
    } else {
        lv_obj_set_style_bg_color(btn, kind == UI_BTN_ACCENT ? C_ACCENT : C_WARN, 0);
        lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
        ui_style_pressed(btn, kind == UI_BTN_ACCENT ? C_ACCENT_HI : C_PRESS);
        label_color = C_BG;
    }

    if (cb) lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, user);
    lv_obj_t *l = ui_label_new(btn, text, font, label_color, 0, 0);
    lv_obj_center(l);
    return btn;
}
