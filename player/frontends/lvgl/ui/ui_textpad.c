/* ui_textpad.c - the keyboard page, see ui_input.h.
 *
 * The keys are ten across and narrow, so every letter shows above the finger
 * while it is pressed.  Shift is for one letter. */
#include "frontends/lvgl/ui/ui_input.h"

#include "frontends/lvgl/ui/ui_key.h"
#include "frontends/lvgl/ui/ui_shell.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_transition.h"
#include "frontends/lvgl/ui/ui_widgets.h"
#include "shared/i18n.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TEXT_MAX  64

#define FIELD_Y   UI_HEADER_H
#define FIELD_H   72
#define LINE_H    2
#define NOTE_Y    (FIELD_Y + FIELD_H + 12)
#define COUNT_W   90

#define KEY_H     68
#define ROW_STEP  (KEY_H + 8)
#define KEY_GAP   6
#define SIDE      6
#define ROWS      5
#define BOARD_H   (ROWS * ROW_STEP - 8)
#define BOARD_Y   (UI_CONTENT_H - UI_GAP - BOARD_H)
#define BTN_Y     (BOARD_Y - 20 - UI_BUTTON_H)
#define POP_W     72
#define POP_H     84
#define POP_MS    260

/* One row: the letters, the signs in the same places, its inset and the keys
 * before and after.  Both strings of a row are equally long. */
#define CHARS 39
static const char LETTERS[CHARS + 1] = "1234567890" "qwertyuiop" "asdfghjkl" "zxcvbnm" "-./";
static const char SIGNS[CHARS + 1]   = "1234567890" "!@#$%^&*()" "_=+[]{};:" "\"'?<>|~" ",\\`";

struct UiTextPad {
    const UiFonts *fonts;
    UiShell page;
    lv_obj_t *text;
    lv_obj_t *eye;
    lv_obj_t *line;
    lv_obj_t *note;
    lv_obj_t *count;
    lv_obj_t *ok;
    lv_obj_t *key[CHARS];
    lv_obj_t *shift, *del, *mode;
    lv_obj_t *pop;
    lv_obj_t *pop_key;
    lv_timer_t *pop_timer;

    char note_text[128];
    int max_len;
    int upper;
    int signs;
    int failed;            /* the note shows what went wrong */
    int password_mode;
    int masked;
    int no_trim;
    int (*validate)(void *ctx, const char *text, char *err, size_t errn);
    int (*on_confirm)(void *ctx, const char *text, char *err, size_t errn);
    void *ctx;
};

/* ---- the line above the keys --------------------------------------------- */

static void set_note(UiTextPad *p, const char *text, int failed) {
    p->failed = failed;
    ui_label_set_if_changed(p->note, text);
    lv_obj_set_style_text_color(p->note, failed ? C_WARN : C_DIM, 0);
    lv_obj_set_style_bg_color(p->line, failed ? C_WARN : C_DIVIDER, 0);
}

/* The text without the spaces around it, unless they count. */
static const char *trimmed(const UiTextPad *p, char *buf, size_t n) {
    snprintf(buf, n, "%s", lv_textarea_get_text(p->text));
    if (p->no_trim) return buf;
    char *s = buf;
    while (isspace((unsigned char)*s)) s++;
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) s[--len] = 0;
    return s;
}

static void text_cb(lv_event_t *e) {
    UiTextPad *p = (UiTextPad *)lv_event_get_user_data(e);
    char buf[TEXT_MAX * 4 + 1];
    lv_label_set_text_fmt(p->count, TR(STR_UI_INPUT_COUNT_FMT),
                          (int)strlen(lv_textarea_get_text(p->text)), p->max_len);
    if (p->failed) set_note(p, p->note_text, 0);
    ui_button_set(p->ok, NULL, UI_BTN_ACCENT, !trimmed(p, buf, sizeof(buf))[0]);
}

static void mask(UiTextPad *p, int on) {
    p->masked = on;
    lv_textarea_set_password_mode(p->text, on != 0);
    lv_label_set_text(lv_obj_get_child(p->eye, 0), on ? LV_SYMBOL_EYE_OPEN
                                                      : LV_SYMBOL_EYE_CLOSE);
}

static void eye_cb(lv_event_t *e) {
    UiTextPad *p = (UiTextPad *)lv_event_get_user_data(e);
    mask(p, !p->masked);
}

static void close_cb(lv_event_t *e) {
    ui_textpad_close((UiTextPad *)lv_event_get_user_data(e));
}

