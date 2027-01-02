/* ui_state.c - see ui_state.h. */
#include "frontends/lvgl/ui/ui_state.h"

#include "frontends/lvgl/ui/ui_controls.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#define INNER_W    (UI_SCREEN_W - 2 * UI_MARGIN)
#define ICON_PX    40
#define SPINNER_PX 72
#define STEP_H     48
#define STEP_X     84
#define STEP_DOT   8
#define LINES      4

static lv_obj_t *centred(lv_obj_t *body, const char *text,
                         const lv_font_t *font, lv_color_t color) {
    lv_obj_t *l = ui_label_new(body, text, font, color, UI_MARGIN, 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, INNER_W);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_line_space(l, 4, 0);
    return l;
}

static int height_of(lv_obj_t *o) {
    lv_obj_update_layout(o);
    return ui_un((int)lv_obj_get_height(o));
}

void ui_state_page(lv_obj_t *body, const UiFonts *fonts,
                   const UiStateParams *p) {
    int bottom = UI_BODY_H - UI_MARGIN;
    if (p->close) {
        bottom -= UI_BUTTON_H;
        ui_button(body, UI_MARGIN, bottom, INNER_W, UI_BUTTON_H, p->close,
                  fonts->text_md, UI_BTN_OUTLINE, p->close_cb, p->user);
        bottom -= UI_GAP;
    }
    if (p->action) {
        bottom -= UI_BUTTON_H;
        ui_button(body, UI_MARGIN, bottom, INNER_W, UI_BUTTON_H, p->action,
                  fonts->text_md, UI_BTN_ACCENT, p->action_cb, p->user);
    }

    lv_obj_t *line[LINES];
    int gap[LINES], n = 0, h = 0;
    line[n] = centred(body, p->icon, ui_icon(ICON_PX), p->warn ? C_WARN : C_MUTED);
    gap[n++] = 0;
    line[n] = centred(body, p->title, fonts->text_lg, C_STRONG);
    gap[n++] = UI_MARGIN;
    if (p->text && p->text[0]) {
        line[n] = centred(body, p->text, fonts->text_base, C_MUTED);
        gap[n++] = UI_GAP;
    }
    if (p->note && p->note[0]) {
        line[n] = centred(body, p->note, fonts->text_sm, C_DIM);
        gap[n++] = UI_GAP;
    }
    for (int i = 0; i < n; i++) h += gap[i] + height_of(line[i]);
    int y = (bottom - h) / 2;
    if (y < UI_GAP) y = UI_GAP;
    for (int i = 0; i < n; i++) {
        y += gap[i];
        lv_obj_set_y(line[i], y);
        y += height_of(line[i]);
    }
}

void ui_steps_page(lv_obj_t *body, const UiFonts *fonts, const char *title,
                   const char *sub, const char *const *steps, int count,
                   int done) {
    lv_obj_t *t = centred(body, title, fonts->text_lg, C_STRONG);
    lv_obj_t *s = centred(body, sub, fonts->text_base, C_MUTED);
    int th = height_of(t), sh = height_of(s);
    int y = (UI_BODY_H - SPINNER_PX - 2 * UI_MARGIN - th - sh -
             UI_MARGIN - count * STEP_H) / 2;

    lv_obj_t *sp = lv_spinner_create(body);
    lv_obj_set_pos(sp, (UI_SCREEN_W - SPINNER_PX) / 2, y);
    lv_obj_set_size(sp, SPINNER_PX, SPINNER_PX);
    lv_spinner_set_anim_params(sp, 1200, 90);
    lv_obj_set_style_arc_width(sp, 3, LV_PART_MAIN);
    lv_obj_set_style_arc_color(sp, C_TRACK, LV_PART_MAIN);
    lv_obj_set_style_arc_width(sp, 3, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(sp, C_ACCENT, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(sp, LV_OPA_TRANSP, LV_PART_MAIN);
    y += SPINNER_PX + UI_MARGIN;

    lv_obj_set_y(t, y);
    lv_obj_set_y(s, y + th);
    y += th + sh + 2 * UI_MARGIN;

    for (int i = 0; i < count; i++, y += STEP_H) {
        lv_obj_t *l = ui_label_new(body, steps[i], fonts->text_base,
                                   i < done ? C_TEXT : C_DIM, STEP_X, y);
        ui_label_dot(l, UI_SCREEN_W - UI_MARGIN - STEP_X, 30, LV_TEXT_ALIGN_LEFT);
        lv_obj_t *dot = ui_obj_new(body, STEP_X - UI_MARGIN,
                                   y + (30 - STEP_DOT) / 2, STEP_DOT, STEP_DOT);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(dot, i < done ? C_ACCENT : C_TRACK, 0);
        lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
    }
}
