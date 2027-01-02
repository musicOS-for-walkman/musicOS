/* ui_key.c - see ui_key.h. */
#include "frontends/lvgl/ui/ui_key.h"

#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"

void ui_key_set(lv_obj_t *key, const char *text, int on, int off) {
    lv_obj_t *l = lv_obj_get_child(key, 0);
    if (text) ui_label_set_if_changed(l, text);
    lv_obj_set_style_bg_color(key, on ? C_STRONG : C_ELEV, 0);
    lv_obj_set_style_bg_opa(key, off ? LV_OPA_TRANSP : LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(l, off ? C_DISABLED : on ? C_BG : C_TEXT, 0);
    lv_obj_set_state(key, LV_STATE_DISABLED, off ? 1 : 0);
}

lv_obj_t *ui_key(lv_obj_t *parent, int x, int y, int w, int h, const char *text,
                 const lv_font_t *font, lv_event_cb_t cb, void *user) {
    lv_obj_t *key = ui_obj_new(parent, x, y, w, h);
    lv_obj_add_flag(key, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(key);
    lv_obj_set_style_radius(key, UI_RADIUS_M, 0);
    lv_obj_set_style_bg_color(key, C_TRACK, LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(key, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_add_event_cb(key, cb, LV_EVENT_CLICKED, user);
    lv_obj_center(ui_label_new(key, text, font, C_TEXT, 0, 0));
    ui_key_set(key, NULL, 0, 0);
    return key;
}
