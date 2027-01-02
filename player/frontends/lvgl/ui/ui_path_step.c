/* ui_path_step.c - see ui_path_step.h. */
#include "frontends/lvgl/ui/ui_path_step.h"

#include "frontends/lvgl/ui/ui_rows.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#define ICON_PX  32
#define LINE_X   (UI_MARGIN + 15)
#define LINE_W   4
#define LINE_H   22
#define TEXT_X   (UI_MARGIN + 34 + 20)
#define ARROW_PX 24
#define VALUE_W  112
#define VALUE_X  (UI_SCREEN_W - UI_MARGIN - ARROW_PX - 6 - VALUE_W)

static lv_obj_t *piece(lv_obj_t *row, int y) {
    lv_obj_t *o = ui_obj_new(row, LINE_X, y, LINE_W, LINE_H);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    return o;
}

static void set_piece(lv_obj_t *o, UiPathLine line) {
    lv_obj_set_style_bg_opa(o, line == UI_PATH_NONE ? LV_OPA_TRANSP : LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(o, line == UI_PATH_CHANGED ? C_ACCENT : C_MUTED, 0);
}

void ui_path_step(UiPathStep *out, lv_obj_t *parent, int y, const UiFonts *fonts,
                  const char *icon, const char *title, lv_event_cb_t cb, void *user) {
    lv_obj_t *row = ui_obj_new(parent, 0, y, UI_SCREEN_W, UI_ROW_L);
    out->row = row;
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(row);
    lv_obj_set_style_bg_color(row, C_HOVER, LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_add_event_cb(row, cb, LV_EVENT_CLICKED, user);
    out->up = piece(row, 0);
    out->down = piece(row, UI_ROW_L - LINE_H);
    out->icon = ui_label_new(row, icon, ui_icon(ICON_PX), C_TEXT, UI_MARGIN + 1,
                             (UI_ROW_L - ICON_PX) / 2);
    const int w = VALUE_X - TEXT_X - UI_GAP;
    out->title = ui_label_new(row, title, fonts->text_md, C_TEXT, TEXT_X, 17);
    ui_label_dot(out->title, w, 32, LV_TEXT_ALIGN_LEFT);
    out->sub = ui_label_new(row, "", fonts->text_xs, C_DIM, TEXT_X, 50);
    ui_label_dot(out->sub, w, 26, LV_TEXT_ALIGN_LEFT);
    out->value = ui_label_new(row, "", fonts->text_sm, C_MUTED, 0, 0);
    ui_label_dot(out->value, VALUE_W, 27, LV_TEXT_ALIGN_RIGHT);
    lv_obj_set_pos(out->value, VALUE_X, (UI_ROW_L - 27) / 2);
    lv_obj_t *arrow = ui_label_new(row, LV_SYMBOL_RIGHT, ui_icon(ARROW_PX), C_CHEVRON, 0, 0);
    lv_obj_align(arrow, LV_ALIGN_RIGHT_MID, -UI_MARGIN, 0);
    out->line = ui_line(row, TEXT_X, UI_ROW_L - 1, UI_SCREEN_W - UI_MARGIN - TEXT_X);
}

void ui_path_step_set(UiPathStep *s, UiStepState state, const char *sub,
                      const char *value, UiPathLine above, UiPathLine below) {
    const int on = state == UI_STEP_ON, off = state == UI_STEP_OFF;
    ui_label_set_if_changed(s->sub, sub);
    ui_label_set_if_changed(s->value, value);
    lv_obj_set_style_text_color(s->icon, on ? C_ACCENT : off ? C_CHEVRON : C_TEXT, 0);
    lv_obj_set_style_text_color(s->title, off ? C_DIM : C_TEXT, 0);
    lv_obj_set_style_text_color(s->value, on ? C_ACCENT : C_MUTED, 0);
    set_piece(s->up, above);
    set_piece(s->down, below);
    ui_set_hidden(s->line, below == UI_PATH_NONE);
}
