/* settings/page_home_tiles.c - Settings > Display > Main Menu Tiles.
 *
 * One row per tile, in menu order: a handle to drag it to another place and a
 * switch to show or hide it.  The rows are built once and only move, so a drag
 * never rebuilds the page.  The menu follows every change (home_tiles.h has
 * the rules for hidden tiles); a drag is saved when the finger lifts.
 */
#include "frontends/lvgl/settings/internal.h"
#include "frontends/lvgl/page/quick.h"
#include "frontends/lvgl/ui/assets/airplay_icon.h"

#include <string.h>

#define TOP_Y     0
#define ROW_H     UI_ROW_M
#define HANDLE_W  72
#define EDGE      64   /* dragging this close to the edge scrolls the list */
#define EDGE_STEP 8

int home_tiles_add_row(SettingsUI *s, int y) {
    HomeTiles tiles;
    home_tiles_default(&tiles);
    if (s->hooks.get_home_tiles) s->hooks.get_home_tiles(s->hooks.ctx, &tiles);
    int hidden = home_tiles_hidden_count(&tiles);
    char value[32] = "";
    if (hidden)
        lv_snprintf(value, sizeof(value), TR(STR_SET_TILES_HIDDEN_FMT), hidden);
    SettingsRow r = add_row(s, &y, NULL, TR(STR_SET_PAGE_HOME_TILES),
                            NULL, value, 1, nav_row_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_HOME_TILES);
    return y;
}

static void save(SettingsUI *s) {
    if (!s->hooks.set_home_tiles ||
        s->hooks.set_home_tiles(s->hooks.ctx, &s->pg.home_tiles.tiles) != 0)
        show_toast(s, TR(STR_SET_TILES_SAVE_ERR));
}

/* Every row at its place, except the one under the finger. */
static void place_rows(SettingsUI *s) {
    SettingsHomeTilesRefs *p = &s->pg.home_tiles;
    for (int i = 0; i < HOME_TILE_COUNT; i++) {
        int id = p->tiles.order[i];
        if (p->dragging && id == p->drag_id) continue;
        lv_obj_set_y(p->row[id], TOP_Y + i * ROW_H);
    }
}

static int place_of(const HomeTiles *t, int id) {
    for (int i = 0; i < HOME_TILE_COUNT; i++)
        if (t->order[i] == id) return i;
    return 0;
}

/* Finger position in design units, from the top of the visible list. */
static int finger_y(SettingsUI *s, lv_event_t *e) {
    lv_point_t pt = {0, 0};
    lv_area_t host;
    lv_indev_t *indev = lv_event_get_indev(e);
    if (indev) lv_indev_get_point(indev, &pt);
    lv_obj_get_coords(s->host, &host);
    return ui_un(pt.y - host.y1);
}

static void drag_to(SettingsUI *s, int y) {
    SettingsHomeTilesRefs *p = &s->pg.home_tiles;
    int last = (HOME_TILE_COUNT - 1) * ROW_H;
    int dir = y < EDGE ? -1 : y > UI_BODY_H - EDGE ? 1 : 0;
    int scroll = ui_un(lv_obj_get_scroll_y(s->host));
    int max = TOP_Y + last + ROW_H - UI_BODY_H;   /* the last tile row */
    if ((dir < 0 && scroll > 0) || (dir > 0 && scroll < max)) {
        scroll += dir * EDGE_STEP;
        scroll = scroll < 0 ? 0 : scroll;
        lv_obj_scroll_to_y(s->host, scroll, LV_ANIM_OFF);
    }
    int top = y + scroll - p->grab_dy - TOP_Y;
    top = top < 0 ? 0 : top > last ? last : top;
    lv_obj_set_y(p->row[p->drag_id], TOP_Y + top);
    int from = place_of(&p->tiles, p->drag_id);
    int to = (top + ROW_H / 2) / ROW_H;
    if (to == from) return;
    home_tiles_move(&p->tiles, from, to);
    place_rows(s);
}

static void handle_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || s->page != PAGE_HOME_TILES) return;
    SettingsHomeTilesRefs *p = &s->pg.home_tiles;
    int id = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target_obj(e));
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED) {
        if (p->dragging) return;
        p->dragging = 1;
        p->drag_id = id;
        p->grab_dy = finger_y(s, e) + ui_un(lv_obj_get_scroll_y(s->host)) -
                     (TOP_Y + place_of(&p->tiles, id) * ROW_H);
        lv_obj_move_foreground(p->row[id]);
        lv_obj_set_style_bg_color(p->row[id], C_HOVER, 0);
    } else if (!p->dragging || id != p->drag_id) {
        return;
    } else if (code == LV_EVENT_PRESSING) {
        drag_to(s, finger_y(s, e));
    } else {   /* RELEASED or PRESS_LOST */
        HomeTiles saved;
        p->dragging = 0;
        lv_obj_set_style_bg_color(p->row[id], C_BG, 0);
        place_rows(s);
        home_tiles_default(&saved);
        if (s->hooks.get_home_tiles) s->hooks.get_home_tiles(s->hooks.ctx, &saved);
        if (!home_tiles_equal(&saved, &p->tiles)) save(s);
    }
}

