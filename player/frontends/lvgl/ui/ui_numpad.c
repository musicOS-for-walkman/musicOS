/* ui_numpad.c - the number pad page, see ui_input.h. */
#include "frontends/lvgl/ui/ui_input.h"

#include "frontends/lvgl/ui/ui_key.h"
#include "frontends/lvgl/ui/ui_shell.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_transition.h"
#include "frontends/lvgl/ui/ui_widgets.h"
#include "shared/i18n.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NUM_BUF   24
#define NUM_WHOLE 6       /* digits before the point */

#define VALUE_Y   UI_HEADER_H
#define VALUE_H   124
#define NOTE_H    44
#define KEYS_Y    (VALUE_Y + VALUE_H + NOTE_H)
#define KEY_H     84
#define KEY_W     ((UI_SCREEN_W - 2 * UI_MARGIN - 2 * UI_GAP) / 3)
#define MINUS     "\xE2\x88\x92"

static const char *const KEYS[12] = { "1", "2", "3", "4", "5", "6", "7", "8", "9",
                                      "\xC2\xB1", "0", "." };
enum { KEY_SIGN = 9, KEY_DOT = 11 };

struct UiNumPad {
    UiShell page;
    lv_obj_t *value;
    lv_obj_t *unit;
    lv_obj_t *note;
    lv_obj_t *key[12];
    lv_obj_t *set;

    char buf[NUM_BUF];     /* without the sign */
    int len;
    int neg;
    int fresh;             /* the first key replaces the old value */
    int decimals;
    double min, max;
    char unit_text[8];
    void (*on_confirm)(void *ctx, double value);
    void *ctx;
};

/* The typed value; 0 when it is empty or out of range. */
static int read_value(const UiNumPad *p, double *out) {
    if (!p->len) return 0;
    double v = strtod(p->buf, NULL);
    const double scale = pow(10.0, p->decimals);
    v = round((p->neg ? -v : v) * scale) / scale;
    *out = v;
    return v >= p->min - 1e-9 && v <= p->max + 1e-9;
}

static void limit_text(const UiNumPad *p, double v, char *buf, size_t n) {
    const int both = p->min < 0.0 && p->max > 0.0;
    snprintf(buf, n, "%s%.*f", v < 0.0 ? MINUS : both && v > 0.0 ? "+" : "",
             p->decimals, fabs(v));
}

static void show(UiNumPad *p) {
    double v;
    const int ok = read_value(p, &v), bad = p->len && !ok;
    char text[96], low[24], high[24];
    snprintf(text, sizeof(text), "%s%s", p->neg ? MINUS : "", p->len ? p->buf : "0");
    ui_label_set_if_changed(p->value, text);
    lv_obj_set_style_text_color(p->value, p->len ? C_STRONG : C_CHEVRON, 0);
    lv_obj_update_layout(p->value);
    lv_obj_align_to(p->unit, p->value, LV_ALIGN_OUT_RIGHT_BOTTOM, UI_GAP, -20);

    limit_text(p, p->min, low, sizeof(low));
    limit_text(p, p->max, high, sizeof(high));
    snprintf(text, sizeof(text), TR(bad ? STR_UI_INPUT_BETWEEN_FMT
                                        : STR_UI_INPUT_FROM_TO_FMT),
             low, high, p->unit_text[0] ? " " : "", p->unit_text);
    ui_label_set_if_changed(p->note, text);
    lv_obj_set_style_text_color(p->note, bad ? C_WARN : C_DIM, 0);
    ui_button_set(p->set, NULL, UI_BTN_ACCENT, !ok);
}

static void start_over(UiNumPad *p) {
    p->fresh = 0;
    p->len = 0;
    p->buf[0] = 0;
    p->neg = 0;
}

static void type_digit(UiNumPad *p, char c) {
    if (p->fresh) start_over(p);
    const char *dot = strchr(p->buf, '.');
    if (dot ? (int)strlen(dot) > p->decimals : p->len >= NUM_WHOLE) return;
    if (p->len == 1 && p->buf[0] == '0') p->len = 0;
    p->buf[p->len++] = c;
    p->buf[p->len] = 0;
}

static void type_dot(UiNumPad *p) {
    if (p->fresh) start_over(p);
    if (strchr(p->buf, '.')) return;
    if (!p->len) p->buf[p->len++] = '0';
    p->buf[p->len++] = '.';
    p->buf[p->len] = 0;
}

static void key_cb(lv_event_t *e) {
    UiNumPad *p = (UiNumPad *)lv_event_get_user_data(e);
    const int i = (int)(intptr_t)lv_obj_get_user_data(
        lv_event_get_current_target_obj(e));
    if (i == KEY_SIGN) {
        p->neg = !p->neg;
        p->fresh = 0;
    } else if (i == KEY_DOT) {
        type_dot(p);
    } else {
        type_digit(p, KEYS[i][0]);
    }
    show(p);
}

