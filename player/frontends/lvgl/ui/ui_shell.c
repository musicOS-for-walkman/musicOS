/* ui_shell.c - see ui_shell.h. */
#include "frontends/lvgl/ui/ui_shell.h"
#include "frontends/lvgl/ui/ui_widgets.h"

static lv_obj_t *round_button(lv_obj_t *parent, int x, const char *symbol,
                              const lv_font_t *icon_font, lv_event_cb_t cb,
                              void *user) {
    lv_obj_t *btn = ui_obj_new(parent, x, 18, UI_HIT, UI_HIT);
    lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(btn);
    lv_obj_set_style_radius(btn, LV_RADIUS_CIRCLE, 0);
    ui_style_pressed(btn, C_HOVER);
    if (cb) lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, user);
    lv_obj_t *l = ui_label_new(btn, symbol, icon_font, C_MUTED, 0, 0);
    lv_obj_center(l);
    return btn;
}

lv_obj_t *ui_back_hit_area(lv_obj_t *parent, int x, int y, int w, int h,
                           lv_event_cb_t cb, void *user) {
    if (!parent || !cb || w <= 0 || h <= 0) return NULL;
    lv_obj_t *hit = ui_obj_new(parent, x, y, w, h);
    lv_obj_add_flag(hit, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(hit);
    lv_obj_add_event_cb(hit, cb, LV_EVENT_CLICKED, user);
    return hit;
}

void ui_shell_create(UiShell *out, lv_obj_t *parent, const UiShellParams *p) {
    if (!out || !parent || !p) return;

    lv_obj_t *ov = ui_obj_new(parent, 0, 0, UI_SCREEN_W, UI_CONTENT_H);
    lv_obj_set_style_bg_color(ov, C_BG, 0);
    lv_obj_set_style_bg_opa(ov, LV_OPA_COVER, 0);
    lv_obj_add_flag(ov, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(ov);
    out->overlay = ov;

    /* Header lives in its own opaque container so a GPU scene can snapshot
     * exactly the chrome (and not the rows below). */
    lv_obj_t *hdr = ui_obj_new(ov, 0, 0, UI_SCREEN_W, UI_HEADER_H);
    lv_obj_set_style_bg_color(hdr, C_BG, 0);
    lv_obj_set_style_bg_opa(hdr, LV_OPA_COVER, 0);
    out->header = hdr;

    out->back_btn = round_button(hdr, 6, LV_SYMBOL_LEFT, p->icon_font,
                                 p->back_cb, p->user);
    out->back_hit = NULL;

    out->right_btn = NULL;
    if (p->right_symbol) {
        out->right_btn = round_button(hdr, p->right_x, p->right_symbol,
                                      p->icon_font, p->right_cb, p->user);
    }

    int sub_x = p->subtitle_x ? p->subtitle_x : 60;
    if (p->title_center) {
        out->title = ui_label_new(hdr, p->title, p->title_font, C_STRONG, 0, 26);
        ui_label_dot(out->title, UI_SCREEN_W, 40, LV_TEXT_ALIGN_CENTER);
    } else {
        out->title = ui_label_new(hdr, p->title, p->title_font, C_STRONG, 60,
                                  p->subtitle_hidden ? 26 : 10);
        ui_label_dot(out->title, 360, 40, LV_TEXT_ALIGN_LEFT);
    }
    out->subtitle = ui_label_new(hdr, "", p->sub_font, C_DIM, sub_x, 52);
    ui_label_dot(out->subtitle, p->title_center ? 320 : 384, 24, LV_TEXT_ALIGN_LEFT);
    if (p->subtitle_hidden) ui_set_hidden(out->subtitle, 1);

    /* After the labels, so it sits above them; ends before the right button
     * and starts after the chevron so both keep their own press feedback. */
    int hit_max = p->right_symbol ? p->right_x - 8 : UI_SCREEN_W - 8;
    if (hit_max > 54)
        out->back_hit = ui_back_hit_area(hdr, 54, 0, hit_max - 54,
                                         UI_HEADER_H, p->back_cb, p->user);

    lv_obj_t *line = ui_obj_new(hdr, 0, UI_HEADER_H - 1, UI_SCREEN_W, 1);
    lv_obj_set_style_bg_color(line, C_LINE_SOFT, 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);

    lv_obj_t *host = ui_obj_new(ov, 0, UI_HEADER_H, UI_SCREEN_W, UI_BODY_H);
    lv_obj_add_flag(host, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(host, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(host, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_bg_opa(host, LV_OPA_TRANSP, 0);
    out->host = host;

    ui_set_hidden(ov, 1);
}
