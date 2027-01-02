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

#define TILE_COLS   3
#define TILE_W      ((UI_SCREEN_W - 2 * UI_MARGIN - (TILE_COLS - 1) * UI_GAP) / TILE_COLS)
#define TILE_H      142
#define TILE_PAD    16
#define TILE_ICON   32
#define TILE_TEXT_W (TILE_W - TILE_PAD - 4)
#define TILE_NAME_Y (TILE_PAD + TILE_ICON + 12)
#define TILE_SUB_Y  (TILE_NAME_Y + 29)

/* "Back to ..." across the whole width, while it is the first tile. */
#define BACK_W      (UI_SCREEN_W - 2 * UI_MARGIN)
#define BACK_H      88
#define BACK_PAD    12
#define BACK_COVER  (BACK_H - 2 * BACK_PAD)
#define BACK_TEXT_X (BACK_PAD + BACK_COVER + 16)
#define BACK_TEXT_W (BACK_W - BACK_TEXT_X - 48)

#define GRIP_W      56
#define GRIP_H      5
#define GRIP_Y      10
/* The tiles start under the grip, not under the whole handle. */
#define TILES_Y     24

struct QuickMenu {
    lv_obj_t *layer;
    lv_obj_t *header;
    lv_obj_t *grip;         /* the bar: there is more to pull */
    lv_obj_t *word;         /* "Menu", while only the handle is left */
    lv_obj_t *tiles;
    lv_obj_t *tile[TILE_COUNT];
    lv_obj_t *tile_icon[TILE_COUNT];
    lv_obj_t *tile_label[TILE_COUNT];
    lv_obj_t *tile_sub[TILE_COUNT];
    /* Last status line requested per tile.  LV_LABEL_LONG_DOT rewrites the
     * label's own text in place ("On · Not conne..."), so comparing against
     * lv_label_get_text() never matches a shortened line. */
    char tile_sub_text[TILE_COUNT][QUICK_SUB_LEN];

    /* Only the Back tile has these two. */
    lv_obj_t *back_cover;
    lv_obj_t *back_chevron;

    HomeTiles layout;
    int more;               /* the hidden tiles are on screen */
    int scroll_active;
    unsigned on;            /* tiles that are on, by bit */

    const UiFonts *fonts;
    QuickMenuHooks hooks;
};

static const UiStrId TILE_NAME_IDS[TILE_COUNT] = {
    STR_HOME_TILE_PLAYLIST, STR_PAGE_LIBRARY, STR_HOME_TILE_FILES,
    STR_HOME_TILE_BT, STR_HOME_TILE_VIS, STR_HOME_TILE_SETTINGS,
    STR_HOME_TILE_USBDAC, STR_HOME_TILE_BTSINK, STR_POWER_TITLE,
    STR_HOME_TILE_EQ, STR_HOME_TILE_AIRPLAY, STR_HOME_TILE_API_MCP,
    STR_HOME_TILE_BACK, STR_SET_STOR_UMS, STR_HOME_TILE_MORE, STR_HOME_MAIN_MENU
};
static const UiStrId TILE_SUB_IDS[TILE_COUNT] = {
    STR_EMPTY, STR_HOME_ZERO_TRACKS, STR_EMPTY, STR_HOME_STATUS_OFF, STR_EMPTY,
    STR_EMPTY, STR_HOME_NOT_ENABLED, STR_HOME_STATUS_OFF, STR_EMPTY,
    STR_EMPTY, STR_HOME_STATUS_OFF, STR_HOME_STATUS_OFF,
    STR_HOME_NOTHING_PLAYING, STR_HOME_STATUS_OFF, STR_EMPTY, STR_EMPTY
};
static const char *const TILE_SYMBOLS[TILE_COUNT] = {
    LV_SYMBOL_LIST, LV_SYMBOL_AUDIO, LV_SYMBOL_DIRECTORY,
    LV_SYMBOL_BLUETOOTH, LV_SYMBOL_VIDEO, LV_SYMBOL_SETTINGS,
    LV_SYMBOL_USB, LV_SYMBOL_BLUETOOTH, LV_SYMBOL_POWER, UI_ICON_EQUALIZER,
    UI_ICON_AIRPLAY, LV_SYMBOL_REFRESH, LV_SYMBOL_LEFT,
    LV_SYMBOL_DRIVE, LV_SYMBOL_BARS, LV_SYMBOL_LEFT
};

