/* page_quick.c - see page_quick.h. */
#include "frontends/lvgl/page/quick.h"
#include "frontends/lvgl/ui/gpu_home.h"
#include "shared/i18n.h"
#include "frontends/lvgl/ui/assets/airplay_icon.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>

/* Pull snap points come from ui/ui_theme.h: the menu travels between them
 * and page/pull.c uses the same macros. */

#define TILE_COUNT QUICK_TILE_SLOTS
#define QUICK_SUB_LEN 128

struct QuickMenu {
    lv_obj_t *layer;
    lv_obj_t *header;
    lv_obj_t *grip[2];
    lv_obj_t *label;
    lv_obj_t *tiles;
    lv_obj_t *tile[TILE_COUNT];
    lv_obj_t *tile_icon[TILE_COUNT];
    lv_obj_t *tile_label[TILE_COUNT];
    lv_obj_t *tile_sub[TILE_COUNT];
    /* Last status line requested per tile.  LV_LABEL_LONG_DOT rewrites the
     * label's own text in place ("On · Not conne..."), so comparing against
     * lv_label_get_text() never matches a shortened line. */
    char tile_sub_text[TILE_COUNT][QUICK_SUB_LEN];

    HomeTiles layout;
    int more;               /* the hidden tiles are on screen */
    int scroll_active;

    const UiFonts *fonts;
    QuickMenuHooks hooks;
};

static const UiStrId TILE_NAME_IDS[TILE_COUNT] = {
    STR_HOME_TILE_PLAYLIST, STR_PAGE_LIBRARY, STR_HOME_TILE_FILES,
    STR_HOME_TILE_BT, STR_HOME_TILE_VIS, STR_HOME_TILE_SETTINGS,
    STR_HOME_TILE_USBDAC, STR_HOME_TILE_BTSINK, STR_POWER_TITLE,
    STR_HOME_TILE_EQ, STR_HOME_TILE_AIRPLAY, STR_HOME_TILE_SYNC,
    STR_HOME_TILE_BACK, STR_SET_STOR_UMS, STR_HOME_TILE_MORE, STR_HOME_MAIN_MENU
};
static const UiStrId TILE_SUB_IDS[TILE_COUNT] = {
    STR_EMPTY, STR_HOME_ZERO_TRACKS, STR_EMPTY, STR_DISCONNECTED, STR_EMPTY,
    STR_EMPTY, STR_HOME_NOT_ENABLED, STR_HOME_STATUS_OFF, STR_EMPTY,
    STR_EMPTY, STR_HOME_STATUS_OFF, STR_HOME_STATUS_OFF,
    STR_HOME_NOTHING_PLAYING, STR_HOME_STATUS_OFF, STR_EMPTY, STR_EMPTY
};
static const char *const TILE_SYMBOLS[TILE_COUNT] = {
    LV_SYMBOL_LIST, LV_SYMBOL_AUDIO, LV_SYMBOL_DIRECTORY,
    LV_SYMBOL_BLUETOOTH, LV_SYMBOL_VIDEO, LV_SYMBOL_SETTINGS,
    LV_SYMBOL_USB, LV_SYMBOL_BLUETOOTH, LV_SYMBOL_POWER, LV_SYMBOL_VOLUME_MID,
    UI_ICON_AIRPLAY, LV_SYMBOL_REFRESH, LV_SYMBOL_LEFT,
    LV_SYMBOL_DRIVE, LV_SYMBOL_BARS, LV_SYMBOL_LEFT
};

static void tile_cb(lv_event_t *e) {
    QuickMenu *m = (QuickMenu *)lv_event_get_user_data(e);
    if (!m) return;
    int idx = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_target(e));
    if (m->hooks.on_tile) m->hooks.on_tile(m->hooks.ctx, idx);
}

