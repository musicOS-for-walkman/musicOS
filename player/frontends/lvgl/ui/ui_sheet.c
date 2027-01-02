/* ui_sheet.c - see ui_sheet.h. */
#include "frontends/lvgl/ui/ui_sheet.h"

#include "frontends/lvgl/ui/ui_controls.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#define GRIP_W   36
#define GRIP_H   4
#define CLOSE_PX 24

static void stop_cb(lv_event_t *e) { lv_event_stop_bubbling(e); }

lv_obj_t *ui_sheet(lv_obj_t *parent, int h) {
    lv_obj_t *sheet = ui_card(parent, 0, UI_CONTENT_H - h, UI_SCREEN_W, h);
    lv_obj_add_flag(sheet, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(sheet);
    lv_obj_add_event_cb(sheet, stop_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *grip = ui_obj_new(sheet, (UI_SCREEN_W - GRIP_W) / 2, 10, GRIP_W,
                                GRIP_H);
    lv_obj_set_style_bg_color(grip, C_DIVIDER, 0);
    lv_obj_set_style_bg_opa(grip, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(grip, LV_RADIUS_CIRCLE, 0);
    return sheet;
}

void ui_sheet_open(UiSheet *out, lv_obj_t *parent, const UiFonts *fonts, int h,
                   const char *title, const char *sub, lv_event_cb_t close_cb,
                   void *user) {
    *out = (UiSheet){0};
    lv_obj_t *shade = ui_obj_new(parent, 0, 0, UI_SCREEN_W, UI_CONTENT_H);
    lv_obj_set_style_bg_color(shade, C_SCRIM, 0);
    lv_obj_set_style_bg_opa(shade, LV_OPA_70, 0);
    lv_obj_add_flag(shade, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(shade);
    lv_obj_add_event_cb(shade, close_cb, LV_EVENT_CLICKED, user);
    out->shade = shade;
    out->sheet = ui_sheet(shade, h);

    int w = UI_SCREEN_W - 2 * UI_MARGIN - UI_TOUCH;
    out->title = ui_label_new(out->sheet, title, fonts->text_lg, C_STRONG,
                              UI_MARGIN, sub ? 20 : 32);
    ui_label_dot(out->title, w, 38, LV_TEXT_ALIGN_LEFT);
    if (sub) {
        out->sub = ui_label_new(out->sheet, sub, fonts->text_xs, C_DIM,
                                UI_MARGIN, 58);
        ui_label_dot(out->sub, w, 24, LV_TEXT_ALIGN_LEFT);
    }
    ui_icon_button(out->sheet,
                   UI_SCREEN_W - UI_MARGIN - (UI_TOUCH + CLOSE_PX) / 2, 14,
                   UI_TOUCH, UI_TOUCH, LV_SYMBOL_CLOSE, CLOSE_PX, C_MUTED,
                   close_cb, user);

    lv_obj_t *body = ui_obj_new(out->sheet, 0, UI_SHEET_HEAD, UI_SCREEN_W,
                                h - UI_SHEET_HEAD);
    lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(body, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(body, LV_SCROLLBAR_MODE_OFF);
    /* Only chaining to the page behind is off; the GPU panel follows the same
     * scroll position. */
    lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLL_ELASTIC);
    lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLL_MOMENTUM);
    lv_obj_clear_flag(body, LV_OBJ_FLAG_SCROLL_CHAIN);
    out->body = body;
}
