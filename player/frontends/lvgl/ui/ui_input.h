/* ui_input.h - numeric keypad and simple ASCII keyboard.
 *
 * The player is touch-only on the device.  LVGL's lv_keyboard is aimed at
 * textareas and has no persistent number row, and its default layout does not
 * match the 480 px player pages.  These two widgets keep the input surface
 * small and themed: a calculator-style number pad for exact PEQ values and a
 * QWERTY pad with a number row for profile names.
 *
 * Both are bottom sheets with their own shade.  The page owns the widget and
 * decides back-key priority; a widget is opened/closed, never recreated.
 */
#ifndef PLAYER_UI_INPUT_H
#define PLAYER_UI_INPUT_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"

#include <stddef.h>

typedef struct UiNumPad UiNumPad;
typedef struct UiTextPad UiTextPad;

typedef struct {
    const char *title;      /* "第 3 段 · 频率" */
    const char *unit;       /* "Hz", "dB", "" */
    double min, max;
    int decimals;           /* 0..3 */
    int allow_sign;         /* show +/- */
    double value;
    void (*on_confirm)(void *ctx, double value);
    void *ctx;
} UiNumPadConfig;

/* Creates the sheet hidden under `parent` (the page body, not the screen). */
UiNumPad *ui_numpad_create(lv_obj_t *parent, const UiFonts *fonts);
void ui_numpad_destroy(UiNumPad *pad);
void ui_numpad_open(UiNumPad *pad, const UiNumPadConfig *cfg);
void ui_numpad_close(UiNumPad *pad);
int ui_numpad_is_open(const UiNumPad *pad);

typedef struct {
    const char *title;        /* "保存配置" */
    const char *placeholder;  /* shown while empty */
    const char *initial;      /* prefilled text, may be NULL */
    const char *hint;         /* custom hint line, NULL for default */
    const char *confirm_label;/* confirm button text, NULL for "保存" */
    int max_len;              /* hard byte limit, clamped to 64 */
    int password_mode;        /* 1: mask input with show/hide toggle */
    int no_trim;              /* 1: keep leading/trailing spaces */
    /* Optional extra validation (duplicate name, ...).  Return 0 to accept;
     * otherwise write a message to err and the sheet stays open. */
    int (*validate)(void *ctx, const char *text, char *err, size_t errn);
    /* Return 0 on success (the sheet closes), -1 with err filled to keep it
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
