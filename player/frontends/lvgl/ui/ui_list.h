/* ui_list.h - a windowed row list over a fixed pool of widgets.
 *
 * The browser, the queue list and the settings pages all draw "N rows in a
 * taller scroll area" by keeping ~12-14 row widgets and rebinding them as the
 * user scrolls.  Each had its own copy of the same arithmetic: spacer height,
 * first visible row, and the "nothing changed, do not rebind" check that keeps
 * kinetic scrolling inside the frame budget.
 *
 * The pool owns the container, spacer, section label and empty hint; the owner
 * supplies one callback that fills a row and keeps whatever per-row pointers it
 * needs.
 */
#ifndef PLAYER_UI_LIST_H
#define PLAYER_UI_LIST_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"

#define UI_LIST_POOL_MAX 16

typedef struct UiList UiList;

typedef struct {
    int row_h;           /* height of one row */
    int list_top;        /* y of the first row inside the scroll area */
    int pool_size;       /* rows to keep; 0 = UI_LIST_POOL_MAX */
    const UiFonts *fonts;
    lv_event_cb_t row_cb;
    lv_event_cb_t row_long_cb;
    void *row_ctx;

    /* Build the widgets of row `slot` once, as children of `row`. */
    void (*build_row)(UiList *l, int slot, lv_obj_t *row);
    /* Fill row `slot` from item `index` and position it. */
    void (*bind_row)(UiList *l, int slot, int index);
    /* The item list changed shape; called once after the window moved. */
    void (*on_bound)(UiList *l, int first, int count);
} UiListParams;

struct UiList {
    lv_obj_t *host;
    lv_obj_t *section;
    lv_obj_t *empty;
    lv_obj_t *spacer;
    lv_obj_t *rows[UI_LIST_POOL_MAX];
    int pool_size;
    int row_h;
    int list_top;
    int first;
    int last_count;
    UiListParams p;
};

/* Builds the pool inside `host` (the scrolling container). */
void ui_list_create(UiList *l, lv_obj_t *host, const UiListParams *params);

/* Section heading and the "nothing here" hint. */
void ui_list_set_section(UiList *l, const char *text);
void ui_list_set_empty(UiList *l, const char *text);

/* Rebinds the visible window for `count` items. */
void ui_list_refresh(UiList *l, int count);

/* Forces the next refresh to rebind even if the window did not move (the
 * contents changed, not the scroll position). */
void ui_list_invalidate(UiList *l);

/* Row widget of a slot, for owners that need to add their own children. */
lv_obj_t *ui_list_row(const UiList *l, int slot);

#endif /* PLAYER_UI_LIST_H */
