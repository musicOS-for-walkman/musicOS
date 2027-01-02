/* ui_list.c - see ui_list.h. */
#include "frontends/lvgl/ui/ui_list.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#include <string.h>

static lv_obj_t *row_new(UiList *l, int slot) {
    lv_obj_t *row = ui_obj_new(l->host, 0, 0, UI_SCREEN_W, l->p.row_h);
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(row);
    ui_style_pressed(row, C_HOVER);
    if (l->p.row_cb)
        lv_obj_add_event_cb(row, l->p.row_cb, LV_EVENT_CLICKED, l->p.row_ctx);
    if (l->p.row_long_cb)
        lv_obj_add_event_cb(row, l->p.row_long_cb, LV_EVENT_LONG_PRESSED,
                            l->p.row_ctx);
    l->rows[slot] = row;
    if (l->p.build_row) l->p.build_row(l, slot, row);
    return row;
}

void ui_list_create(UiList *l, lv_obj_t *host, const UiListParams *params) {
    if (!l || !host || !params) return;
    memset(l, 0, sizeof(*l));
    l->host = host;
    l->p = *params;
    l->head = -1;
    l->pool_size = params->pool_size > 0 ? params->pool_size : UI_LIST_POOL_MAX;
    if (l->pool_size > UI_LIST_POOL_MAX) l->pool_size = UI_LIST_POOL_MAX;

    l->empty = ui_label_new(host, "", params->fonts->text_base, C_DIM, 0, 320);
    lv_obj_set_width(l->empty, UI_SCREEN_W);
    lv_obj_set_style_text_align(l->empty, LV_TEXT_ALIGN_CENTER, 0);

    /* Gives the scroll area its content height without laying out every row. */
    l->spacer = ui_obj_new(host, 0, 0, 1, 1);
    lv_obj_add_flag(l->spacer, LV_OBJ_FLAG_IGNORE_LAYOUT);

    for (int i = 0; i < l->pool_size; i++) row_new(l, i);
    if (params->pinned) {
        /* Above the others, and fixed in the view. */
        lv_obj_t *pin = row_new(l, l->pool_size);
        lv_obj_add_flag(pin, LV_OBJ_FLAG_FLOATING);
        lv_obj_set_style_bg_color(pin, C_BG, 0);
        lv_obj_set_style_bg_opa(pin, LV_OPA_COVER, 0);
        ui_set_hidden(pin, 1);
    }
    ui_list_set_rows(l, 0, NULL);
    ui_list_set_empty(l, "");
}

void ui_list_set_rows(UiList *l, int list_top, const UiRowMap *map) {
    l->list_top = list_top;
    l->map = map ? *map : (UiRowMap){ .row_h = l->p.row_h };
    ui_list_invalidate(l);
}

void ui_list_set_empty(UiList *l, const char *text) {
    if (!l || !l->empty) return;
    ui_label_set_if_changed(l->empty, text ? text : "");
}

void ui_list_invalidate(UiList *l) {
    if (!l) return;
    l->first = -1;
    l->last_count = -1;
    l->head = -1;
}

int ui_list_pressed(const UiList *l) {
    for (int i = 0; l && i <= l->pool_size; i++) {
        lv_obj_t *row = i <= UI_LIST_POOL_MAX ? l->rows[i] : NULL;
        if (row && !lv_obj_has_flag(row, LV_OBJ_FLAG_HIDDEN) &&
            lv_obj_has_state(row, LV_STATE_PRESSED))
            return i < l->pool_size ? l->first + i : l->head;
    }
    return -1;
}

static int height_of(UiList *l, int index) {
    return l->p.row_height ? l->p.row_height(l, index) : l->p.row_h;
}

static void bind(UiList *l, int slot, int index) {
    lv_obj_t *row = l->rows[slot];
    int h = height_of(l, index);
    /* Most rows keep their height; setting it again costs a layout. */
    if (lv_obj_get_style_height(row, LV_PART_MAIN) != ui_sz(h))
        lv_obj_set_height(row, h);
    lv_obj_set_user_data(row, (void *)(intptr_t)index);
    if (l->p.bind_row) l->p.bind_row(l, slot, index);
}

/* The heading of the group at the top of the view. */
static void refresh_pinned(UiList *l, int y) {
    lv_obj_t *pin = l->rows[l->pool_size];
    int head = y < 0 ? -1 : ui_rowmap_head(&l->map, y);
    ui_set_hidden(pin, head < 0);
    if (head >= 0) {
        if (head != l->head) bind(l, l->pool_size, head);
        int py = ui_rowmap_head_y(&l->map, y, height_of(l, head));
        if (lv_obj_get_style_y(pin, LV_PART_MAIN) != ui_sz(py))
            lv_obj_set_y(pin, py);
    }
    l->head = head;
}

void ui_list_refresh(UiList *l, int count) {
    if (!l || !l->host) return;
    if (!l->map.y) l->map.count = count > 0 ? count : 0;
    count = l->map.count;

    int total = count > 0 ? l->list_top + ui_rowmap_y(&l->map, count) : 1;
    if (lv_obj_get_height(l->spacer) != ui_sz(total))
        lv_obj_set_height(l->spacer, total);

    const char *etext = l->empty ? lv_label_get_text(l->empty) : NULL;
    ui_set_hidden(l->empty, count != 0 || !etext || etext[0] == 0);

    /* LVGL reports physical pixels; the rows are in design units.  At 2x
     * the old code computed row 23 for a scroll that should show row 11. */
    int y = ui_un((int)lv_obj_get_scroll_y(l->host)) - l->list_top;
    if (l->p.pinned) refresh_pinned(l, y);
    int first = count > 0 ? ui_rowmap_at(&l->map, y) : 0;
    int max_first = count > l->pool_size ? count - l->pool_size : 0;
    if (first > max_first) first = max_first;

    /* Kinetic scrolling fires LV_EVENT_SCROLL every frame.  Rebinding the pool
     * per frame made a 16 ms budget impossible even though nothing changed
     * until the first visible row crossed a boundary. */
    if (first == l->first && count == l->last_count) return;
    l->first = first;
    l->last_count = count;

    for (int k = 0; k < l->pool_size; k++) {
        int j = first + k;
        ui_set_hidden(l->rows[k], j >= count);
        if (j >= count) continue;
        lv_obj_set_y(l->rows[k], l->list_top + ui_rowmap_y(&l->map, j));
        bind(l, k, j);
    }
}