static void ok_cb(lv_event_t *e) {
    UiTextPad *p = (UiTextPad *)lv_event_get_user_data(e);
    char buf[TEXT_MAX * 4 + 1], err[160] = "";
    const char *s = trimmed(p, buf, sizeof(buf));
    if (!s[0]) return;
    if ((int)strlen(s) > p->max_len) {
        set_note(p, TR(STR_UI_INPUT_TOO_LONG), 1);
    } else if (p->validate && p->validate(p->ctx, s, err, sizeof(err)) != 0) {
        set_note(p, err[0] ? err : TR(STR_UI_INPUT_INVALID), 1);
    } else if (p->on_confirm && p->on_confirm(p->ctx, s, err, sizeof(err)) != 0) {
        set_note(p, err[0] ? err : TR(STR_UI_INPUT_SAVE_FAIL), 1);
    } else {
        ui_textpad_close(p);
    }
}

/* ---- keys ---------------------------------------------------------------- */

static void show_keys(UiTextPad *p) {
    const char *set = p->signs ? SIGNS : LETTERS;
    for (int i = 0; i < CHARS; i++) {
        char c[2] = { set[i], 0 };
        if (p->upper && !p->signs) c[0] = (char)toupper((unsigned char)c[0]);
        ui_key_set(p->key[i], c, 0, 0);
    }
    ui_key_set(p->shift, NULL, p->upper && !p->signs, p->signs);
    ui_key_set(p->mode, p->signs ? "abc" : "#+=", 0, 0);
}

static void pop_hide(UiTextPad *p) {
    ui_set_hidden(p->pop, 1);
    lv_timer_pause(p->pop_timer);
}

static void pop_timer_cb(lv_timer_t *t) {
    /* It stays while the key is held. */
    UiTextPad *p = (UiTextPad *)lv_timer_get_user_data(t);
    if (!lv_obj_has_state(p->pop_key, LV_STATE_PRESSED)) pop_hide(p);
}

static void key_down_cb(lv_event_t *e) {
    UiTextPad *p = (UiTextPad *)lv_event_get_user_data(e);
    lv_obj_t *key = lv_event_get_current_target_obj(e);
    int x = ui_un(lv_obj_get_x(key) + lv_obj_get_width(key) / 2) - POP_W / 2;
    x = x < 4 ? 4 : x > UI_SCREEN_W - 4 - POP_W ? UI_SCREEN_W - 4 - POP_W : x;
    lv_obj_set_pos(p->pop, x, ui_un(lv_obj_get_y(key)) - 8 - POP_H);
    lv_label_set_text(lv_obj_get_child(p->pop, 0),
                      lv_label_get_text(lv_obj_get_child(key, 0)));
    p->pop_key = key;
    ui_set_hidden(p->pop, 0);
    lv_timer_reset(p->pop_timer);
    lv_timer_resume(p->pop_timer);
}

static void key_cb(lv_event_t *e) {
    UiTextPad *p = (UiTextPad *)lv_event_get_user_data(e);
    lv_obj_t *key = lv_event_get_current_target_obj(e);
    lv_textarea_add_text(p->text, lv_label_get_text(lv_obj_get_child(key, 0)));
    if (!p->upper || p->signs) return;
    p->upper = 0;
    show_keys(p);
}

static void space_cb(lv_event_t *e) {
    lv_textarea_add_char(((UiTextPad *)lv_event_get_user_data(e))->text, ' ');
}

static void del_cb(lv_event_t *e) {
    lv_textarea_delete_char(((UiTextPad *)lv_event_get_user_data(e))->text);
}

static void clear_cb(lv_event_t *e) {
    lv_textarea_set_text(((UiTextPad *)lv_event_get_user_data(e))->text, "");
}

static void shift_cb(lv_event_t *e) {
    UiTextPad *p = (UiTextPad *)lv_event_get_user_data(e);
    p->upper = !p->upper;
    show_keys(p);
}

static void mode_cb(lv_event_t *e) {
    UiTextPad *p = (UiTextPad *)lv_event_get_user_data(e);
    p->signs = !p->signs;
    show_keys(p);
}

/* `n` keys from number `first`, sharing the room from x0 to x1. */
static void char_row(UiTextPad *p, int row, int first, int n, int x0, int x1) {
    const int room = x1 - x0 + KEY_GAP;
    for (int i = 0; i < n; i++) {
        const int a = x0 + room * i / n, b = x0 + room * (i + 1) / n - KEY_GAP;
        lv_obj_t *k = ui_key(p->page.overlay, a, BOARD_Y + row * ROW_STEP, b - a, KEY_H,
                             "", p->fonts->text_md, key_cb, p);
        lv_obj_add_event_cb(k, key_down_cb, LV_EVENT_PRESSED, p);
        p->key[first + i] = k;
    }
}

