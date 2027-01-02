/* ui_rows.h - list rows, section labels and hairlines.
 *
 * The row works out its own height (UI_ROW_M, or UI_ROW_L with a second line
 * or a progress bar) and how the title and the value share the line.  A page
 * never passes a height, so two pages cannot drift apart.
 *
 *   |24| icon 32 |20| title ......... value |12| switch / check / arrow |24|
 *                    sub line
 */
#ifndef PLAYER_UI_ROWS_H
#define PLAYER_UI_ROWS_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"

typedef struct {
    lv_obj_t *row;
    lv_obj_t *icon;
    lv_obj_t *title;
    lv_obj_t *sub;
    lv_obj_t *value;      /* any later lv_label_set_text() re-fits the title;
                             with `ticker` a ui_ticker, not a label */
    lv_obj_t *chevron;
    lv_obj_t *bar;        /* with `meter`; range 0..1000 */
    int h;
} UiRow;

typedef struct {
    const char *icon;     /* LV_SYMBOL_* or UI_ICON_*, NULL: none */
    const char *title;
    const char *sub;
    const char *value;
    int ticker;           /* the title stays whole and the value shortens, then
                             scrolls: ui_ticker_set_text(), ui_ticker_tick() */
    int indent;           /* moves the text right, for a row under another */
    int chevron;          /* opens another page */
    int meter;            /* progress bar under the title */
    int tall;             /* UI_ROW_L also without a second line */
    lv_event_cb_t cb;     /* NULL: cannot be pressed */
    void *user;
} UiRowParams;

UiRow ui_row(lv_obj_t *parent, int y, const UiFonts *fonts,
             const UiRowParams *p);

/* Keep `w` pixels free at the right edge, for a control the page adds.  This
 * and the three below are not for a `ticker` row. */
void ui_row_reserve_right(UiRow *r, int w);
/* A switch at the right edge. */
lv_obj_t *ui_row_switch(UiRow *r, int checked, lv_event_cb_t cb, void *user);
/* A small button at the right edge, for a row that is not pressed itself. */
lv_obj_t *ui_row_button(UiRow *r, const UiFonts *fonts, const char *text,
                        lv_event_cb_t cb, void *user);
/* The progress bar of a `meter` row, for work that comes and goes. */
void ui_row_show_meter(UiRow *r, int on);
/* A check at the right edge: the chosen one of a list. */
void ui_row_mark(UiRow *r);
/* Grey it out: shown, but not available now.  It can still be pressed. */
void ui_row_set_dim(UiRow *r, int dim);

#define UI_SLIDER_ROW_H 108
/* Title and value on one line, a slider below them. */
UiRow ui_slider_row(lv_obj_t *parent, int y, const UiFonts *fonts,
                    const char *title, const char *value, int indent, int min,
                    int max, int cur, lv_obj_t **slider);

/* Label and value, UI_ROW_S.  With `cb` it opens something: UI_ROW_M. */
UiRow ui_fact_row(lv_obj_t *parent, int y, const UiFonts *fonts,
                  const char *name, const char *value, lv_event_cb_t cb,
                  void *user);
/* Lets a long value take more lines; the row grows with it. */
void ui_fact_row_wrap(UiRow *r);

#define UI_SECTION_H 48
/* Returns the y below the label. */
int ui_section_label(lv_obj_t *parent, int y, const UiFonts *fonts,
                     const char *text);

/* A paragraph between the margins.  Returns the y below it, with a gap. */
int ui_note(lv_obj_t *parent, int y, const UiFonts *fonts, const char *text,
            lv_color_t color);

/* One pixel, C_LINE_SOFT. */
lv_obj_t *ui_line(lv_obj_t *parent, int x, int y, int w);

#endif /* PLAYER_UI_ROWS_H */
