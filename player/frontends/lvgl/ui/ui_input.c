/* ui_input.c - see ui_input.h. */
#include "frontends/lvgl/ui/ui_input.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"
#include "shared/i18n.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* shared sheet chrome                                                 */
/* ------------------------------------------------------------------ */

static lv_obj_t *input_shade(lv_obj_t *parent, lv_event_cb_t cb, void *user) {
    lv_obj_t *shade = ui_obj_new(parent, 0, 0, UI_SCREEN_W, UI_BODY_H);
    lv_obj_set_style_bg_color(shade, C_SCRIM, 0);
    lv_obj_set_style_bg_opa(shade, LV_OPA_70, 0);
    lv_obj_add_flag(shade, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(shade);
    if (cb) lv_obj_add_event_cb(shade, cb, LV_EVENT_CLICKED, user);
    ui_set_hidden(shade, 1);
    return shade;
}

static lv_obj_t *input_card(lv_obj_t *shade, int y, int h) {
    lv_obj_t *card = ui_obj_new(shade, 12, y, UI_SCREEN_W - 24, h);
    lv_obj_set_style_bg_color(card, C_PANEL, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, C_LINE, 0);
    lv_obj_set_style_border_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 18, 0);
    lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(card);
    return card;
}

static lv_obj_t *input_close_btn(lv_obj_t *card, lv_event_cb_t cb, void *user) {
    lv_obj_t *btn = ui_obj_new(card, UI_SCREEN_W - 82, 8, 44, 44);
    lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(btn);
    lv_obj_set_style_radius(btn, LV_RADIUS_CIRCLE, 0);
    ui_style_pressed(btn, C_HOVER);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, user);
    lv_obj_t *x = ui_label_new(btn, LV_SYMBOL_CLOSE, ui_icon(20), C_MUTED, 0, 0);
    lv_obj_center(x);
    return btn;
}

/* Flat, borderless keys in the style of a modern soft keyboard.  The sheet
 * card keeps its outline; individual keys only have a fill and a pressed
 * shade, so they do not read as raised 3D buttons. */
