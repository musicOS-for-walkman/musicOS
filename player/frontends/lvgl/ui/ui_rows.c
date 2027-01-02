/* ui_rows.c - see ui_rows.h. */
#include "frontends/lvgl/ui/ui_rows.h"

#include "frontends/lvgl/ui/assets/airplay_icon.h"
#include "frontends/lvgl/ui/ui_controls.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_ticker.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#include <string.h>

#define ICON_PX      32
#define ICON_GAP     20
#define CHEVRON_PX   24
#define CHEVRON_GAP  10
#define ROW_INNER_W  (UI_SCREEN_W - 2 * UI_MARGIN)
#define VALUE_MAX_W  (ROW_INNER_W * 2 / 3)
#define FACT_NAME_W  148
#define METER_GAP    10

static int line_h(const lv_font_t *font) {
    return ui_un(lv_font_get_line_height(font) + ui_scale() - 1);
}

lv_obj_t *ui_line(lv_obj_t *parent, int x, int y, int w) {
    lv_obj_t *line = ui_obj_new(parent, x, y, w, 1);
    lv_obj_remove_flag(line, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(line, C_LINE_SOFT, 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
    return line;
}

int ui_section_label(lv_obj_t *parent, int y, const UiFonts *fonts,
                     const char *text) {
    lv_obj_t *l = ui_label_new(parent, text, fonts->text_xs, C_DIM, UI_MARGIN,
                               y + 18);
    ui_label_dot(l, ROW_INNER_W, 0, LV_TEXT_ALIGN_LEFT);
    return y + UI_SECTION_H;
}

int ui_note(lv_obj_t *parent, int y, const UiFonts *fonts, const char *text,
            lv_color_t color) {
    lv_obj_t *l = ui_label_new(parent, text, fonts->text_sm, color, UI_MARGIN,
                               y + UI_GAP);
    lv_obj_set_width(l, ROW_INNER_W);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_line_space(l, 4, 0);
    lv_obj_update_layout(l);
    return y + UI_GAP + ui_un((int)lv_obj_get_height(l)) + UI_MARGIN;
}

static lv_obj_t *row_base(lv_obj_t *parent, int y, int h, int line_x,
                          lv_event_cb_t cb, void *user) {
    lv_obj_t *row = ui_obj_new(parent, 0, y, UI_SCREEN_W, h);
    if (cb) {
        lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
        ui_mark_interactive(row);
        ui_style_pressed(row, C_HOVER);
        lv_obj_add_event_cb(row, cb, LV_EVENT_CLICKED, user);
    }
    ui_line(row, line_x, h - 1, UI_SCREEN_W - UI_MARGIN - line_x);
    return row;
}

/* The value takes what it needs and the title gets the rest.  Runs again
 * whenever a new text changes the value's width.  Sizes here are already in
 * display pixels, so the scaling macros are bypassed with (name). */
static void fit_title(lv_obj_t *title, lv_obj_t *value) {
    int right = (int)-lv_obj_get_style_x(value, LV_PART_MAIN);
    int vw = (int)lv_obj_get_width(value);
    int w = ui_sz(UI_SCREEN_W) - right - (vw ? vw + ui_sz(UI_GAP) : 0) -
            (int)lv_obj_get_style_x(title, LV_PART_MAIN);
    if (w < 0) w = 0;
    if (lv_obj_get_style_width(title, LV_PART_MAIN) != w)
        (lv_obj_set_width)(title, w);
}

static void value_size_cb(lv_event_t *e) {
    fit_title((lv_obj_t *)lv_event_get_user_data(e),
              lv_event_get_current_target_obj(e));
}

/* The other way round, for a `ticker` row. */
static void fit_ticker(UiRow *r, int w) {
    int tw = ui_text_width(r->title, lv_label_get_text(r->title));
    if (tw > w) tw = w;
    lv_obj_set_width(r->title, tw);
    ui_ticker_set_max_width(r->value, w - tw - UI_GAP);
}

/* `right`: first free pixel, counted from the right screen edge. */
static void row_fit(UiRow *r, int right, int ticker) {
    int x = ui_un((int)lv_obj_get_style_x(r->title, LV_PART_MAIN));
    int w = UI_SCREEN_W - right - x;
    if (r->sub) lv_obj_set_width(r->sub, w);
    if (r->bar) lv_obj_set_width(r->bar, w);
    if (!r->value) {
        lv_obj_set_width(r->title, w);
        return;
    }
    lv_obj_align(r->value, LV_ALIGN_TOP_RIGHT, -right,
                 ui_un((int)lv_obj_get_style_y(r->value, LV_PART_MAIN)));
    if (ticker) {
        fit_ticker(r, w);
        return;
    }
    lv_obj_update_layout(r->value);
    fit_title(r->title, r->value);
}

UiRow ui_row(lv_obj_t *parent, int y, const UiFonts *fonts,
             const UiRowParams *p) {
    UiRow r;
    memset(&r, 0, sizeof(r));
    r.h = p->sub || p->meter || p->tall ? UI_ROW_L : UI_ROW_M;

    int tx = UI_MARGIN + p->indent + (p->icon ? ICON_PX + ICON_GAP : 0);
    r.row = row_base(parent, y, r.h, tx, p->cb, p->user);

    if (p->icon) {
        int ix = UI_MARGIN + p->indent, iy = (r.h - ICON_PX) / 2;
        if (strcmp(p->icon, UI_ICON_AIRPLAY) == 0)
            r.icon = ui_airplay_icon_new(r.row, ICON_PX, C_MUTED, ix, iy);
        else
            r.icon = ui_label_new(r.row, p->icon, ui_icon(ICON_PX), C_MUTED,
                                  ix, iy);
    }

    int th = line_h(fonts->text_md), sh = line_h(fonts->text_xs);
    int block = th + (p->sub ? sh : 0) + (p->meter ? METER_GAP + 4 : 0);
    int ty = (r.h - block) / 2;
    r.title = ui_label_new(r.row, p->title, fonts->text_md, C_TEXT, tx, ty);
    ui_label_dot(r.title, 0, th, LV_TEXT_ALIGN_LEFT);
    if (p->sub) {
        r.sub = ui_label_new(r.row, p->sub, fonts->text_xs, C_DIM, tx, ty + th);
        ui_label_dot(r.sub, 0, sh, LV_TEXT_ALIGN_LEFT);
    }
    if (p->meter)
        r.bar = ui_progress(r.row, tx, ty + block - 4, 0, 1);
    if (p->value) {
        int vh = line_h(fonts->text_sm), vy = ty + (th - vh) / 2 + 1;
        if (p->ticker) {
            r.value = ui_ticker_new(r.row, fonts->text_sm, C_MUTED, vy, vh);
            ui_ticker_set_text(r.value, p->value);
        } else {
            r.value = ui_label_new(r.row, p->value, fonts->text_sm, C_MUTED, 0, vy);
            ui_label_dot(r.value, LV_SIZE_CONTENT, vh, LV_TEXT_ALIGN_RIGHT);
            lv_obj_set_style_max_width(r.value, VALUE_MAX_W, 0);
            lv_obj_add_event_cb(r.value, value_size_cb, LV_EVENT_SIZE_CHANGED,
                                r.title);
        }
    }

    int right = UI_MARGIN;
    if (p->chevron) {
        r.chevron = ui_label_new(r.row, LV_SYMBOL_RIGHT, ui_icon(CHEVRON_PX),
                                 C_CHEVRON, UI_SCREEN_W - UI_MARGIN - CHEVRON_PX,
                                 (r.h - CHEVRON_PX) / 2);
        right += CHEVRON_PX + CHEVRON_GAP;
    }
    row_fit(&r, right, p->ticker);
    return r;
}

void ui_row_reserve_right(UiRow *r, int w) {
    if (r && r->row) row_fit(r, UI_MARGIN + w + ICON_GAP, 0);
}

lv_obj_t *ui_row_switch(UiRow *r, int checked, lv_event_cb_t cb, void *user) {
    if (!r || !r->row) return NULL;
    lv_obj_t *sw = ui_switch(r->row, UI_SCREEN_W - UI_MARGIN - UI_SWITCH_W,
                             (r->h - UI_SWITCH_H) / 2, checked, cb, user);
    /* The full row height is the target, not only the drawn 42 px. */
    lv_obj_set_ext_click_area(sw, ui_sz((UI_TOUCH - UI_SWITCH_H) / 2));
    ui_row_reserve_right(r, UI_SWITCH_W);
    return sw;
}

lv_obj_t *ui_row_button(UiRow *r, const UiFonts *fonts, const char *text,
                        lv_event_cb_t cb, void *user) {
    if (!r || !r->row) return NULL;
    lv_obj_t *btn = ui_button(r->row, 0, 0, 10, UI_ROW_S, text, fonts->text_sm,
                              UI_BTN_TONAL, cb, user);
    lv_obj_t *label = lv_obj_get_child(btn, 0);
    lv_obj_update_layout(label);
    int w = ui_un((int)lv_obj_get_width(label)) + 2 * ICON_GAP;
    lv_obj_set_width(btn, w);
    lv_obj_set_pos(btn, UI_SCREEN_W - UI_MARGIN - w, (r->h - UI_ROW_S) / 2);
    lv_obj_set_ext_click_area(btn, ui_sz((UI_TOUCH - UI_ROW_S) / 2));
    ui_row_reserve_right(r, w);
    return btn;
}

void ui_row_mark(UiRow *r) {
    if (!r || !r->row) return;
    int right = UI_MARGIN + (r->chevron ? CHEVRON_PX + CHEVRON_GAP : 0);
    ui_label_new(r->row, LV_SYMBOL_OK, ui_icon(ICON_PX), C_ACCENT,
                 UI_SCREEN_W - right - ICON_PX, (r->h - ICON_PX) / 2);
    row_fit(r, right + ICON_PX + ICON_GAP, 0);
}

void ui_row_show_meter(UiRow *r, int on) {
    if (!r || !r->bar || lv_obj_is_hidden(r->bar) == !on) return;
    ui_set_hidden(r->bar, !on);
    /* The text stays in the middle of what is shown. */
    int dy = (METER_GAP + 4) / 2 * (on ? -1 : 1);
    lv_obj_t *const line[2] = { r->title, r->value };
    for (int i = 0; i < 2; i++)
        if (line[i])
            lv_obj_set_y(line[i], ui_un((int)lv_obj_get_style_y(line[i], LV_PART_MAIN)) + dy);
}

void ui_row_set_dim(UiRow *r, int dim) {
    if (!r || !r->row) return;
    lv_obj_set_style_text_color(r->title, dim ? C_DISABLED : C_TEXT, 0);
    if (r->icon) lv_obj_set_style_text_color(r->icon, dim ? C_DISABLED : C_MUTED, 0);
    if (r->value) lv_obj_set_style_text_color(r->value, dim ? C_DISABLED : C_MUTED, 0);
}

UiRow ui_slider_row(lv_obj_t *parent, int y, const UiFonts *fonts,
                    const char *title, const char *value, int indent, int min,
                    int max, int cur, lv_obj_t **slider) {
    UiRow r;
    memset(&r, 0, sizeof(r));
    r.h = UI_SLIDER_ROW_H;
    int x = UI_MARGIN + indent;
    r.row = row_base(parent, y, r.h, x, NULL, NULL);
    int th = line_h(fonts->text_md), vh = line_h(fonts->text_sm), ty = 14;
    r.title = ui_label_new(r.row, title, fonts->text_md, C_TEXT, x, ty);
    ui_label_dot(r.title, 0, th, LV_TEXT_ALIGN_LEFT);
    r.value = ui_label_new(r.row, value, fonts->text_sm, C_MUTED, 0,
                           ty + (th - vh) / 2 + 1);
    ui_label_dot(r.value, LV_SIZE_CONTENT, vh, LV_TEXT_ALIGN_RIGHT);
    lv_obj_set_style_max_width(r.value, VALUE_MAX_W, 0);
    lv_obj_add_event_cb(r.value, value_size_cb, LV_EVENT_SIZE_CHANGED, r.title);
    row_fit(&r, UI_MARGIN, 0);
    /* The knob overhangs the track by half its size on both sides. */
    lv_obj_t *sl = ui_slider(r.row, x + UI_SLIDER_H / 2, 56,
                             UI_SCREEN_W - UI_MARGIN - x - UI_SLIDER_H, min, max,
                             cur);
    if (slider) *slider = sl;
    return r;
}

UiRow ui_fact_row(lv_obj_t *parent, int y, const UiFonts *fonts,
                  const char *name, const char *value, lv_event_cb_t cb,
                  void *user) {
    UiRow r;
    memset(&r, 0, sizeof(r));
    r.h = cb ? UI_ROW_M : UI_ROW_S;
    r.row = row_base(parent, y, r.h, UI_MARGIN, cb, user);
    int nh = line_h(fonts->text_sm), vh = line_h(fonts->text_base);
    r.title = ui_label_new(r.row, name, fonts->text_sm, C_DIM, UI_MARGIN,
                           (r.h - nh) / 2);
    ui_label_dot(r.title, FACT_NAME_W, nh, LV_TEXT_ALIGN_LEFT);
    int vx = UI_MARGIN + FACT_NAME_W + UI_GAP;
    r.value = ui_label_new(r.row, value, fonts->text_base, C_TEXT, vx,
                           (r.h - vh) / 2);
    ui_label_dot(r.value, UI_SCREEN_W - UI_MARGIN - vx -
                          (cb ? CHEVRON_PX + UI_GAP : 0), vh, LV_TEXT_ALIGN_LEFT);
    if (cb)
        r.chevron = ui_label_new(r.row, LV_SYMBOL_RIGHT, ui_icon(CHEVRON_PX),
                                 C_CHEVRON, UI_SCREEN_W - UI_MARGIN - CHEVRON_PX,
                                 (r.h - CHEVRON_PX) / 2);
    return r;
}

void ui_fact_row_wrap(UiRow *r) {
    const int one = ui_un((int)lv_obj_get_style_height(r->value, LV_PART_MAIN));
    lv_label_set_long_mode(r->value, LV_LABEL_LONG_WRAP);
    lv_obj_set_height(r->value, LV_SIZE_CONTENT);
    lv_obj_update_layout(r->value);
    const int more = ui_un((int)lv_obj_get_height(r->value)) - one;
    if (more <= 0) return;
    r->h += more;
    lv_obj_set_height(r->row, r->h);
    lv_obj_set_y(lv_obj_get_child(r->row, 0), r->h - 1);    /* its line */
}
