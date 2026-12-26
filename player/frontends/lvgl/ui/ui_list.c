/* ui_list.c - see ui_list.h. */
#include "frontends/lvgl/ui/ui_list.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#include <string.h>

void ui_list_create(UiList *l, lv_obj_t *host, const UiListParams *params) {
    if (!l || !host || !params) return;
    memset(l, 0, sizeof(*l));
    l->host = host;
    l->p = *params;
    l->row_h = params->row_h;
    l->list_top = params->list_top;
    l->pool_size = params->pool_size > 0 ? params->pool_size : UI_LIST_POOL_MAX;
    if (l->pool_size > UI_LIST_POOL_MAX) l->pool_size = UI_LIST_POOL_MAX;

    l->section = ui_label_new(host, "", params->fonts->text_sm, C_DIM, 24, 12);
    lv_obj_set_width(l->section, 432);
    l->empty = ui_label_new(host, "", params->fonts->text_base, C_DIM, 0, 320);
    lv_obj_set_width(l->empty, UI_SCREEN_W);
    lv_obj_set_style_text_align(l->empty, LV_TEXT_ALIGN_CENTER, 0);

    /* Gives the scroll area its content height without laying out every row. */
    l->spacer = ui_obj_new(host, 0, 0, 1, 1);
    lv_obj_add_flag(l->spacer, LV_OBJ_FLAG_IGNORE_LAYOUT);

    for (int i = 0; i < l->pool_size; i++) {
        lv_obj_t *row = ui_obj_new(host, 0, 0, UI_SCREEN_W, l->row_h);
        lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
        ui_mark_interactive(row);
        ui_style_pressed(row, C_HOVER);
        if (l->p.row_cb)
            lv_obj_add_event_cb(row, l->p.row_cb, LV_EVENT_CLICKED, l->p.row_ctx);
        if (l->p.row_long_cb)
            lv_obj_add_event_cb(row, l->p.row_long_cb, LV_EVENT_LONG_PRESSED,
                                l->p.row_ctx);
        l->rows[i] = row;
        if (l->p.build_row) l->p.build_row(l, i, row);
    }
    ui_list_set_section(l, "");
    ui_list_set_empty(l, "");
}

void ui_list_set_section(UiList *l, const char *text) {
    if (!l || !l->section) return;
    ui_label_set_if_changed(l->section, text ? text : "");
}

void ui_list_set_empty(UiList *l, const char *text) {
    if (!l || !l->empty) return;
    ui_label_set_if_changed(l->empty, text ? text : "");
}

lv_obj_t *ui_list_row(const UiList *l, int slot) {
    if (!l || slot < 0 || slot >= l->pool_size) return NULL;
    return l->rows[slot];
}

void ui_list_invalidate(UiList *l) {
    if (!l) return;
    l->first = -1;
    l->last_count = -1;
}

void ui_list_refresh(UiList *l, int count) {
    if (!l || !l->host) return;
    if (count < 0) count = 0;

    int total = count > 0 ? l->list_top + count * l->row_h : 1;
    if (lv_obj_get_height(l->spacer) != ui_sz(total))
        lv_obj_set_height(l->spacer, total);

    ui_set_hidden(l->section, lv_obj_get_child_count(l->section) == 0 ||
                               lv_obj_get_style_text_opa(l->section, 0) == 0);
    int has_text = l->section && lv_label_get_text(l->section) &&
                   lv_label_get_text(l->section)[0] != 0;
    ui_set_hidden(l->section, !has_text);
    const char *etext = l->empty ? lv_label_get_text(l->empty) : NULL;
    ui_set_hidden(l->empty, count != 0 || !etext || etext[0] == 0);

    int scroll_y = (int)lv_obj_get_scroll_y(l->host);
    if (scroll_y < 0) scroll_y = 0;
    /* LVGL reports physical pixels; list_top/row_h are design units.  At 2x
     * the old code computed row 23 for a scroll that should show row 11. */
    scroll_y = ui_un(scroll_y);
    int first = 0;
    if (scroll_y > l->list_top) first = (scroll_y - l->list_top) / l->row_h;
    int max_first = count > l->pool_size ? count - l->pool_size : 0;
    if (first > max_first) first = max_first;
    if (first < 0) first = 0;

    /* Kinetic scrolling fires LV_EVENT_SCROLL every frame.  Rebinding the pool
     * per frame made a 16 ms budget impossible even though nothing changed
     * until the first visible row crossed a boundary. */
    if (first == l->first && count == l->last_count) return;
    l->first = first;
    l->last_count = count;

    for (int k = 0; k < l->pool_size; k++) {
        lv_obj_t *row = l->rows[k];
        int j = first + k;
        if (j >= count) {
            ui_set_hidden(row, 1);
            continue;
        }
        ui_set_hidden(row, 0);
        lv_obj_set_y(row, l->list_top + j * l->row_h);
        lv_obj_set_user_data(row, (void *)(intptr_t)j);
        if (l->p.bind_row) l->p.bind_row(l, k, j);
    }
    if (l->p.on_bound) l->p.on_bound(l, first, count);
}