static void input_style_matrix(lv_obj_t *m, const UiFonts *fonts, int gap) {
    lv_obj_set_style_bg_opa(m, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(m, 0, 0);
    lv_obj_set_style_pad_all(m, 0, 0);
    lv_obj_set_style_pad_row(m, gap, 0);
    lv_obj_set_style_pad_column(m, gap, 0);
    /* No key surface at rest: the glyph sits directly on the sheet.  LVGL's
     * default theme still adds an item border/shadow, so clear those parts
     * explicitly; only a transient pressed tint remains for touch feedback. */
    lv_obj_set_style_bg_opa(m, LV_OPA_TRANSP, LV_PART_ITEMS);
    lv_obj_set_style_border_width(m, 0, LV_PART_ITEMS);
    lv_obj_set_style_border_opa(m, LV_OPA_TRANSP, LV_PART_ITEMS);
    lv_obj_set_style_shadow_width(m, 0, LV_PART_ITEMS);
    lv_obj_set_style_shadow_opa(m, LV_OPA_TRANSP, LV_PART_ITEMS);
    lv_obj_set_style_outline_width(m, 0, LV_PART_ITEMS);
    lv_obj_set_style_outline_opa(m, LV_OPA_TRANSP, LV_PART_ITEMS);
    lv_obj_set_style_radius(m, 8, LV_PART_ITEMS);
    lv_obj_set_style_text_color(m, C_TEXT, LV_PART_ITEMS);
    lv_obj_set_style_text_font(m, fonts->text_sm, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(m, C_TRACK, LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(m, LV_OPA_30, LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_set_style_text_color(m, C_ACCENT,
                                LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_set_style_text_color(m, C_DIM,
                                LV_PART_ITEMS | LV_STATE_DISABLED);
    lv_obj_set_style_bg_opa(m, LV_OPA_TRANSP,
                            LV_PART_ITEMS | LV_STATE_DISABLED);
}

/* The shared ui_button() still styles outline/accent actions like page
 * buttons.  Keyboard actions are flat keys: fill only, no border. */
static void input_flat_button(lv_obj_t *btn, int accent) {
    lv_obj_set_style_border_width(btn, 0, 0);
    lv_obj_set_style_border_opa(btn, LV_OPA_TRANSP, 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_set_style_shadow_opa(btn, LV_OPA_TRANSP, 0);
    lv_obj_set_style_outline_width(btn, 0, 0);
    lv_obj_set_style_outline_opa(btn, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_TRANSP, 0);
    lv_obj_set_style_radius(btn, 8, 0);
    lv_obj_set_style_bg_color(btn, C_TRACK, LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(btn, LV_OPA_30, LV_STATE_PRESSED);
    lv_obj_t *label = lv_obj_get_child(btn, 0);
    if (label)
        lv_obj_set_style_text_color(label, accent ? C_ACCENT : C_TEXT, 0);
}

/* ------------------------------------------------------------------ */
/* numeric keypad                                                      */
/* ------------------------------------------------------------------ */

#define NUM_BUF 24

struct UiNumPad {
    const UiFonts *fonts;
    lv_obj_t *shade;
    lv_obj_t *card;
    lv_obj_t *title;
    lv_obj_t *value;
    lv_obj_t *unit;
    lv_obj_t *hint;
    lv_obj_t *matrix;

    char buf[NUM_BUF];
    int len;
    int sign;
    int fresh;
    int decimals;
    int allow_sign;
    double min, max;

    char title_text[64];
    char unit_text[8];
    void (*on_confirm)(void *ctx, double value);
    void *ctx;
};

static const char *const num_map[] = {
    "1", "2", "3", "\n",
    "4", "5", "6", "\n",
    "7", "8", "9", "\n",
    "\xC2\xB1", ".", "0", "",
};

static void num_hint_reset(UiNumPad *p) {
    char hint[96];
    if (p->unit_text[0])
        snprintf(hint, sizeof(hint), TR(STR_UI_INPUT_RANGE_UNIT_FMT), p->decimals, p->min,
                 p->decimals, p->max, p->unit_text);
    else
        snprintf(hint, sizeof(hint), TR(STR_UI_INPUT_RANGE_FMT), p->decimals, p->min,
                 p->decimals, p->max);
    lv_label_set_text(p->hint, hint);
    lv_obj_set_style_text_color(p->hint, C_CHEVRON, 0);
}

static void num_error(UiNumPad *p, const char *err) {
    lv_label_set_text(p->hint, err);
    lv_obj_set_style_text_color(p->hint, C_WARN, 0);
}

static void num_draw(UiNumPad *p) {
    char out[NUM_BUF + 4];
    snprintf(out, sizeof(out), "%s%s", p->sign ? "-" : "",
             p->len ? p->buf : "0");
    lv_label_set_text(p->value, out);
    lv_label_set_text(p->unit, p->unit_text);
}

static void num_digit(UiNumPad *p, int digit) {
    if (p->fresh) {
        p->buf[0] = 0;
        p->len = 0;
        p->sign = 0;
        p->fresh = 0;
    }
    const char *dot = strchr(p->buf, '.');
    if (dot) {
        int frac = p->len - (int)(dot - p->buf) - 1;
        if (frac >= p->decimals) return;
    } else if (p->len >= 6) {
        return;
    }
    if (p->len + 1 >= NUM_BUF) return;
    if (p->len == 1 && p->buf[0] == '0') {
        p->buf[0] = (char)('0' + digit);
        p->buf[1] = 0;
    } else {
        p->buf[p->len++] = (char)('0' + digit);
        p->buf[p->len] = 0;
    }
    num_hint_reset(p);
    num_draw(p);
}

static void num_dot(UiNumPad *p) {
    if (p->decimals == 0) return;
    if (p->fresh) {
        p->buf[0] = '0';
        p->buf[1] = 0;
        p->len = 1;
        p->sign = 0;
        p->fresh = 0;
    }
    if (strchr(p->buf, '.')) return;
    if (p->len + 1 >= NUM_BUF) return;
    p->buf[p->len++] = '.';
    p->buf[p->len] = 0;
    num_hint_reset(p);
    num_draw(p);
}

static void num_backspace(UiNumPad *p) {
    p->fresh = 0;
    if (p->len > 0) p->buf[--p->len] = 0;
    if (p->len == 0 && p->sign) p->sign = 0;
    num_hint_reset(p);
    num_draw(p);
}

static void num_clear(UiNumPad *p) {
    p->buf[0] = 0;
    p->len = 0;
    p->sign = 0;
    p->fresh = 0;
    num_hint_reset(p);
    num_draw(p);
}

static void num_sign(UiNumPad *p) {
    if (!p->allow_sign) return;
    p->sign = !p->sign;
    num_draw(p);
}

static void num_close_cb(lv_event_t *e) {
    UiNumPad *p = (UiNumPad *)lv_event_get_user_data(e);
    ui_numpad_close(p);
}

static void num_shade_cb(lv_event_t *e) {
    UiNumPad *p = (UiNumPad *)lv_event_get_user_data(e);
    if (!p || lv_event_get_target(e) != p->shade) return;
    ui_numpad_close(p);
}

static void num_back_cb(lv_event_t *e) {
    UiNumPad *p = (UiNumPad *)lv_event_get_user_data(e);
    num_backspace(p);
}

static void num_clear_btn_cb(lv_event_t *e) {
    UiNumPad *p = (UiNumPad *)lv_event_get_user_data(e);
    num_clear(p);
}

static void num_cancel_cb(lv_event_t *e) {
    UiNumPad *p = (UiNumPad *)lv_event_get_user_data(e);
    ui_numpad_close(p);
}

static void num_ok_cb(lv_event_t *e) {
    UiNumPad *p = (UiNumPad *)lv_event_get_user_data(e);
    if (!p) return;
    if (!p->len) {
        num_error(p, TR(STR_UI_INPUT_ENTER_NUM));
        return;
    }
    char *end = NULL;
    double v = strtod(p->buf, &end);
    if (!end || *end || !isfinite(v)) {
        num_error(p, TR(STR_UI_INPUT_BAD_NUM));
        return;
    }
    if (p->sign) v = -v;
    double scale = pow(10.0, p->decimals);
    v = round(v * scale) / scale;
    if (v < p->min - 1e-9 || v > p->max + 1e-9) {
        char err[96];
        if (p->unit_text[0])
            snprintf(err, sizeof(err), TR(STR_UI_INPUT_RANGE_UNIT_FMT), p->decimals,
                     p->min, p->decimals, p->max, p->unit_text);
        else
            snprintf(err, sizeof(err), TR(STR_UI_INPUT_RANGE_FMT), p->decimals,
                     p->min, p->decimals, p->max);
        num_error(p, err);
        return;
    }
    void (*cb)(void *, double) = p->on_confirm;
    void *ctx = p->ctx;
    ui_numpad_close(p);
    if (cb) cb(ctx, v);
}

static void num_matrix_cb(lv_event_t *e) {
    UiNumPad *p = (UiNumPad *)lv_event_get_user_data(e);
    if (!p) return;
    uint32_t id = lv_buttonmatrix_get_selected_button(p->matrix);
    if (id == LV_BUTTONMATRIX_BUTTON_NONE) return;
    const char *txt = lv_buttonmatrix_get_button_text(p->matrix, id);
    if (!txt) return;
    if (!strcmp(txt, "\xC2\xB1")) {
        num_sign(p);
    } else if (!strcmp(txt, ".")) {
        num_dot(p);
    } else if (txt[0] >= '0' && txt[0] <= '9' && !txt[1]) {
        num_digit(p, txt[0] - '0');
    }
}

UiNumPad *ui_numpad_create(lv_obj_t *parent, const UiFonts *fonts) {
    if (!parent || !fonts) return NULL;
    UiNumPad *p = calloc(1, sizeof(*p));
    if (!p) return NULL;
    p->fonts = fonts;
    p->shade = input_shade(parent, num_shade_cb, p);
    p->card = input_card(p->shade, UI_BODY_H - 508, 500);

    p->title = ui_label_new(p->card, "", fonts->text_lg, C_STRONG, 20, 18);
    lv_obj_set_size(p->title, 330, 32);
    lv_label_set_long_mode(p->title, LV_LABEL_LONG_CLIP);

    input_close_btn(p->card, num_close_cb, p);

    p->value = ui_label_new(p->card, "0", fonts->text_xl, C_STRONG, 20, 58);
    lv_obj_set_size(p->value, 300, 52);
    lv_label_set_long_mode(p->value, LV_LABEL_LONG_CLIP);

    p->unit = ui_label_new(p->card, "", fonts->text_md, C_MUTED, 330, 72);
    lv_obj_set_size(p->unit, 120, 28);

    p->hint = ui_label_new(p->card, "", fonts->text_xs, C_CHEVRON, 20, 112);
    lv_obj_set_size(p->hint, 416, 22);
    lv_label_set_long_mode(p->hint, LV_LABEL_LONG_CLIP);

    p->matrix = lv_buttonmatrix_create(p->card);
    lv_obj_set_pos(p->matrix, 20, 146);
    lv_obj_set_size(p->matrix, 416, 234);
    input_style_matrix(p->matrix, fonts, 6);
    lv_obj_set_style_text_font(p->matrix, fonts->text_xl, LV_PART_ITEMS);
    lv_obj_add_event_cb(p->matrix, num_matrix_cb, LV_EVENT_VALUE_CHANGED, p);
    lv_obj_add_flag(p->matrix, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(p->matrix);

    input_flat_button(ui_button(p->card, 20, 392, 204, 44, TR(STR_UI_INPUT_NUM_BACK),
                                fonts->text_sm, UI_BTN_OUTLINE, num_back_cb,
                                p), 0);
    input_flat_button(ui_button(p->card, 232, 392, 204, 44, TR(STR_UI_INPUT_CLEAR),
                                fonts->text_sm, UI_BTN_OUTLINE,
                                num_clear_btn_cb, p), 0);
    input_flat_button(ui_button(p->card, 20, 444, 204, 48, TR(STR_CANCEL),
                                fonts->text_base, UI_BTN_OUTLINE,
                                num_cancel_cb, p), 0);
    input_flat_button(ui_button(p->card, 232, 444, 204, 48, TR(STR_OK),
                                fonts->text_base, UI_BTN_ACCENT, num_ok_cb,
                                p), 1);
    return p;
}

void ui_numpad_destroy(UiNumPad *p) {
    if (!p) return;
    if (p->shade) lv_obj_delete(p->shade);
    free(p);
}

void ui_numpad_open(UiNumPad *p, const UiNumPadConfig *cfg) {
    if (!p || !cfg) return;
    p->min = cfg->min;
    p->max = cfg->max;
    p->decimals = cfg->decimals < 0 ? 0 : (cfg->decimals > 3 ? 3 : cfg->decimals);
    p->allow_sign = cfg->allow_sign ? 1 : 0;
    p->on_confirm = cfg->on_confirm;
    p->ctx = cfg->ctx;
    snprintf(p->title_text, sizeof(p->title_text), "%s",
             cfg->title ? cfg->title : TR(STR_UI_INPUT_NUM_TITLE));
    snprintf(p->unit_text, sizeof(p->unit_text), "%s", cfg->unit ? cfg->unit : "");
    lv_label_set_text(p->title, p->title_text);
    p->sign = cfg->value < 0.0 ? 1 : 0;
    double start = fabs(cfg->value);
    p->len = snprintf(p->buf, sizeof(p->buf), "%.*f", p->decimals, start);
    if (p->len < 0 || p->len >= NUM_BUF) {
        p->buf[0] = 0;
        p->len = 0;
    }
    p->fresh = 1;
    num_hint_reset(p);
    num_draw(p);

    lv_buttonmatrix_set_map(p->matrix, num_map);
    lv_buttonmatrix_ctrl_t ctrl[12];
    for (int i = 0; i < 12; i++)
        ctrl[i] = LV_BUTTONMATRIX_CTRL_CLICK_TRIG | 1;
    if (!p->allow_sign)
        ctrl[9] |= LV_BUTTONMATRIX_CTRL_DISABLED;
    if (p->decimals == 0)
        ctrl[10] |= LV_BUTTONMATRIX_CTRL_DISABLED;
    lv_buttonmatrix_set_ctrl_map(p->matrix, ctrl);

    ui_set_hidden(p->shade, 0);
    lv_obj_move_foreground(p->shade);
}

void ui_numpad_close(UiNumPad *p) {
    if (p && p->shade) ui_set_hidden(p->shade, 1);
}

int ui_numpad_is_open(const UiNumPad *p) {
    return p && p->shade && !lv_obj_is_hidden(p->shade);
}

/* ------------------------------------------------------------------ */
/* text keyboard                                                       */
/* ------------------------------------------------------------------ */

#define TXT_MAX 64

struct UiTextPad {
    const UiFonts *fonts;
    lv_obj_t *shade;
    lv_obj_t *card;
    lv_obj_t *title;
    lv_obj_t *counter;
    lv_obj_t *text;
    lv_obj_t *hint;
    lv_obj_t *matrix;
    lv_obj_t *ok_lbl;
    lv_obj_t *eye_btn;
    lv_obj_t *eye_lbl;

    char title_text[64];
    char placeholder[80];
    char hint_text[128];
    int max_len;
    int upper;
    int symbols;
    int dirty_hint;
    int password_mode;
    int masked;
    int no_trim;

    int (*validate)(void *ctx, const char *text, char *err, size_t errn);
    int (*on_confirm)(void *ctx, const char *text, char *err, size_t errn);
    void *ctx;
    const char *key_map[64];
};

#define TXT_SPACE "\x01"
#define TXT_BACK  "\x02"
#define TXT_CLEAR "\x03"
#define TXT_UPPER "\x04"
#define TXT_LOWER "\x05"

static const char *const txt_lower[] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "\n",
    "q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "\n",
    "a", "s", "d", "f", "g", "h", "j", "k", "l", TXT_BACK, "\n",
    TXT_UPPER, "z", "x", "c", "v", "b", "n", "m", "-", "/", "\n",
    "?123", TXT_SPACE, ".", TXT_CLEAR, "",
};

static const char *const txt_upper[] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "\n",
    "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "\n",
    "A", "S", "D", "F", "G", "H", "J", "K", "L", TXT_BACK, "\n",
    TXT_LOWER, "Z", "X", "C", "V", "B", "N", "M", "-", "/", "\n",
    "?123", TXT_SPACE, ".", TXT_CLEAR, "",
};

static const char *const txt_sym[] = {
    "!", "@", "#", "$", "%", "^", "&", "*", "(", ")", "\n",
    "-", "_", "=", "+", "[", "]", "{", "}", "<", ">", "\n",
    ";", ":", ",", ".", "?", "/", "\\", "|", "~", "'", "\n",
    "\"", "`", TXT_BACK, "\n",
    "ABC", TXT_SPACE, ".", TXT_CLEAR, "",
};

static void txt_hint_default(UiTextPad *p) {
    p->dirty_hint = 0;
    lv_label_set_text(p->hint, p->hint_text[0] ? p->hint_text
                      : TR(STR_UI_INPUT_TXT_HINT));
    lv_obj_set_style_text_color(p->hint, C_CHEVRON, 0);
}

static void txt_eye_cb(lv_event_t *e) {
    UiTextPad *p = (UiTextPad *)lv_event_get_user_data(e);
    if (!p || !p->password_mode) return;
    p->masked = !p->masked;
    lv_textarea_set_password_mode(p->text, p->masked != 0);
    lv_label_set_text(p->eye_lbl, TR(p->masked ? STR_UI_INPUT_SHOW : STR_UI_INPUT_HIDE));
}

static void txt_hint_error(UiTextPad *p, const char *err) {
    p->dirty_hint = 1;
    lv_label_set_text(p->hint, err);
    lv_obj_set_style_text_color(p->hint, C_WARN, 0);
}

static void txt_counter(UiTextPad *p) {
    const char *t = lv_textarea_get_text(p->text);
    char buf[24];
    snprintf(buf, sizeof(buf), "%d/%d", (int)strlen(t), p->max_len);
    lv_label_set_text(p->counter, buf);
}

static const char *txt_key_label(const char *k) {
    if (k[0] == '\x01') return TR(STR_UI_INPUT_KEY_SPACE);
    if (k[0] == '\x02') return TR(STR_UI_INPUT_KEY_BACK);
    if (k[0] == '\x03') return TR(STR_UI_INPUT_KEY_CLEAR);
    if (k[0] == '\x04') return TR(STR_UI_INPUT_KEY_UPPER);
    if (k[0] == '\x05') return TR(STR_UI_INPUT_KEY_LOWER);
    return k;
}

static void txt_apply_map(UiTextPad *p) {
    const char *const *src = p->symbols ? txt_sym
                                        : (p->upper ? txt_upper : txt_lower);
    int k = 0;
    for (; src[k] && src[k][0] && k < 63; k++)
        p->key_map[k] = txt_key_label(src[k]);
    p->key_map[k] = "";
    lv_buttonmatrix_set_map(p->matrix, (const char *const *)p->key_map);
    int n = 0;
    for (int i = 0; p->key_map[i] && p->key_map[i][0]; i++)
        if (strcmp(p->key_map[i], "\n")) n++;
    lv_buttonmatrix_ctrl_t ctrl[64];
    if (n > 64) n = 64;
    for (int i = 0; i < n; i++) ctrl[i] = LV_BUTTONMATRIX_CTRL_CLICK_TRIG | 1;
    if (n >= 4) {
        ctrl[n - 4] = LV_BUTTONMATRIX_CTRL_CLICK_TRIG | 1;
        ctrl[n - 3] = LV_BUTTONMATRIX_CTRL_CLICK_TRIG | 7;
        ctrl[n - 2] = LV_BUTTONMATRIX_CTRL_CLICK_TRIG | 1;
        ctrl[n - 1] = LV_BUTTONMATRIX_CTRL_CLICK_TRIG | 1;
    }
    lv_buttonmatrix_set_ctrl_map(p->matrix, ctrl);
}

static void txt_text_cb(lv_event_t *e) {
    UiTextPad *p = (UiTextPad *)lv_event_get_user_data(e);
    if (!p) return;
    txt_counter(p);
    if (p->dirty_hint) txt_hint_default(p);
}

static void txt_close_cb(lv_event_t *e) {
    UiTextPad *p = (UiTextPad *)lv_event_get_user_data(e);
    ui_textpad_close(p);
}

static void txt_shade_cb(lv_event_t *e) {
    UiTextPad *p = (UiTextPad *)lv_event_get_user_data(e);
    if (!p || lv_event_get_target(e) != p->shade) return;
    ui_textpad_close(p);
}

static void txt_cancel_cb(lv_event_t *e) {
    UiTextPad *p = (UiTextPad *)lv_event_get_user_data(e);
    ui_textpad_close(p);
}

static void txt_confirm_cb(lv_event_t *e) {
    UiTextPad *p = (UiTextPad *)lv_event_get_user_data(e);
    if (!p) return;
    const char *raw = lv_textarea_get_text(p->text);
    char text[TXT_MAX + 1];
    snprintf(text, sizeof(text), "%s", raw ? raw : "");
    char *s = text;
    if (!p->no_trim) {
        while (*s && isspace((unsigned char)*s)) s++;
    }
    size_t n = strlen(s);
    if (!p->no_trim) {
        while (n > 0 && isspace((unsigned char)s[n - 1])) s[--n] = 0;
    }
    if (!n) {
        txt_hint_error(p, TR(p->password_mode ? STR_UI_INPUT_EMPTY_PASS : STR_UI_INPUT_EMPTY_NAME));
        return;
    }
    if ((int)n > p->max_len) {
        txt_hint_error(p, TR(STR_UI_INPUT_TOO_LONG));
        return;
    }
    char err[160] = "";
    if (p->validate && p->validate(p->ctx, s, err, sizeof(err)) != 0) {
        txt_hint_error(p, err[0] ? err : TR(STR_UI_INPUT_INVALID));
        return;
    }
    if (p->on_confirm &&
        p->on_confirm(p->ctx, s, err, sizeof(err)) != 0) {
        txt_hint_error(p, err[0] ? err : TR(STR_UI_INPUT_SAVE_FAIL));
        return;
    }
    ui_textpad_close(p);
}

static void txt_matrix_cb(lv_event_t *e) {
    UiTextPad *p = (UiTextPad *)lv_event_get_user_data(e);
    if (!p) return;
    uint32_t id = lv_buttonmatrix_get_selected_button(p->matrix);
    if (id == LV_BUTTONMATRIX_BUTTON_NONE) return;
    const char *txt = lv_buttonmatrix_get_button_text(p->matrix, id);
    if (!txt || !txt[0]) return;

    const char *k_back = TR(STR_UI_INPUT_KEY_BACK);
    /* Only backspace repeats; holding a letter must not spam the field. */
    if (lv_event_get_code(e) == LV_EVENT_LONG_PRESSED_REPEAT &&
        strcmp(txt, k_back))
        return;

    if (!strcmp(txt, k_back)) { lv_textarea_delete_char(p->text); return; }
    if (!strcmp(txt, TR(STR_UI_INPUT_KEY_CLEAR))) {
        lv_textarea_set_text(p->text, "");
        lv_textarea_set_cursor_pos(p->text, LV_TEXTAREA_CURSOR_LAST);
        return;
    }
    if (!strcmp(txt, TR(STR_UI_INPUT_KEY_UPPER))) { p->upper = 1; txt_apply_map(p); return; }
    if (!strcmp(txt, TR(STR_UI_INPUT_KEY_LOWER))) { p->upper = 0; txt_apply_map(p); return; }
    if (!strcmp(txt, "?123")) { p->symbols = 1; txt_apply_map(p); return; }
    if (!strcmp(txt, "ABC")) { p->symbols = 0; txt_apply_map(p); return; }
    if (!strcmp(txt, TR(STR_UI_INPUT_KEY_SPACE))) { lv_textarea_add_char(p->text, ' '); return; }
    /* Single-character keys: letters, digits and symbols. */
    lv_textarea_add_text(p->text, txt);
}

UiTextPad *ui_textpad_create(lv_obj_t *parent, const UiFonts *fonts) {
    if (!parent || !fonts) return NULL;
    UiTextPad *p = calloc(1, sizeof(*p));
    if (!p) return NULL;
    p->fonts = fonts;
    p->shade = input_shade(parent, txt_shade_cb, p);
    p->card = input_card(p->shade, UI_BODY_H - 466, 458);

    p->title = ui_label_new(p->card, "", fonts->text_lg, C_STRONG, 20, 18);
    lv_obj_set_size(p->title, 250, 32);
    lv_label_set_long_mode(p->title, LV_LABEL_LONG_CLIP);

    p->counter = ui_label_new(p->card, "", fonts->text_xs, C_CHEVRON,
                              UI_SCREEN_W - 192, 26);
    lv_obj_set_size(p->counter, 100, 22);
    lv_obj_set_style_text_align(p->counter, LV_TEXT_ALIGN_RIGHT, 0);

    input_close_btn(p->card, txt_close_cb, p);

    p->text = lv_textarea_create(p->card);
    lv_obj_set_pos(p->text, 16, 56);
    lv_obj_set_size(p->text, 424, 50);
    lv_textarea_set_one_line(p->text, true);
    lv_obj_set_style_bg_color(p->text, C_PANEL_DEEP, 0);
    lv_obj_set_style_bg_opa(p->text, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(p->text, 0, 0);
    lv_obj_set_style_radius(p->text, 8, 0);
    lv_obj_set_style_pad_left(p->text, 14, 0);
    lv_obj_set_style_pad_right(p->text, 14, 0);
    lv_obj_set_style_pad_top(p->text, 10, 0);
    lv_obj_set_style_pad_bottom(p->text, 10, 0);
    lv_obj_set_style_text_color(p->text, C_TEXT, 0);
    lv_obj_set_style_text_font(p->text, fonts->text_md, 0);
    lv_obj_set_style_bg_color(p->text, C_ACCENT, LV_PART_CURSOR);
    lv_obj_set_style_bg_opa(p->text, LV_OPA_COVER, LV_PART_CURSOR);
    lv_obj_set_style_width(p->text, 2, LV_PART_CURSOR);
    lv_obj_set_style_text_color(p->text, C_CHEVRON,
                                LV_PART_TEXTAREA_PLACEHOLDER);
    lv_obj_add_event_cb(p->text, txt_text_cb, LV_EVENT_VALUE_CHANGED, p);
    ui_mark_interactive(p->text);

    p->eye_btn = ui_button(p->card, 376, 56, 64, 50, TR(STR_UI_INPUT_SHOW),
                           fonts->text_xs, UI_BTN_OUTLINE, txt_eye_cb, p);
    input_flat_button(p->eye_btn, 0);
    p->eye_lbl = lv_obj_get_child(p->eye_btn, 0);
    ui_set_hidden(p->eye_btn, 1);

    p->hint = ui_label_new(p->card, "", fonts->text_xs, C_CHEVRON, 16, 112);
    lv_obj_set_size(p->hint, 424, 20);
    lv_label_set_long_mode(p->hint, LV_LABEL_LONG_CLIP);

    p->matrix = lv_buttonmatrix_create(p->card);
    lv_obj_set_pos(p->matrix, 16, 138);
    lv_obj_set_size(p->matrix, 424, 246);
    input_style_matrix(p->matrix, fonts, 4);
    lv_obj_set_style_text_font(p->matrix, fonts->text_sm, LV_PART_ITEMS);
    lv_obj_add_event_cb(p->matrix, txt_matrix_cb, LV_EVENT_VALUE_CHANGED, p);
    lv_obj_add_event_cb(p->matrix, txt_matrix_cb,
                        LV_EVENT_LONG_PRESSED_REPEAT, p);
    lv_obj_add_flag(p->matrix, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(p->matrix);

    input_flat_button(ui_button(p->card, 16, 396, 208, 48, TR(STR_CANCEL),
                                fonts->text_base, UI_BTN_OUTLINE,
                                txt_cancel_cb, p), 0);
    lv_obj_t *ok = ui_button(p->card, 232, 396, 208, 48, TR(STR_SAVE),
                             fonts->text_base, UI_BTN_ACCENT,
                             txt_confirm_cb, p);
    input_flat_button(ok, 1);
    p->ok_lbl = lv_obj_get_child(ok, 0);
    return p;
}

void ui_textpad_destroy(UiTextPad *p) {
    if (!p) return;
    if (p->shade) lv_obj_delete(p->shade);
    free(p);
}

void ui_textpad_set_error(UiTextPad *p, const char *err) {
    if (!p) return;
    if (err && err[0]) txt_hint_error(p, err);
}

void ui_textpad_open(UiTextPad *p, const UiTextPadConfig *cfg) {
    if (!p || !cfg) return;
    p->max_len = cfg->max_len > 0 ? cfg->max_len : 24;
    if (p->max_len > TXT_MAX) p->max_len = TXT_MAX;
    p->validate = cfg->validate;
    p->on_confirm = cfg->on_confirm;
    p->ctx = cfg->ctx;
    p->password_mode = cfg->password_mode ? 1 : 0;
    p->masked = p->password_mode;
    p->no_trim = cfg->no_trim ? 1 : 0;
    snprintf(p->hint_text, sizeof(p->hint_text), "%s", cfg->hint ? cfg->hint : "");
    lv_label_set_text(p->ok_lbl, cfg->confirm_label ? cfg->confirm_label : TR(STR_SAVE));
    lv_obj_set_size(p->text, p->password_mode ? 352 : 424, 50);
    ui_set_hidden(p->eye_btn, !p->password_mode);
    lv_textarea_set_password_mode(p->text, p->masked != 0);
    if (p->password_mode) lv_label_set_text(p->eye_lbl, TR(STR_UI_INPUT_SHOW));
    snprintf(p->title_text, sizeof(p->title_text), "%s",
             cfg->title ? cfg->title : TR(STR_UI_INPUT_NAME_TITLE));
    snprintf(p->placeholder, sizeof(p->placeholder), "%s",
             cfg->placeholder ? cfg->placeholder : "");
    lv_label_set_text(p->title, p->title_text);
    lv_textarea_set_placeholder_text(p->text, p->placeholder);
    lv_textarea_set_max_length(p->text, (uint32_t)p->max_len);
    char initial[TXT_MAX + 1];
    snprintf(initial, sizeof(initial), "%s", cfg->initial ? cfg->initial : "");
    if ((int)strlen(initial) > p->max_len) initial[p->max_len] = 0;
    lv_textarea_set_text(p->text, initial);
    lv_textarea_set_cursor_pos(p->text, LV_TEXTAREA_CURSOR_LAST);
    p->upper = 0;
    p->symbols = 0;
    txt_hint_default(p);
    txt_counter(p);
    txt_apply_map(p);

    ui_set_hidden(p->shade, 0);
    lv_obj_move_foreground(p->shade);
}

void ui_textpad_close(UiTextPad *p) {
    if (!p) return;
    if (p->password_mode && p->text) lv_textarea_set_text(p->text, "");
    if (p->shade) ui_set_hidden(p->shade, 1);
}

int ui_textpad_is_open(const UiTextPad *p) {
    return p && p->shade && !lv_obj_is_hidden(p->shade);
}