static void back_cb(lv_event_t *e) {
    UiNumPad *p = (UiNumPad *)lv_event_get_user_data(e);
    p->fresh = 0;
    if (p->len > 0) p->buf[--p->len] = 0;
    if (p->len == 0) p->neg = 0;
    show(p);
}

static void close_cb(lv_event_t *e) {
    ui_numpad_close((UiNumPad *)lv_event_get_user_data(e));
}

static void set_cb(lv_event_t *e) {
    UiNumPad *p = (UiNumPad *)lv_event_get_user_data(e);
    double v;
    if (!read_value(p, &v)) return;
    ui_numpad_close(p);
    if (p->on_confirm) p->on_confirm(p->ctx, v);
}

UiNumPad *ui_numpad_create(lv_obj_t *parent, const UiFonts *fonts) {
    if (!parent || !fonts) return NULL;
    UiNumPad *p = calloc(1, sizeof(*p));
    if (!p) return NULL;
    UiShellParams sp = { .title = "", .fonts = fonts, .back_cb = close_cb, .user = p };
    ui_shell_create(&p->page, parent, &sp);
    lv_obj_t *o = p->page.overlay;
    /* The large digits are made when the pad first opens. */
    p->value = ui_label_new(o, "0", fonts->text_xl, C_STRONG, UI_MARGIN, 0);
    p->unit = ui_label_new(o, "", fonts->text_md, C_MUTED, 0, 0);
    p->note = ui_label_new(o, "", fonts->text_sm, C_DIM, UI_MARGIN, VALUE_Y + VALUE_H);
    lv_obj_t *del = ui_icon_button(o, UI_SCREEN_W - 8 - UI_TOUCH,
                                   VALUE_Y + (VALUE_H - UI_TOUCH) / 2, UI_TOUCH,
                                   UI_TOUCH, LV_SYMBOL_BACKSPACE, 32, C_TEXT, back_cb,
                                   p);
    lv_obj_add_event_cb(del, back_cb, LV_EVENT_LONG_PRESSED_REPEAT, p);
    for (int i = 0; i < 12; i++) {
        p->key[i] = ui_key(o, UI_MARGIN + i % 3 * (KEY_W + UI_GAP),
                           KEYS_Y + i / 3 * (KEY_H + UI_GAP), KEY_W, KEY_H, KEYS[i],
                           fonts->text_lg, key_cb, p);
        lv_obj_set_user_data(p->key[i], (void *)(intptr_t)i);
    }
    p->set = ui_button(o, UI_MARGIN, UI_CONTENT_H - UI_MARGIN - UI_BUTTON_H,
                       UI_SCREEN_W - 2 * UI_MARGIN, UI_BUTTON_H, TR(STR_UI_INPUT_SET),
                       fonts->text_md, UI_BTN_ACCENT, set_cb, p);
    return p;
}

void ui_numpad_destroy(UiNumPad *p) {
    if (!p) return;
    if (p->page.overlay) lv_obj_delete(p->page.overlay);
    free(p);
}

void ui_numpad_open(UiNumPad *p, const UiNumPadConfig *cfg) {
    if (!p || !cfg) return;
    p->min = cfg->min;
    p->max = cfg->max;
    p->decimals = cfg->decimals < 0 ? 0 : cfg->decimals > 3 ? 3 : cfg->decimals;
    p->on_confirm = cfg->on_confirm;
    p->ctx = cfg->ctx;
    snprintf(p->unit_text, sizeof(p->unit_text), "%s", cfg->unit ? cfg->unit : "");
    lv_label_set_text(p->unit, p->unit_text);
    ui_header_set(p->page.title, p->page.subtitle,
                  cfg->title ? cfg->title : TR(STR_UI_INPUT_NUM_TITLE), cfg->sub);
    p->neg = cfg->value < 0.0;
    p->len = snprintf(p->buf, sizeof(p->buf), "%.*f", p->decimals, fabs(cfg->value));
    if (p->len >= NUM_BUF) start_over(p);
    p->fresh = 1;
    ui_key_set(p->key[KEY_SIGN], NULL, 0, !cfg->allow_sign);
    ui_key_set(p->key[KEY_DOT], NULL, 0, p->decimals == 0);

    const lv_font_t *font = ui_font_number(0);
    lv_obj_set_style_text_font(p->value, font, 0);
    lv_obj_set_style_text_letter_space(p->value, -3, 0);
    lv_obj_set_y(p->value, VALUE_Y + (VALUE_H - ui_un(lv_font_get_line_height(font))) / 2);
    ui_set_hidden(p->page.overlay, 0);
    lv_obj_move_foreground(p->page.overlay);
    show(p);
    ui_transition_slide_in(p->page.overlay);
}

void ui_numpad_close(UiNumPad *p) {
    if (p) ui_set_hidden(p->page.overlay, 1);
}

int ui_numpad_is_open(const UiNumPad *p) {
    return p && !lv_obj_is_hidden(p->page.overlay);
}