static void switch_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    lv_obj_t *sw = lv_event_get_target_obj(e);
    if (!s || s->page != PAGE_HOME_TILES) return;
    int id = (int)(intptr_t)lv_obj_get_user_data(sw);
    s->pg.home_tiles.tiles.hidden[id] = !lv_obj_has_state(sw, LV_STATE_CHECKED);
    save(s);
}

static void show(SettingsUI *s, const HomeTiles *tiles) {
    SettingsHomeTilesRefs *p = &s->pg.home_tiles;
    p->tiles = *tiles;
    for (int i = 0; i < HOME_TILE_COUNT; i++)
        lv_obj_set_state(p->sw[i], LV_STATE_CHECKED, !tiles->hidden[i]);
    place_rows(s);
}

/* The saved arrangement can change from outside: it arrives from the service
 * after a start, and the web page can edit it. */
void refresh_home_tiles(SettingsUI *s) {
    SettingsHomeTilesRefs *p = &s->pg.home_tiles;
    HomeTiles now;
    if (p->dragging || !s->hooks.get_home_tiles) return;
    s->hooks.get_home_tiles(s->hooks.ctx, &now);
    if (!home_tiles_equal(&now, &p->tiles)) show(s, &now);
}

static void reset_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    HomeTiles def;
    if (!s || s->page != PAGE_HOME_TILES) return;
    home_tiles_default(&def);
    show(s, &def);
    save(s);
}

static void make_handle(SettingsUI *s, lv_obj_t *row, int id) {
    lv_obj_t *h = ui_obj_new(row, 0, 0, HANDLE_W, ROW_H - 1);
    lv_obj_add_flag(h, LV_OBJ_FLAG_CLICKABLE);
    /* The finger moves the row, not the page. */
    lv_obj_remove_flag(h, LV_OBJ_FLAG_SCROLL_CHAIN);
    lv_obj_add_flag(h, LV_OBJ_FLAG_PRESS_LOCK);
    ui_mark_interactive(h);
    lv_obj_set_user_data(h, (void *)(intptr_t)id);
    lv_obj_add_event_cb(h, handle_cb, LV_EVENT_PRESSED, s);
    lv_obj_add_event_cb(h, handle_cb, LV_EVENT_PRESSING, s);
    lv_obj_add_event_cb(h, handle_cb, LV_EVENT_RELEASED, s);
    lv_obj_add_event_cb(h, handle_cb, LV_EVENT_PRESS_LOST, s);
    for (int i = 0; i < 3; i++) {
        lv_obj_t *bar = ui_obj_new(h, 24, 27 + i * 8, 24, 2);
        lv_obj_set_style_bg_color(bar, C_DIM, 0);
        lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
        lv_obj_remove_flag(bar, LV_OBJ_FLAG_CLICKABLE);
    }
}

void build_home_tiles(SettingsUI *s) {
    SettingsHomeTilesRefs *p = &s->pg.home_tiles;
    home_tiles_default(&p->tiles);
    if (s->hooks.get_home_tiles) s->hooks.get_home_tiles(s->hooks.ctx, &p->tiles);
    for (int i = 0; i < HOME_TILE_COUNT; i++) {
        int id = p->tiles.order[i];
        const char *icon = quick_menu_tile_symbol(id);
        UiRowParams rp = { .icon = icon, .title = quick_menu_tile_name(id),
                           .indent = HANDLE_W - UI_MARGIN };
        SettingsRow r = ui_row(s->host, TOP_Y + i * ROW_H, s->fonts, &rp);
        /* Opaque, so a dragged row covers the ones it passes. */
        lv_obj_set_style_bg_color(r.row, C_BG, 0);
        lv_obj_set_style_bg_opa(r.row, LV_OPA_COVER, 0);
        make_handle(s, r.row, id);
        p->row[id] = r.row;
        p->sw[id] = settings_make_switch(s, &r, !p->tiles.hidden[id], switch_cb);
        lv_obj_set_user_data(p->sw[id], (void *)(intptr_t)id);
    }
    int y = TOP_Y + HOME_TILE_COUNT * ROW_H;
    y = ui_note(s->host, y, s->fonts, TR(STR_SET_TILES_NOTE), C_DIM);
    (void)settings_page_button(s, y, TR(STR_SET_TILES_RESET), UI_BTN_TONAL,
                               reset_cb);
}
