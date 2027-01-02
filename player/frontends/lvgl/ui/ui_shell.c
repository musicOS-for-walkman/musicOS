/* ui_shell.c - see ui_shell.h. */
#include "frontends/lvgl/ui/ui_shell.h"
#include "frontends/lvgl/ui/ui_controls.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#define ICON_PX    32
/* The icon, not its touch target, lines up with the page margin. */
#define BTN_INSET  (UI_MARGIN - (UI_TOUCH - ICON_PX) / 2)
#define BTN_Y      ((UI_HEADER_H - UI_TOUCH) / 2)
#define TITLE_X    (BTN_INSET + UI_TOUCH)
#define TITLE_H    38
#define SUB_H      24

/* A transparent rectangle over the title that goes back like the arrow. */
static void back_hit_area(lv_obj_t *parent, int x, int w, lv_event_cb_t cb,
                          void *user) {
    if (!cb) return;
    lv_obj_t *hit = ui_obj_new(parent, x, 0, w, UI_HEADER_H);
    lv_obj_add_flag(hit, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(hit);
    lv_obj_add_event_cb(hit, cb, LV_EVENT_CLICKED, user);
}

void ui_header(UiHeader *out, lv_obj_t *parent, const UiShellParams *p) {
    int right_x = UI_SCREEN_W - BTN_INSET - UI_TOUCH;
    int x = p->back_cb ? TITLE_X : UI_MARGIN;
    out->back = NULL;
    if (p->back_cb)
        out->back = ui_icon_button(parent, BTN_INSET, BTN_Y, UI_TOUCH, UI_TOUCH,
                                   LV_SYMBOL_LEFT, ICON_PX, C_STRONG, p->back_cb,
                                   p->user);
    out->right = NULL;
    if (p->right_symbol)
        out->right = ui_icon_button(parent, right_x, BTN_Y, UI_TOUCH, UI_TOUCH,
                                    p->right_symbol, ICON_PX, C_MUTED,
                                    p->right_cb, p->user);

    int end = p->right_symbol ? right_x : UI_SCREEN_W - UI_MARGIN;
    int w = end - x;
    out->title = ui_label_new(parent, "", p->fonts->text_lg, C_STRONG,
                              x, 0);
    ui_label_dot(out->title, w, TITLE_H, LV_TEXT_ALIGN_LEFT);
    out->sub = ui_label_new(parent, "", p->fonts->text_xs, C_DIM, x, 0);
    ui_label_dot(out->sub, w, SUB_H, LV_TEXT_ALIGN_LEFT);
    ui_header_set(out->title, out->sub, p->title, NULL);

    /* After the labels, so it sits above them. */
    back_hit_area(parent, TITLE_X, w, p->back_cb, p->user);
}

void ui_header_set(lv_obj_t *title, lv_obj_t *sub_label, const char *text,
                   const char *sub) {
    int two = sub && sub[0];
    int y = (UI_HEADER_H - TITLE_H - (two ? SUB_H : 0)) / 2;
    lv_label_set_text(title, text ? text : "");
    lv_label_set_text(sub_label, two ? sub : "");
    lv_obj_set_y(title, y);
    lv_obj_set_y(sub_label, y + TITLE_H);
    ui_set_hidden(sub_label, !two);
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

    UiHeader h;
    ui_header(&h, hdr, p);
    out->back_btn = h.back;
    out->right_btn = h.right;
    out->title = h.title;
    out->subtitle = h.sub;

    lv_obj_t *host = ui_obj_new(ov, 0, UI_HEADER_H, UI_SCREEN_W, UI_BODY_H);
    lv_obj_add_flag(host, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(host, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(host, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_bg_opa(host, LV_OPA_TRANSP, 0);
    out->host = host;

    ui_set_hidden(ov, 1);
}
