/* settings/page_accent_custom.c - the colour picker behind Accent Color >
 * Custom.
 *
 * A saturation/brightness field for one hue, a hue bar and a preview.  The
 * preview (and the Apply button) shows the colour the UI will really use:
 * ui_theme_readable() moves a pick that would be unreadable on this theme.
 * Nothing is saved before Apply; Back leaves the accent alone.
 *
 * The field is a plain hue under two alpha gradients (white from the left,
 * black from the bottom), so there is no pixel buffer to repaint.  LVGL
 * gradients have two stops here, hence six segments for the hue bar.
 */
#include "frontends/lvgl/settings/internal.h"

#include <stdio.h>

#define PICK_X      24
#define PICK_W      432
#define FIELD_Y     20
#define FIELD_H     232
#define HUE_Y       276
#define HUE_H       44
#define MARK        32

static lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h, lv_color_t c) {
    lv_obj_t *o = ui_obj_new(parent, x, y, w, h);
    lv_obj_set_style_bg_color(o, c, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    return o;
}

static void gradient(lv_obj_t *o, lv_color_t to, lv_grad_dir_t dir) {
    lv_obj_set_style_bg_grad_color(o, to, 0);
    lv_obj_set_style_bg_grad_dir(o, dir, 0);
    lv_obj_set_style_bg_grad_stop(o, 255, 0);
    lv_obj_set_style_bg_grad_opa(o, LV_OPA_COVER, 0);
}

/* A ring that shows on any colour: white with a dark outline. */
static lv_obj_t *marker(lv_obj_t *parent, int w, int h, int radius) {
    lv_obj_t *m = box(parent, 0, 0, w, h, lv_color_white());
    lv_obj_set_style_radius(m, radius, 0);
    lv_obj_set_style_border_width(m, 3, 0);
    lv_obj_set_style_border_color(m, lv_color_white(), 0);
    lv_obj_set_style_border_opa(m, LV_OPA_COVER, 0);
    lv_obj_set_style_outline_width(m, 1, 0);
    lv_obj_set_style_outline_color(m, lv_color_black(), 0);
    lv_obj_set_style_outline_opa(m, LV_OPA_COVER, 0);
    return m;
}

static int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

/* Keep the ring inside its box so it is never cut off at the edges. */
static void place(lv_obj_t *m, int x, int y, int mw, int mh, int w, int h) {
    lv_obj_set_pos(m, clamp(x - mw / 2, 1, w - mw - 1),
                   clamp(y - mh / 2, 1, h - mh - 1));
}

static void picker_show(SettingsUI *s) {
    SettingsAccentRefs *p = &s->pg.accent;
    uint32_t shown = ui_theme_readable(p->rgb);
    lv_color_t c = lv_color_hex(shown);
    lv_color_t pure = lv_color_hsv_to_rgb((uint16_t)p->h, 100, 100);

    lv_obj_set_style_bg_color(p->field, pure, 0);
    lv_obj_set_style_bg_color(p->field_mark, lv_color_hex(p->rgb), 0);
    lv_obj_set_style_bg_color(p->hue_mark, pure, 0);
    place(p->field_mark, p->sat * (PICK_W - 1) / 100,
          (100 - p->val) * (FIELD_H - 1) / 100, MARK, MARK, PICK_W, FIELD_H);
    place(p->hue_mark, p->h * (PICK_W - 1) / 359, HUE_H / 2, 16, HUE_H - 2,
          PICK_W, HUE_H);

    char hex[8];
    snprintf(hex, sizeof(hex), "#%06X", (unsigned)shown);
    ui_label_set_if_changed(p->hex, hex);
    lv_obj_set_style_text_color(p->hex, c, 0);
    ui_set_hidden(p->note, shown == p->rgb);
    lv_obj_set_style_bg_color(p->swatch, c, 0);
    lv_obj_set_style_bg_color(p->bar, c, 0);
    lv_obj_set_style_bg_color(p->apply, c, 0);
    ui_style_pressed(p->apply, lv_color_mix(lv_color_white(), c, LV_OPA_30));
}

/* The GPU panel repaints a widget twice a second; hand the screen to LVGL
 * while a finger is down so the preview follows it. */
static void keep_lvgl_painting(SettingsUI *s) {
    uint32_t now = lv_tick_get();
    if (!s->hooks.pause_gpu) return;
    if (s->pg.accent.paused_ms && now - s->pg.accent.paused_ms < 400) return;
    s->pg.accent.paused_ms = now ? now : 1;
    s->hooks.pause_gpu(s->hooks.ctx, 900.0);
}

static void touch_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    lv_obj_t *o = lv_event_get_current_target_obj(e);
    lv_indev_t *in = lv_indev_active();
    if (!s || !in || s->page != PAGE_ACCENT_CUSTOM) return;
    SettingsAccentRefs *p = &s->pg.accent;
    lv_point_t pt;
    lv_area_t a;
    lv_indev_get_point(in, &pt);
    lv_obj_get_coords(o, &a);
    int x = clamp(ui_un((int)(pt.x - a.x1)), 0, PICK_W - 1);
    int y = clamp(ui_un((int)(pt.y - a.y1)), 0, FIELD_H - 1);
    if (o == p->field) {
        p->sat = (x * 100 + (PICK_W - 1) / 2) / (PICK_W - 1);
        p->val = 100 - (y * 100 + (FIELD_H - 1) / 2) / (FIELD_H - 1);
    } else {
        p->h = x * 359 / (PICK_W - 1);
    }
    p->rgb = lv_color_to_u32(lv_color_hsv_to_rgb((uint16_t)p->h, (uint8_t)p->sat,
                                                 (uint8_t)p->val)) & 0xffffff;
    keep_lvgl_painting(s);
    picker_show(s);
}

