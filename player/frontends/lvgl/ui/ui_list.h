/* ui_list.h - a windowed row list over a fixed pool of widgets.
 *
 * The browser and the queue draw "N rows in a taller scroll area" by keeping
 * about a dozen row widgets and rebinding them as the user scrolls.  The
 * arithmetic (ui_rowmap.h) and the "nothing changed, do not rebind" check that
 * keeps kinetic scrolling inside the frame budget live here.
 *
 * Rows can have different heights, and the heading of a group can stay at the
 * top of the view: one more row widget, slot `pool_size`, shows it.
 *
 * The pool owns the rows, the spacer and the empty hint; the owner supplies
 * callbacks that fill a row and keeps whatever per-row pointers it needs.
 */
#ifndef PLAYER_UI_LIST_H
#define PLAYER_UI_LIST_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"
#include "frontends/lvgl/ui/ui_rowmap.h"

#define UI_LIST_POOL_MAX 16

typedef struct UiList UiList;

typedef struct {
    int row_h;           /* height of one row, unless row_height is given */
    int pool_size;       /* rows to keep; 0 = UI_LIST_POOL_MAX */
    int pinned;          /* the lists can have headings */
    const UiFonts *fonts;
    lv_event_cb_t row_cb;
    lv_event_cb_t row_long_cb;
    void *row_ctx;

    /* Build the widgets of row `slot` once, as children of `row`. */
    void (*build_row)(UiList *l, int slot, lv_obj_t *row);
    /* Fill row `slot` from item `index`. */
    void (*bind_row)(UiList *l, int slot, int index);
    int (*row_height)(UiList *l, int index);
} UiListParams;

struct UiList {
    lv_obj_t *host;
    lv_obj_t *empty;
    lv_obj_t *spacer;
    lv_obj_t *rows[UI_LIST_POOL_MAX + 1];   /* the last one is pinned */
    int pool_size;
    int list_top;        /* y of the first row inside the scroll area */
    UiRowMap map;
    int first;
    int last_count;
    int head;            /* row shown by the pinned widget, -1 = none */
    UiListParams p;
};

/* Builds the pool inside `host` (the scrolling container). */
void ui_list_create(UiList *l, lv_obj_t *host, const UiListParams *params);

/* Where the rows start, and their places.  The arrays of `map` are borrowed
 * until the next call; NULL: rows of row_h without headings. */
void ui_list_set_rows(UiList *l, int list_top, const UiRowMap *map);

/* The "nothing here" hint. */
void ui_list_set_empty(UiList *l, const char *text);

/* Rebinds the visible window for `count` items (with positions: their count). */
void ui_list_refresh(UiList *l, int count);

/* Forces the next refresh to rebind even if the window did not move (the
 * contents changed, not the scroll position). */
void ui_list_invalidate(UiList *l);

/* The row under a finger, or -1. */
int ui_list_pressed(const UiList *l);

#endif /* PLAYER_UI_LIST_H */
