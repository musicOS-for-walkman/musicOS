/* ui_controls.c - see ui_controls.h. */
#include "frontends/lvgl/ui/ui_controls.h"

#include "frontends/lvgl/ui/ui_motion.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#define SWITCH_PAD    4
#define SLIDER_TRACK  6
#define SLIDER_TICK_W 2
#define SLIDER_TICK_H 16

static lv_obj_t *touchable(lv_obj_t *parent, int x, int y, int w, int h,
                           lv_event_cb_t cb, void *user) {
    lv_obj_t *o = ui_obj_new(parent, x, y, w, h);
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(o);
    if (cb) lv_obj_add_event_cb(o, cb, LV_EVENT_CLICKED, user);
    return o;
}

static void fill(lv_obj_t *o, lv_color_t color, lv_style_selector_t sel) {
    lv_obj_set_style_bg_color(o, color, sel);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, sel);
}

/* ---- buttons --------------------------------------------------------- */

void ui_button_set(lv_obj_t *btn, const char *text, UiButtonKind kind,
                   int disabled) {
    if (!btn) return;
    lv_color_t bg = C_ELEV, fg = C_TEXT;
    if (kind == UI_BTN_ACCENT) { bg = C_ACCENT; fg = C_ON_ACCENT; }
    if (kind == UI_BTN_DANGER) { bg = C_WARN; fg = C_BG; }
    if (disabled) { bg = C_ELEV; fg = C_DISABLED; }
    int outline = kind == UI_BTN_OUTLINE && !disabled;

    lv_obj_set_style_bg_color(btn, bg, 0);
    lv_obj_set_style_bg_opa(btn, outline ? LV_OPA_TRANSP : LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(btn, outline ? 1 : 0, 0);
    lv_obj_set_style_border_color(btn, C_DIVIDER, 0);
    lv_obj_set_style_border_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_state(btn, LV_STATE_DISABLED, disabled ? 1 : 0);

    lv_obj_t *label = lv_obj_get_child(btn, 0);
    if (!label) return;
    if (text) ui_label_set_if_changed(label, text);
    lv_obj_set_style_text_color(label, fg, 0);
}

lv_obj_t *ui_button(lv_obj_t *parent, int x, int y, int w, int h,
                    const char *text, const lv_font_t *font, UiButtonKind kind,
                    lv_event_cb_t cb, void *user) {
    lv_obj_t *btn = touchable(parent, x, y, w, h, cb, user);
    lv_obj_set_style_radius(btn, UI_RADIUS_M, 0);
    lv_obj_set_style_opa(btn, LV_OPA_70, LV_STATE_PRESSED);
    lv_obj_t *l = ui_label_new(btn, text, font, C_TEXT, 0, 0);
    lv_obj_center(l);
    ui_button_set(btn, NULL, kind, 0);
    return btn;
}

lv_obj_t *ui_icon_button(lv_obj_t *parent, int x, int y, int w, int h,
                         const char *symbol, int icon_px, lv_color_t color,
                         lv_event_cb_t cb, void *user) {
    lv_obj_t *btn = touchable(parent, x, y, w, h, cb, user);
    lv_obj_set_style_opa(btn, LV_OPA_50, LV_STATE_PRESSED);
    lv_obj_t *l = ui_label_new(btn, symbol, ui_icon(icon_px), color, 0, 0);
    lv_obj_center(l);
    return btn;
}

/* ---- switch, slider, progress ----------------------------------------- */

lv_obj_t *ui_switch(lv_obj_t *parent, int x, int y, int checked,
                    lv_event_cb_t cb, void *user) {
    lv_obj_t *sw = lv_switch_create(parent);
    lv_obj_set_pos(sw, x, y);
    lv_obj_set_size(sw, UI_SWITCH_W, UI_SWITCH_H);
    lv_obj_set_style_anim_duration(sw, UI_T_FAST, LV_PART_MAIN);
    fill(sw, C_TRACK, LV_PART_MAIN);
    fill(sw, C_TRACK, LV_PART_INDICATOR);
    fill(sw, C_ACCENT, LV_PART_INDICATOR | LV_STATE_CHECKED);
    fill(sw, C_STRONG, LV_PART_KNOB);
    lv_obj_set_style_pad_all(sw, -SWITCH_PAD, LV_PART_KNOB);
    lv_obj_set_style_opa(sw, LV_OPA_50, LV_PART_MAIN | LV_STATE_DISABLED);
    ui_mark_interactive(sw);
    lv_obj_set_state(sw, LV_STATE_CHECKED, checked ? 1 : 0);
    if (cb) lv_obj_add_event_cb(sw, cb, LV_EVENT_VALUE_CHANGED, user);
    return sw;
}

lv_obj_t *ui_slider(lv_obj_t *parent, int x, int y, int w, int min, int max,
                    int value) {
    int inset = (UI_SLIDER_H - SLIDER_TRACK) / 2;
    lv_obj_t *s = lv_slider_create(parent);
    lv_obj_set_pos(s, x, y + inset);
    lv_obj_set_size(s, w, SLIDER_TRACK);
    lv_obj_set_ext_click_area(s, ui_sz((UI_TOUCH - SLIDER_TRACK) / 2));
    if (min < 0 && max > 0) lv_slider_set_mode(s, LV_SLIDER_MODE_SYMMETRICAL);
    lv_slider_set_range(s, min, max);
    lv_slider_set_value(s, value, LV_ANIM_OFF);
    lv_obj_set_style_radius(s, SLIDER_TRACK / 2, LV_PART_MAIN);
    lv_obj_set_style_radius(s, SLIDER_TRACK / 2, LV_PART_INDICATOR);
    lv_obj_set_style_radius(s, LV_RADIUS_CIRCLE, LV_PART_KNOB);
    /* The knob is the track height plus its padding. */
    lv_obj_set_style_pad_all(s, inset, LV_PART_KNOB);
    fill(s, C_STRONG, LV_PART_KNOB);
    ui_slider_set_disabled(s, 0);
    ui_mark_interactive(s);
    if (min < 0 && max > 0) {
        /* Where zero is.  A sibling behind the slider, so the knob covers it. */
        lv_obj_t *tick = ui_obj_new(
            parent, x + (int)((long)w * -min / (max - min)) - SLIDER_TICK_W / 2,
            y + (UI_SLIDER_H - SLIDER_TICK_H) / 2, SLIDER_TICK_W, SLIDER_TICK_H);
        fill(tick, C_DIM, 0);
        lv_obj_move_to_index(tick, lv_obj_get_index(s));
    }
    return s;
}

void ui_slider_set_disabled(lv_obj_t *slider, int disabled) {
    if (!slider) return;
    lv_obj_set_state(slider, LV_STATE_DISABLED, disabled ? 1 : 0);
    fill(slider, C_TRACK, LV_PART_MAIN);
    fill(slider, disabled ? C_TRACK : C_ACCENT, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(slider, disabled ? C_DISABLED : C_STRONG,
                              LV_PART_KNOB);
}

lv_obj_t *ui_progress(lv_obj_t *parent, int x, int y, int w, int muted) {
    lv_obj_t *bar = lv_bar_create(parent);
    lv_obj_remove_flag(bar, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(bar, x, y);
    lv_obj_set_size(bar, w, muted ? 4 : 5);
    lv_bar_set_range(bar, 0, 1000);
    lv_bar_set_value(bar, 0, LV_ANIM_OFF);
    fill(bar, C_TRACK, LV_PART_MAIN);
    fill(bar, muted ? C_MUTED : C_ACCENT, LV_PART_INDICATOR);
    lv_obj_set_style_radius(bar, 3, LV_PART_MAIN);
    lv_obj_set_style_radius(bar, 3, LV_PART_INDICATOR);
    return bar;
}

/* ---- segmented choice -------------------------------------------------- */

void ui_segment_set(lv_obj_t *item, int selected) {
    if (!item) return;
    fill(item, selected ? C_TRACK : C_ELEV, 0);
    lv_obj_t *label = lv_obj_get_child(item, 0);
    if (label)
        lv_obj_set_style_text_color(label, selected ? C_STRONG : C_MUTED, 0);
}

lv_obj_t *ui_segment(lv_obj_t *parent, int x, int y, int w, int h,
                     const char *text, const lv_font_t *font,
                     lv_event_cb_t cb, void *user) {
    lv_obj_t *item = touchable(parent, x, y, w, h, cb, user);
    lv_obj_set_style_radius(item, UI_RADIUS_M, 0);
    lv_obj_set_style_opa(item, LV_OPA_70, LV_STATE_PRESSED);
    lv_obj_t *l = ui_label_new(item, text, font, C_MUTED, 0, 0);
    lv_obj_center(l);
    ui_segment_set(item, 0);
    return item;
}

void ui_segmented(UiSegmented *out, lv_obj_t *parent, int x, int y, int w,
                  int h, const char *const *texts, int count,
                  const lv_font_t *font, lv_event_cb_t cb, void *user) {
    if (!out) return;
    *out = (UiSegmented){0};
    if (count < 1) return;
    if (count > UI_SEGMENTED_MAX) count = UI_SEGMENTED_MAX;
    int gap = count > 3 ? 8 : UI_GAP;
    for (int i = 0; i < count; i++) {
        int a = (w + gap) * i / count, b = (w + gap) * (i + 1) / count - gap;
        out->item[i] = ui_segment(parent, x + a, y, b - a, h,
                                  texts[i], font, cb, user);
        lv_obj_set_user_data(out->item[i], (void *)(intptr_t)i);
    }
    out->count = count;
}

void ui_segmented_select(UiSegmented *seg, int index) {
    for (int i = 0; seg && i < seg->count; i++)
        ui_segment_set(seg->item[i], i == index);
}

/* ---- surfaces ----------------------------------------------------------- */

lv_obj_t *ui_card(lv_obj_t *parent, int x, int y, int w, int h) {
    lv_obj_t *card = ui_obj_new(parent, x, y, w, h);
    fill(card, C_ELEV, 0);
    lv_obj_set_style_radius(card, UI_RADIUS_M, 0);
    return card;
}

static void stop_cb(lv_event_t *e) { lv_event_stop_bubbling(e); }

lv_obj_t *ui_modal(lv_obj_t *parent, int h, lv_event_cb_t scrim_cb, void *user,
                   lv_obj_t **card_out) {
    lv_obj_t *shade = touchable(parent, 0, 0, UI_SCREEN_W, UI_CONTENT_H,
                                scrim_cb, user);
    lv_obj_set_style_bg_color(shade, C_SCRIM, 0);
    lv_obj_set_style_bg_opa(shade, LV_OPA_70, 0);
    lv_obj_t *card = ui_card(shade, UI_MARGIN, UI_CENTER_Y(h), UI_MODAL_W, h);
    /* A tap on the text must not reach the scrim and close the card. */
    lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(card);
    lv_obj_add_event_cb(card, stop_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, C_LINE, 0);
    lv_obj_set_style_border_opa(card, LV_OPA_COVER, 0);
    if (card_out) *card_out = card;
    return shade;
}