static void apply_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || s->page != PAGE_ACCENT_CUSTOM) return;
    UiAccent old = ui_theme_accent();
    uint32_t old_rgb = ui_theme_custom();
    if (old == UI_ACCENT_CUSTOM && old_rgb == s->pg.accent.rgb) {
        back_cb(e);
        return;
    }
    ui_theme_set_custom(s->pg.accent.rgb);
    ui_theme_set_accent(UI_ACCENT_CUSTOM);
    if (accent_save(s) != 0) {
        ui_theme_set_custom(old_rgb);
        ui_theme_set_accent(old);
    }
}

static lv_obj_t *touch_area(SettingsUI *s, int y, int h, lv_color_t c) {
    lv_obj_t *o = box(s->host, PICK_X, y, PICK_W, h, c);
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    /* A vertical drag picks a brightness; it must not scroll the page. */
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLL_CHAIN);
    ui_mark_interactive(o);
    lv_obj_add_event_cb(o, touch_cb, LV_EVENT_PRESSED, s);
    lv_obj_add_event_cb(o, touch_cb, LV_EVENT_PRESSING, s);
    return o;
}

void build_accent_custom(SettingsUI *s) {
    SettingsAccentRefs *p = &s->pg.accent;
    /* Start from the saved custom colour, or from the preset in use. */
    p->rgb = ui_theme_accent() == UI_ACCENT_CUSTOM
                 ? ui_theme_custom() : ui_theme_accent_rgb(ui_theme_accent());
    lv_color_hsv_t hsv = lv_color_rgb_to_hsv((uint8_t)(p->rgb >> 16),
                                             (uint8_t)(p->rgb >> 8),
                                             (uint8_t)p->rgb);
    p->h = clamp(hsv.h, 0, 359);
    p->sat = clamp(hsv.s, 0, 100);
    p->val = clamp(hsv.v, 0, 100);

    p->field = touch_area(s, FIELD_Y, FIELD_H, C_BG);
    lv_obj_t *white = box(p->field, 0, 0, PICK_W, FIELD_H, lv_color_white());
    gradient(white, lv_color_white(), LV_GRAD_DIR_HOR);
    lv_obj_set_style_bg_grad_opa(white, LV_OPA_TRANSP, 0);
    lv_obj_t *black = box(p->field, 0, 0, PICK_W, FIELD_H, lv_color_black());
    gradient(black, lv_color_black(), LV_GRAD_DIR_VER);
    /* Not bg_opa: LVGL skips the whole background when that is 0. */
    lv_obj_set_style_bg_main_opa(black, LV_OPA_TRANSP, 0);
    p->field_mark = marker(p->field, MARK, MARK, LV_RADIUS_CIRCLE);

    p->hue = touch_area(s, HUE_Y, HUE_H, C_BG);
    for (int i = 0; i < 6; i++) {
        lv_obj_t *seg = box(p->hue, i * PICK_W / 6, 0, PICK_W / 6, HUE_H,
                            lv_color_hsv_to_rgb((uint16_t)(i * 60), 100, 100));
        gradient(seg, lv_color_hsv_to_rgb((uint16_t)((i + 1) * 60 % 360), 100, 100),
                 LV_GRAD_DIR_HOR);
    }
    p->hue_mark = marker(p->hue, 16, HUE_H - 2, 6);

    lv_obj_t *card = ui_card(s->host, PICK_X, 344, PICK_W, 136);
    p->swatch = box(card, 20, 20, 64, 64, C_ACCENT);
    lv_obj_set_style_radius(p->swatch, LV_RADIUS_CIRCLE, 0);
    p->hex = ui_label_new(card, "", s->fonts->text_lg, C_ACCENT, 104, 20);
    p->note = ui_label_new(card,
                           TR(ui_theme_mode() == UI_THEME_LIGHT
                                  ? STR_SET_ACCENT_DARKENED
                                  : STR_SET_ACCENT_LIGHTENED),
                           s->fonts->text_sm, C_DIM, 104, 56);
    ui_label_dot(p->note, 308, 26, LV_TEXT_ALIGN_LEFT);
    lv_obj_t *track = box(card, 20, 106, PICK_W - 42, 8, C_TRACK);
    p->bar = box(track, 0, 0, (PICK_W - 42) * 3 / 5, 8, C_ACCENT);

    p->apply = ui_button(s->host, PICK_X, 496, PICK_W, UI_BUTTON_H, TR(STR_APPLY),
                         s->fonts->text_lg, UI_BTN_ACCENT, apply_cb, s);
    lv_obj_t *note = ui_label_new(s->host, TR(STR_SET_ACCENT_NOTE),
                                  s->fonts->text_xs, C_DIM, PICK_X, 496 + UI_BUTTON_H + UI_GAP);
    lv_obj_set_width(note, PICK_W);
    lv_label_set_long_mode(note, LV_LABEL_LONG_WRAP);
    picker_show(s);
}
