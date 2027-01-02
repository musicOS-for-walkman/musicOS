/* ui_input.h - the number pad and the keyboard.
 *
 * The player is touch-only, and LVGL's lv_keyboard has no number row and does
 * not fit the 480 px pages.  Both are pages of their own on top of the page
 * that asks, with the arrow as the way out (ui_numpad.c, ui_textpad.c).
 * `parent` is UI_CONTENT_H high; a pad is opened and closed, never recreated.
 */
#ifndef PLAYER_UI_INPUT_H
#define PLAYER_UI_INPUT_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"

#include <stddef.h>

typedef struct UiNumPad UiNumPad;
typedef struct UiTextPad UiTextPad;

typedef struct {
    const char *title;      /* what the number is */
    const char *sub;        /* where it belongs, may be NULL */
    const char *unit;       /* "Hz", "dB", "" */
    double min, max;
    int decimals;           /* 0..3 */
    int allow_sign;         /* show +/- */
    double value;
    void (*on_confirm)(void *ctx, double value);
    void *ctx;
} UiNumPadConfig;

UiNumPad *ui_numpad_create(lv_obj_t *parent, const UiFonts *fonts);
void ui_numpad_destroy(UiNumPad *pad);
void ui_numpad_open(UiNumPad *pad, const UiNumPadConfig *cfg);
void ui_numpad_close(UiNumPad *pad);
int ui_numpad_is_open(const UiNumPad *pad);

typedef struct {
    const char *title;
    const char *sub;          /* quiet line below it, may be NULL */
    const char *placeholder;  /* shown while empty */
    const char *initial;      /* prefilled text, may be NULL */
    const char *hint;         /* quiet line below the text, may be NULL */
    const char *confirm_label;/* confirm button text, NULL: Save */
    int max_len;              /* hard byte limit, clamped to 64 */
    int password_mode;        /* 1: mask input with show/hide toggle */
    int no_trim;              /* 1: keep leading/trailing spaces */
    /* Optional extra validation (duplicate name, ...).  Return 0 to accept;
     * otherwise write a message to err and the page stays open. */
    int (*validate)(void *ctx, const char *text, char *err, size_t errn);
    /* Return 0 on success (the page closes), -1 with err filled to keep it
     * open.  The text has already been length-checked (and trimmed unless no_trim). */
    int (*on_confirm)(void *ctx, const char *text, char *err, size_t errn);
    void *ctx;
} UiTextPadConfig;

UiTextPad *ui_textpad_create(lv_obj_t *parent, const UiFonts *fonts);
void ui_textpad_destroy(UiTextPad *pad);
void ui_textpad_open(UiTextPad *pad, const UiTextPadConfig *cfg);
void ui_textpad_close(UiTextPad *pad);
int ui_textpad_is_open(const UiTextPad *pad);
/* Page-level errors (disk full, duplicate name) can reuse the hint line. */
void ui_textpad_set_error(UiTextPad *pad, const char *err);

#endif /* PLAYER_UI_INPUT_H */