static void make_grip(lv_obj_t *parent) {
    lv_obj_t *g = ui_obj_new(parent, 0, 0, 30, 9);
    lv_obj_set_flex_flow(g, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(g, 3, 0);
    for (int i = 0; i < 3; i++) {
        lv_obj_t *ln = ui_obj_new(g, 0, i * 4, 30, 1);
        lv_obj_set_style_bg_color(ln, C_DIVIDER, 0);
        lv_obj_set_style_bg_opa(ln, LV_OPA_COVER, 0);
    }
}

static void make_tile(QuickMenu *m, int idx) {
    lv_obj_t *tile = ui_obj_new(m->tiles, 0, 0, 211, 104);
    m->tile[idx] = tile;
    lv_obj_add_flag(tile, LV_OBJ_FLAG_CLICKABLE);
    /* Do not mark tiles as interactive: a press-and-drag on a tile must move
     * the main menu. A tap still produces CLICKED; after a drag the callback is
     * suppressed by ui.c. */
    lv_obj_set_style_border_width(tile, 1, 0);
    lv_obj_set_style_border_color(tile, C_LINE, 0);
    lv_obj_set_style_border_opa(tile, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(tile, 3, 0);
    ui_style_pressed(tile, C_HOVER);
    lv_obj_set_user_data(tile, (void *)(intptr_t)idx);
    lv_obj_add_event_cb(tile, tile_cb, LV_EVENT_CLICKED, m);
    if (m->hooks.on_tile_press)
        lv_obj_add_event_cb(tile, m->hooks.on_tile_press, LV_EVENT_PRESSED,
                            m->hooks.tile_press_ctx);

    if (strcmp(TILE_SYMBOLS[idx], UI_ICON_AIRPLAY) == 0) {
        m->tile_icon[idx] = ui_airplay_icon_new(tile, 24, C_DIM, 16, 0);
    } else {
        m->tile_icon[idx] = ui_label_new_overflow(tile, TILE_SYMBOLS[idx],
                                                  m->fonts->icon_lg, C_DIM, 16, 0);
    }
    lv_obj_align(m->tile_icon[idx], LV_ALIGN_LEFT_MID, 16, 0);

    const char *sub = TR(TILE_SUB_IDS[idx]);
    int has_sub = (sub && sub[0]);
    m->tile_label[idx] = ui_label_new_overflow(tile, TR(TILE_NAME_IDS[idx]),
                                               m->fonts->text_md, C_TEXT_STRONG,
                                               56, has_sub ? 22 : 36);
    ui_label_dot_overflow(m->tile_label[idx], 135, 32, LV_TEXT_ALIGN_LEFT);
    m->tile_sub[idx] = ui_label_new_overflow(tile, has_sub ? sub : "",
                                             m->fonts->text_xs, C_DIM, 56, 56);
    ui_label_dot_overflow(m->tile_sub[idx], 135, 25, LV_TEXT_ALIGN_LEFT);
    if (!has_sub) ui_set_hidden(m->tile_sub[idx], 1);

    lv_obj_t *arrow = ui_label_new_overflow(tile, LV_SYMBOL_RIGHT,
                                            m->fonts->icon_xs, C_CHEVRON, 0, 0);
    lv_obj_align(arrow, LV_ALIGN_TOP_RIGHT, -12, 12);
}

/* Put the tiles of the current grid in their places and hide the others. */
static void place_tiles(QuickMenu *m) {
    unsigned char ids[QUICK_TILE_SLOTS];
    int n = m->more ? home_tiles_more(&m->layout, ids) : 0;
    if (!n) {
        m->more = 0;
        n = home_tiles_main(&m->layout, ids);
    }
    unsigned shown = 0;
    for (int place = 0; place < n; place++) {
        lv_obj_set_pos(m->tile[ids[place]], (place & 1) ? 221 : 0,
                       (place >> 1) * 114);
        shown |= 1u << ids[place];
    }
    for (int i = 0; i < TILE_COUNT; i++)
        ui_set_hidden(m->tile[i], !(shown & (1u << i)));
    ui_label_set_if_changed(m->label, TR(m->more ? STR_HOME_TILE_MORE
                                                 : STR_HOME_MAIN_MENU));
    lv_obj_scroll_to_y(m->tiles, 0, LV_ANIM_OFF);
    gpu_home_mark_dirty(GPU_HOME_DIRTY_QUICK);
}

void quick_menu_set_layout(QuickMenu *m, const HomeTiles *layout) {
    if (!m || !layout || home_tiles_equal(&m->layout, layout)) return;
    m->layout = *layout;
    place_tiles(m);
}

void quick_menu_show_more(QuickMenu *m, int on) {
    if (!m || m->more == (on ? 1 : 0)) return;
    m->more = on ? 1 : 0;
    place_tiles(m);
}

QuickMenu *quick_menu_create(lv_obj_t *parent, const UiFonts *fonts,
                             const QuickMenuHooks *hooks) {
    if (!parent || !fonts) return NULL;
    QuickMenu *m = calloc(1, sizeof(*m));
    if (!m) return NULL;
    m->fonts = fonts;
    if (hooks) m->hooks = *hooks;

    lv_obj_t *layer = ui_obj_new(parent, 24, UI_QUICK_TOP_COMPACT, 432, UI_QUICK_H_COMPACT);
    /* Opaque backdrop above the player: while the menu travels up during the
     * mini gesture it must occlude player titles instead of blending. */
    lv_obj_set_style_bg_color(layer, C_BG, 0);
    lv_obj_set_style_bg_opa(layer, LV_OPA_COVER, 0);
    m->layer = layer;

    lv_obj_t *head = ui_obj_new(layer, 0, 0, 432, 24);
    m->header = head;
    lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(head, 12, 0);
    make_grip(head);
    m->label = ui_label_new_overflow(head, TR(STR_HOME_MAIN_MENU), fonts->text_xs, C_DIM, 0, 0);
    make_grip(head);

    m->tiles = ui_obj_new(layer, 0, 36, 432, UI_QUICK_H_COMPACT - 36);
    lv_obj_add_flag(m->tiles, LV_OBJ_FLAG_CLICKABLE);
    /* Keep scroll_elastic enabled for bottom overscroll bounce; page/pull.c
     * clamps top overscroll (scroll_y < 0) in LV_EVENT_SCROLL so the top edge
     * hands off cleanly to the 3-stage pull sheet instead. */
    lv_obj_set_scroll_elastic(m->tiles, true);
    lv_obj_set_scroll_dir(m->tiles, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(m->tiles, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_pad_bottom(m->tiles, 16, 0);
    for (int i = 0; i < TILE_COUNT; i++) make_tile(m, i);
    home_tiles_default(&m->layout);
    place_tiles(m);
    return m;
}

void quick_menu_set_scrollable(QuickMenu *m, int on) {
    if (!m || on == m->scroll_active) return;
    m->scroll_active = on ? 1 : 0;
    if (on) {
        lv_obj_add_flag(m->tiles, LV_OBJ_FLAG_SCROLLABLE);
        ui_mark_interactive(m->tiles);
    } else {
        lv_obj_stop_scroll_anim(m->tiles);
        lv_obj_clear_flag(m->tiles, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_clear_flag(m->tiles, LV_OBJ_FLAG_USER_1);
    }
}

void quick_menu_set_pull(QuickMenu *m, double pull, int moving) {
    if (!m) return;
    double e = pull > 0 ? pull : 0;
    double mi = pull < 0 ? -pull : 0;
    double ease = pow(e, 1.5);

    int quick_top = pull < 0
                    ? UI_QUICK_TOP_COMPACT - (int)((double)(UI_QUICK_TOP_COMPACT - UI_QUICK_TOP_MINI) * mi)
                    : UI_QUICK_TOP_COMPACT + (int)((double)(UI_QUICK_TOP_EXPANDED - UI_QUICK_TOP_COMPACT) * ease);
    lv_obj_set_pos(m->layer, 24, quick_top);

    /* In mini the menu owns every pixel below its header; only there may it
     * scroll. Compact/expanded keep the derived viewport and use card drag for
     * state changes. */
    int quick_h = UI_QUICK_H_COMPACT;
    if (pull < 0) {
        quick_h += (int)((UI_QUICK_H_MINI - UI_QUICK_H_COMPACT) * mi);
    }
    if (quick_h < UI_QUICK_H_COMPACT) quick_h = UI_QUICK_H_COMPACT;
    lv_obj_set_height(m->layer, quick_h);
    int tiles_h = quick_h - 36;
    lv_obj_set_height(m->tiles, tiles_h);

    /* Only enable list scrolling once settled in mini. Keeping it off during
     * drags and snap animations prevents LVGL's scroll handler from fighting
     * the pull gesture or toggling mid-snap. */
    int want_scroll = mi >= 0.995 && !moving;
    quick_menu_set_scrollable(m, want_scroll);

    /* Reset scroll position only after settling out of mini so dragging the
     * header (or cancelling back into mini) never snaps the rows on frame 1. */
    if (!moving && mi < 0.5 && !lv_obj_is_scrolling(m->tiles) &&
        lv_obj_get_scroll_y(m->tiles) != 0) {
        lv_obj_scroll_to_y(m->tiles, 0, LV_ANIM_OFF);
    }

    double tiles_opa = 1.0 - (e > 0.30 ? (e - 0.30) * 2.2 : 0);
    if (tiles_opa < 0) tiles_opa = 0;
    ui_set_layered_opa(m->tiles, (lv_opa_t)(tiles_opa * 255));
    lv_obj_set_pos(m->tiles, 0, 36 + (int)(40.0 * e));
    ui_set_hidden(m->tiles, tiles_opa < 0.01);
    /* Folding the menu away also leaves the More grid. */
    if (tiles_opa < 0.01) quick_menu_show_more(m, 0);
}

lv_obj_t *quick_menu_layer(QuickMenu *m) {
    return m ? m->layer : NULL;
}

lv_obj_t *quick_menu_tiles(QuickMenu *m) {
    return m ? m->tiles : NULL;
}

void quick_menu_set_track_count(QuickMenu *m, int count) {
    if (!m || !m->tile_sub[1]) return;
    lv_label_set_text_fmt(m->tile_sub[1], TR(STR_HOME_TRACK_COUNT_FMT), count);
    lv_obj_set_y(m->tile_label[1], 22);
    ui_set_hidden(m->tile_sub[1], 0);
}

void quick_menu_set_tile_sub(QuickMenu *m, int index, const char *text) {
    if (!m || index < 0 || index >= TILE_COUNT || !m->tile_sub[index]) return;
    const char *val = text ? text : "";
    int has_sub = val[0] != 0;
    char *last = m->tile_sub_text[index];
    /* The status tick runs every second and lv_label_set_text() invalidates
     * even for identical text, which would wake the settled GPU home page. */
    if (strncmp(last, val, QUICK_SUB_LEN - 1) != 0) {
        snprintf(last, QUICK_SUB_LEN, "%s", val);
        lv_label_set_text(m->tile_sub[index], val);
    }
    if (m->tile_label[index])
        lv_obj_set_y(m->tile_label[index], has_sub ? 22 : 36);
    ui_set_hidden(m->tile_sub[index], !has_sub);
}

const char *quick_menu_tile_name(int index) {
    if (index < 0 || index >= TILE_COUNT) return "";
    return TR(TILE_NAME_IDS[index]);
}

const char *quick_menu_tile_symbol(int index) {
    if (index < 0 || index >= TILE_COUNT) return "";
    return TILE_SYMBOLS[index];
}

lv_obj_t *quick_menu_header(QuickMenu *m) { return m ? m->header : NULL; }

int quick_menu_tile_count(const QuickMenu *m) { (void)m; return TILE_COUNT; }

lv_obj_t *quick_menu_tile(QuickMenu *m, int index) {
    if (!m || index < 0 || index >= TILE_COUNT) return NULL;
    return m->tile[index];
}

void quick_menu_destroy(QuickMenu *m) {
    if (!m) return;
    /* Widgets are children of the content layer, which ui.c deletes. */
    free(m);
}