static lv_obj_t *side_key(UiTextPad *p, int row, int x, int w, const char *text,
                          const lv_font_t *font, lv_event_cb_t cb) {
    return ui_key(p->page.overlay, x, BOARD_Y + row * ROW_STEP, w, KEY_H, text, font,
                  cb, p);
}

static void make_keys(UiTextPad *p) {
    enum { WIDE = 64, CHAR = 41, R = UI_SCREEN_W - SIDE };
    const lv_font_t *sm = p->fonts->text_sm, *icon = ui_icon(28);
    char_row(p, 0, 0, 10, SIDE, R);
    char_row(p, 1, 10, 10, SIDE, R);
    char_row(p, 2, 20, 9, SIDE + 24, R - 24);
    p->shift = side_key(p, 3, SIDE, WIDE, UI_ICON_SHIFT, icon, shift_cb);
    char_row(p, 3, 29, 7, SIDE + WIDE + KEY_GAP, R - WIDE - KEY_GAP);
    p->del = side_key(p, 3, R - WIDE, WIDE, LV_SYMBOL_BACKSPACE, icon, del_cb);
    lv_obj_add_event_cb(p->del, del_cb, LV_EVENT_LONG_PRESSED_REPEAT, p);

    int x = SIDE;
    p->mode = side_key(p, 4, x, WIDE, "", sm, mode_cb);
    x += WIDE + KEY_GAP;
    char_row(p, 4, 36, 1, x, x + CHAR);
    x += CHAR + KEY_GAP;
    const int clear_x = R - WIDE, two = 2 * (CHAR + KEY_GAP);
    (void)side_key(p, 4, x, clear_x - two - KEY_GAP - x, TR(STR_UI_INPUT_KEY_SPACE), sm,
                   space_cb);
    char_row(p, 4, 37, 2, clear_x - two, clear_x - KEY_GAP);
    (void)side_key(p, 4, clear_x, WIDE, TR(STR_UI_INPUT_KEY_CLEAR), sm, clear_cb);
}

/* ---- page ---------------------------------------------------------------- */