static void tile_cb(lv_event_t *e) {
    QuickMenu *m = (QuickMenu *)lv_event_get_user_data(e);
    if (!m) return;
    int idx = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_target(e));
    if (m->hooks.on_tile) m->hooks.on_tile(m->hooks.ctx, idx);
}

static void handle_cb(lv_event_t *e) {
    QuickMenu *m = (QuickMenu *)lv_event_get_user_data(e);
    if (m && m->hooks.on_handle) m->hooks.on_handle(m->hooks.ctx);
}

static void make_handle(QuickMenu *m) {
    /* Not interactive: a drag that starts here moves the sheet. */
    m->header = ui_obj_new(m->layer, 0, 0, UI_SCREEN_W, UI_SHEET_HANDLE_H);
    lv_obj_add_flag(m->header, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(m->header, handle_cb, LV_EVENT_CLICKED, m);

    m->grip = ui_obj_new(m->header, (UI_SCREEN_W - GRIP_W) / 2, GRIP_Y, GRIP_W, GRIP_H);
    lv_obj_set_style_radius(m->grip, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(m->grip, C_CHEVRON, 0);
    lv_obj_set_style_bg_opa(m->grip, LV_OPA_COVER, 0);

    m->word = ui_obj_new(m->header, 0, 0, UI_SCREEN_W, UI_SHEET_HANDLE_H);
    lv_obj_set_flex_flow(m->word, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(m->word, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(m->word, 8, 0);
    ui_label_new_overflow(m->word, LV_SYMBOL_UP, ui_icon(24), C_DIM, 0, 0);
    ui_label_new_overflow(m->word, TR(STR_HOME_MENU), m->fonts->text_xs, C_MUTED, 0, 0);
}

/* A name a little too long ("USB Storage" in the player's own font) is set
 * smaller before it is shortened. */
static void fit_name(QuickMenu *m, int idx) {
    const lv_font_t *try[] = { m->fonts->text_base, m->fonts->text_sm,
                               m->fonts->text_xs };
    const char *name = TR(TILE_NAME_IDS[idx]);
    for (int i = 0; i < 3; i++) {
        lv_obj_set_style_text_font(m->tile_label[idx], try[i], 0);
        if (ui_text_width(m->tile_label[idx], name) <= TILE_TEXT_W) break;
    }
}

/* The Back tile changes shape with its place; the others call this once. */
static void shape_tile(QuickMenu *m, int idx, int wide) {
    lv_obj_t *name = m->tile_label[idx], *sub = m->tile_sub[idx];
    lv_obj_set_size(m->tile[idx], wide ? BACK_W : TILE_W, wide ? BACK_H : TILE_H);
    if (wide) {
        const int dx = (BACK_COVER - TILE_ICON) / 2;
        lv_obj_set_pos(m->tile_icon[idx], BACK_PAD + dx, BACK_PAD + dx);
        lv_obj_set_style_text_font(name, m->fonts->text_xs, 0);
        lv_obj_set_pos(name, BACK_TEXT_X, 16);
        ui_label_dot_overflow(name, BACK_TEXT_W, 25, LV_TEXT_ALIGN_LEFT);
        lv_obj_set_pos(sub, BACK_TEXT_X, 41);
        ui_label_dot_overflow(sub, BACK_TEXT_W, 31, LV_TEXT_ALIGN_LEFT);
    } else {
        lv_obj_set_pos(m->tile_icon[idx], TILE_PAD, TILE_PAD);
        fit_name(m, idx);
        lv_obj_set_pos(name, TILE_PAD, TILE_NAME_Y);
        ui_label_dot_overflow(name, TILE_TEXT_W, 29, LV_TEXT_ALIGN_LEFT);
        lv_obj_set_pos(sub, TILE_PAD, TILE_SUB_Y);
        ui_label_dot_overflow(sub, TILE_TEXT_W, 25, LV_TEXT_ALIGN_LEFT);
    }
    if (idx != QUICK_TILE_BACK) return;
    lv_obj_set_style_text_color(name, wide ? C_DIM : C_TEXT, 0);
    lv_obj_set_style_text_color(sub, wide ? C_TEXT : C_DIM, 0);
    lv_obj_set_style_text_font(sub, wide ? m->fonts->text_md : m->fonts->text_xs, 0);
    const int art = wide && lv_image_get_src(m->back_cover);
    ui_set_hidden(m->back_cover, !art);
    ui_set_hidden(m->back_chevron, !wide);
    ui_set_hidden(m->tile_icon[idx], art);
}

static void make_tile(QuickMenu *m, int idx) {
    lv_obj_t *tile = ui_obj_new(m->tiles, 0, 0, TILE_W, TILE_H);
    m->tile[idx] = tile;
    lv_obj_add_flag(tile, LV_OBJ_FLAG_CLICKABLE);
    /* Do not mark tiles as interactive: a press-and-drag on a tile must move
     * the main menu. A tap still produces CLICKED; after a drag the callback is
     * suppressed by ui.c. */
    lv_obj_set_style_bg_color(tile, C_ELEV, 0);
    lv_obj_set_style_bg_opa(tile, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(tile, UI_RADIUS_M, 0);
    ui_style_pressed(tile, C_HOVER);
    lv_obj_set_user_data(tile, (void *)(intptr_t)idx);
    lv_obj_add_event_cb(tile, tile_cb, LV_EVENT_CLICKED, m);
    if (m->hooks.on_tile_press)
        lv_obj_add_event_cb(tile, m->hooks.on_tile_press, LV_EVENT_PRESSED,
                            m->hooks.tile_press_ctx);

    if (strcmp(TILE_SYMBOLS[idx], UI_ICON_AIRPLAY) == 0) {
        m->tile_icon[idx] = ui_airplay_icon_new(tile, TILE_ICON, C_MUTED, TILE_PAD, 0);
    } else {
        m->tile_icon[idx] = ui_label_new_overflow(tile, TILE_SYMBOLS[idx],
                                                  ui_icon(TILE_ICON), C_MUTED,
                                                  TILE_PAD, 0);
    }
    const char *sub = TR(TILE_SUB_IDS[idx]);
    m->tile_label[idx] = ui_label_new_overflow(tile, TR(TILE_NAME_IDS[idx]),
                                               m->fonts->text_base, C_TEXT, 0, 0);
    m->tile_sub[idx] = ui_label_new_overflow(tile, sub ? sub : "",
                                             m->fonts->text_xs, C_DIM, 0, 0);
    if (idx == QUICK_TILE_BACK) {
        m->back_cover = lv_image_create(tile);
        lv_obj_set_pos(m->back_cover, BACK_PAD, BACK_PAD);
        lv_obj_set_size(m->back_cover, BACK_COVER, BACK_COVER);
        lv_obj_set_style_radius(m->back_cover, UI_RADIUS_S, 0);
        lv_obj_set_style_clip_corner(m->back_cover, true, 0);
        lv_image_set_inner_align(m->back_cover, LV_IMAGE_ALIGN_COVER);
        m->back_chevron = ui_label_new_overflow(tile, LV_SYMBOL_RIGHT, ui_icon(24),
                                                C_CHEVRON, 0, 0);
        lv_obj_align(m->back_chevron, LV_ALIGN_RIGHT_MID, -16, 0);
    }
    shape_tile(m, idx, 0);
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
    /* First in the list, the Back tile is a row of its own.  Anywhere else a
     * row would leave a hole in the grid, so it is a tile like the others. */
    const int wide = ids[0] == QUICK_TILE_BACK;
    const int top = wide ? BACK_H + UI_GAP : 0;
    shape_tile(m, QUICK_TILE_BACK, wide);
    if (wide) {
        lv_obj_set_pos(m->tile[QUICK_TILE_BACK], 0, 0);
        shown |= 1u << QUICK_TILE_BACK;
    }
    for (int i = wide; i < n; i++) {
        const int place = i - wide;
        lv_obj_set_pos(m->tile[ids[i]], place % TILE_COLS * (TILE_W + UI_GAP),
                       top + place / TILE_COLS * (TILE_H + UI_GAP));
        shown |= 1u << ids[i];
    }
    for (int i = 0; i < TILE_COUNT; i++)
        ui_set_hidden(m->tile[i], !(shown & (1u << i)));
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

    lv_obj_t *layer = ui_obj_new(parent, 0, UI_QUICK_TOP_COMPACT, UI_SCREEN_W,
                                 UI_QUICK_H_COMPACT);
    /* Opaque backdrop above the player: while the menu travels up during the
     * mini gesture it must occlude the transport instead of blending. */
    lv_obj_set_style_bg_color(layer, C_BG, 0);
    lv_obj_set_style_bg_opa(layer, LV_OPA_COVER, 0);
    m->layer = layer;
    make_handle(m);

    m->tiles = ui_obj_new(layer, UI_MARGIN, TILES_Y, BACK_W,
                          UI_QUICK_H_COMPACT - TILES_Y);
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
    lv_obj_set_pos(m->layer, 0, quick_top);

    /* In mini the menu owns every pixel below its header; only there may it
     * scroll. Compact/expanded keep the derived viewport and use card drag for
     * state changes. */
    int quick_h = UI_QUICK_H_COMPACT;
    if (pull < 0) {
        quick_h += (int)((UI_QUICK_H_MINI - UI_QUICK_H_COMPACT) * mi);
    }
    if (quick_h < UI_QUICK_H_COMPACT) quick_h = UI_QUICK_H_COMPACT;
    lv_obj_set_height(m->layer, quick_h);
    int tiles_h = quick_h - TILES_Y;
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

    /* The tiles and the grip go in the last third; then "Menu" takes over. */
    double tiles_opa = 3.0 - 3.0 * ease;
    if (tiles_opa > 1) tiles_opa = 1;
    const double word_opa = 1.0 - 3.0 * tiles_opa;
    ui_set_layered_opa(m->tiles, (lv_opa_t)(tiles_opa * 255));
    ui_set_hidden(m->tiles, tiles_opa < 0.01);
    ui_set_layered_opa(m->grip, (lv_opa_t)(tiles_opa * 255));
    ui_set_hidden(m->grip, tiles_opa < 0.01);
    ui_set_layered_opa(m->word, (lv_opa_t)(word_opa > 0 ? word_opa * 255 : 0));
    ui_set_hidden(m->word, word_opa < 0.01);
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
    char num[24], text[48];
    if (count >= 1000)
        snprintf(num, sizeof(num), "%d,%03d", count / 1000, count % 1000);
    else
        snprintf(num, sizeof(num), "%d", count);
    snprintf(text, sizeof(text), TR(STR_HOME_TRACK_COUNT_FMT), num);
    quick_menu_set_tile_sub(m, 1, text);
}

void quick_menu_set_tile_sub(QuickMenu *m, int index, const char *text) {
    if (!m || index < 0 || index >= TILE_COUNT || !m->tile_sub[index]) return;
    const char *val = text ? text : "";
    char *last = m->tile_sub_text[index];
    /* The status tick runs every second and lv_label_set_text() invalidates
     * even for identical text, which would wake the settled GPU home page. */
    if (strncmp(last, val, QUICK_SUB_LEN - 1) == 0) return;
    snprintf(last, QUICK_SUB_LEN, "%s", val);
    lv_label_set_text(m->tile_sub[index], val);
    gpu_home_mark_dirty(GPU_HOME_DIRTY_QUICK);
}

void quick_menu_set_tile_on(QuickMenu *m, int index, int on) {
    if (!m || index < 0 || index >= TILE_COUNT) return;
    if (((m->on >> index) & 1u) == (on ? 1u : 0u)) return;
    m->on ^= 1u << index;
    const lv_color_t c = on ? C_ACCENT : C_MUTED;
    lv_obj_set_style_text_color(m->tile_icon[index], c, 0);
    lv_obj_set_style_image_recolor(m->tile_icon[index], c, 0);
    gpu_home_mark_dirty(GPU_HOME_DIRTY_QUICK);
}

void quick_menu_set_cover(QuickMenu *m, const lv_image_dsc_t *dsc) {
    if (!m) return;
    lv_image_set_src(m->back_cover, dsc);
    const int art = dsc && lv_image_get_src(m->back_cover) &&
                    !lv_obj_is_hidden(m->back_chevron);
    ui_set_hidden(m->back_cover, !art);
    ui_set_hidden(m->tile_icon[QUICK_TILE_BACK], art);
    gpu_home_mark_dirty(GPU_HOME_DIRTY_QUICK);
}

const char *quick_menu_tile_name(int index) {
    if (index < 0 || index >= TILE_COUNT) return "";
    return TR(TILE_NAME_IDS[index]);
}

const char *quick_menu_tile_symbol(int index) {
    if (index < 0 || index >= TILE_COUNT) return "";
    return TILE_SYMBOLS[index];
}

lv_obj_t *quick_menu_grip(QuickMenu *m) { return m ? m->grip : NULL; }

lv_obj_t *quick_menu_word(QuickMenu *m) { return m ? m->word : NULL; }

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