static void make_field(UiTextPad *p) {
    lv_obj_t *o = p->page.overlay;
    const UiFonts *f = p->fonts;
    const int w = UI_SCREEN_W - 2 * UI_MARGIN, th = ui_un(lv_font_get_line_height(f->text_lg));
    p->text = lv_textarea_create(o);
    lv_obj_remove_style_all(p->text);
    lv_obj_set_pos(p->text, UI_MARGIN, FIELD_Y);
    lv_obj_set_size(p->text, w, FIELD_H);
    lv_textarea_set_one_line(p->text, true);
    /* One line sets the height to the text; keep the whole strip tappable. */
    lv_obj_set_height(p->text, FIELD_H);
    lv_obj_set_scrollbar_mode(p->text, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_pad_top(p->text, (FIELD_H - th) / 2, 0);
    lv_obj_set_style_text_font(p->text, f->text_lg, 0);
    lv_obj_set_style_text_color(p->text, C_STRONG, 0);
    lv_obj_set_style_text_color(p->text, C_CHEVRON, LV_PART_TEXTAREA_PLACEHOLDER);
    lv_obj_set_style_border_side(p->text, LV_BORDER_SIDE_LEFT, LV_PART_CURSOR);
    lv_obj_set_style_border_width(p->text, 3, LV_PART_CURSOR);
    lv_obj_set_style_pad_left(p->text, -2, LV_PART_CURSOR);
    lv_obj_set_style_border_color(p->text, C_ACCENT, LV_PART_CURSOR);
    lv_obj_set_style_border_opa(p->text, LV_OPA_COVER, LV_PART_CURSOR);
    lv_obj_set_style_bg_opa(p->text, LV_OPA_TRANSP, LV_PART_CURSOR);
    lv_obj_add_event_cb(p->text, text_cb, LV_EVENT_VALUE_CHANGED, p);
    ui_mark_interactive(p->text);
    p->eye = ui_icon_button(o, UI_SCREEN_W - 4 - UI_TOUCH, FIELD_Y, UI_TOUCH, FIELD_H,
                            LV_SYMBOL_EYE_OPEN, 32, C_MUTED, eye_cb, p);

    p->line = ui_obj_new(o, UI_MARGIN, FIELD_Y + FIELD_H, w, LINE_H);
    lv_obj_set_style_bg_opa(p->line, LV_OPA_COVER, 0);
    p->note = ui_label_new(o, "", f->text_xs, C_DIM, UI_MARGIN, NOTE_Y);
    lv_label_set_long_mode(p->note, LV_LABEL_LONG_DOT);
    lv_obj_set_size(p->note, w - COUNT_W - UI_GAP, 50);
    p->count = ui_label_new(o, "", f->text_xs, C_DIM,
                            UI_SCREEN_W - UI_MARGIN - COUNT_W, NOTE_Y);
    lv_obj_set_width(p->count, COUNT_W);
    lv_obj_set_style_text_align(p->count, LV_TEXT_ALIGN_RIGHT, 0);
}

UiTextPad *ui_textpad_create(lv_obj_t *parent, const UiFonts *fonts) {
    if (!parent || !fonts) return NULL;
    UiTextPad *p = calloc(1, sizeof(*p));
    if (!p) return NULL;
    p->fonts = fonts;
    UiShellParams sp = { .title = "", .fonts = fonts, .back_cb = close_cb, .user = p };
    ui_shell_create(&p->page, parent, &sp);
    make_field(p);
    p->ok = ui_button(p->page.overlay, UI_MARGIN, BTN_Y, UI_SCREEN_W - 2 * UI_MARGIN,
                      UI_BUTTON_H, TR(STR_SAVE), fonts->text_md, UI_BTN_ACCENT, ok_cb, p);
    make_keys(p);

    p->pop = ui_card(p->page.overlay, 0, 0, POP_W, POP_H);
    lv_obj_remove_flag(p->pop, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(p->pop, C_TRACK, 0);
    lv_obj_set_style_outline_width(p->pop, 3, 0);
    lv_obj_set_style_outline_color(p->pop, C_BG, 0);
    lv_obj_set_style_outline_opa(p->pop, LV_OPA_COVER, 0);
    lv_obj_center(ui_label_new(p->pop, "", fonts->text_xl, C_STRONG, 0, 0));
    p->pop_timer = lv_timer_create(pop_timer_cb, POP_MS, p);
    pop_hide(p);
    return p;
}

void ui_textpad_destroy(UiTextPad *p) {
    if (!p) return;
    lv_timer_delete(p->pop_timer);
    if (p->page.overlay) lv_obj_delete(p->page.overlay);
    free(p);
}

void ui_textpad_set_error(UiTextPad *p, const char *err) {
    if (p && err && err[0]) set_note(p, err, 1);
}

void ui_textpad_open(UiTextPad *p, const UiTextPadConfig *cfg) {
    if (!p || !cfg) return;
    p->max_len = cfg->max_len > 0 && cfg->max_len < TEXT_MAX ? cfg->max_len
                 : cfg->max_len > 0 ? TEXT_MAX : 24;
    p->validate = cfg->validate;
    p->on_confirm = cfg->on_confirm;
    p->ctx = cfg->ctx;
    p->password_mode = cfg->password_mode ? 1 : 0;
    p->no_trim = cfg->no_trim ? 1 : 0;
    snprintf(p->note_text, sizeof(p->note_text), "%s", cfg->hint ? cfg->hint : "");
    ui_header_set(p->page.title, p->page.subtitle,
                  cfg->title ? cfg->title : TR(STR_UI_INPUT_NAME_TITLE), cfg->sub);
    ui_button_set(p->ok, cfg->confirm_label ? cfg->confirm_label : TR(STR_SAVE),
                  UI_BTN_ACCENT, 1);

    lv_obj_set_width(p->text, UI_SCREEN_W - 2 * UI_MARGIN -
                                  (p->password_mode ? UI_TOUCH - 20 : 0));
    ui_set_hidden(p->eye, !p->password_mode);
    mask(p, p->password_mode);
    lv_textarea_set_placeholder_text(p->text, cfg->placeholder ? cfg->placeholder : "");
    lv_textarea_set_max_length(p->text, (uint32_t)p->max_len);
    char initial[TEXT_MAX + 1];
    snprintf(initial, (size_t)p->max_len + 1, "%s", cfg->initial ? cfg->initial : "");
    set_note(p, p->note_text, 0);
    lv_textarea_set_text(p->text, initial);
    lv_textarea_set_cursor_pos(p->text, LV_TEXTAREA_CURSOR_LAST);
    lv_obj_add_state(p->text, LV_STATE_FOCUSED);
    lv_obj_send_event(p->text, LV_EVENT_VALUE_CHANGED, NULL);
    /* A new name starts with a capital letter. */
    p->upper = !p->password_mode && !initial[0];
    p->signs = 0;
    show_keys(p);
    pop_hide(p);

    ui_set_hidden(p->page.overlay, 0);
    lv_obj_move_foreground(p->page.overlay);
    ui_transition_slide_in(p->page.overlay);
}

void ui_textpad_close(UiTextPad *p) {
    if (!p) return;
    pop_hide(p);
    ui_set_hidden(p->page.overlay, 1);
}

int ui_textpad_is_open(const UiTextPad *p) {
    return p && !lv_obj_is_hidden(p->page.overlay);
}
