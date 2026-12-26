/* page_mini.c - see page_mini.h. */
#include "frontends/lvgl/page/mini.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#include <stdlib.h>

struct MiniPlayer {
    lv_obj_t *layer;
    lv_obj_t *progress;
    lv_obj_t *btn_prev;
    lv_obj_t *btn_play;
    lv_obj_t *play_icon;
    lv_obj_t *btn_next;
    const UiFonts *fonts;
    MiniPlayerHooks hooks;
};

static void cb_prev(lv_event_t *e) {
    MiniPlayer *m = (MiniPlayer *)lv_event_get_user_data(e);
    if (m && m->hooks.on_prev) m->hooks.on_prev(m->hooks.ctx);
}

static void cb_toggle(lv_event_t *e) {
    MiniPlayer *m = (MiniPlayer *)lv_event_get_user_data(e);
    if (m && m->hooks.on_toggle) m->hooks.on_toggle(m->hooks.ctx);
}

static void cb_next(lv_event_t *e) {
    MiniPlayer *m = (MiniPlayer *)lv_event_get_user_data(e);
    if (m && m->hooks.on_next) m->hooks.on_next(m->hooks.ctx);
}

MiniPlayer *mini_player_create(lv_obj_t *parent, const UiFonts *fonts,
                               const MiniPlayerHooks *hooks) {
    if (!parent || !fonts) return NULL;
    MiniPlayer *m = calloc(1, sizeof(*m));
    if (!m) return NULL;
    m->fonts = fonts;
    if (hooks) m->hooks = *hooks;

    lv_obj_t *layer = ui_obj_new(parent, 0, 0, UI_SCREEN_W, 48);
    lv_obj_set_style_bg_color(layer, C_BG, 0);
    lv_obj_set_style_bg_opa(layer, LV_OPA_COVER, 0);
    lv_obj_set_style_border_side(layer, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(layer, 1, 0);
    lv_obj_set_style_border_color(layer, C_LINE_SOFT, 0);
    ui_set_hidden(layer, 1);
    m->layer = layer;

    m->progress = lv_bar_create(layer);
    lv_obj_set_pos(m->progress, 24, 23);
    lv_obj_set_size(m->progress, 294, 2);
    lv_bar_set_range(m->progress, 0, 1000);
    lv_bar_set_value(m->progress, 0, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(m->progress, C_TRACK, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(m->progress, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(m->progress, 1, LV_PART_MAIN);
    lv_obj_set_style_bg_color(m->progress, C_ACCENT, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(m->progress, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(m->progress, 1, LV_PART_INDICATOR);

    m->btn_prev = ui_obj_new(layer, 338, 9, 30, 30);
    lv_obj_add_flag(m->btn_prev, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(m->btn_prev, LV_RADIUS_CIRCLE, 0);
    ui_mark_interactive(m->btn_prev);
    lv_obj_add_event_cb(m->btn_prev, cb_prev, LV_EVENT_CLICKED, m);
    lv_obj_t *pi = ui_label_new_overflow(m->btn_prev, LV_SYMBOL_PREV,
                                         fonts->icon_md, C_TEXT, 0, 0);
    lv_obj_center(pi);

    m->btn_play = ui_obj_new(layer, 380, 7, 34, 34);
    lv_obj_add_flag(m->btn_play, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(m->btn_play, LV_RADIUS_CIRCLE, 0);
    ui_mark_interactive(m->btn_play);
    lv_obj_add_event_cb(m->btn_play, cb_toggle, LV_EVENT_CLICKED, m);
    m->play_icon = ui_label_new_overflow(m->btn_play, LV_SYMBOL_PAUSE,
                                         fonts->icon_lg, C_ACCENT, 0, 0);
    lv_obj_center(m->play_icon);

    m->btn_next = ui_obj_new(layer, 426, 9, 30, 30);
    lv_obj_add_flag(m->btn_next, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(m->btn_next, LV_RADIUS_CIRCLE, 0);
    ui_mark_interactive(m->btn_next);
    lv_obj_add_event_cb(m->btn_next, cb_next, LV_EVENT_CLICKED, m);
    lv_obj_t *ni = ui_label_new_overflow(m->btn_next, LV_SYMBOL_NEXT,
                                         fonts->icon_md, C_TEXT, 0, 0);
    lv_obj_center(ni);
    return m;
}

void mini_player_set_playing(MiniPlayer *m, int playing) {
    if (!m) return;
    lv_label_set_text(m->play_icon, playing ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
}

void mini_player_set_progress(MiniPlayer *m, int per_mille) {
    if (!m) return;
    lv_bar_set_value(m->progress, per_mille, LV_ANIM_OFF);
}

void mini_player_set_pull(MiniPlayer *m, double pull) {
    if (!m) return;
    double mi = pull < 0 ? -pull : 0;
    if (mi >= 0.995) {
        ui_set_hidden(m->layer, 0);
        ui_set_layered_opa(m->layer, LV_OPA_COVER);
    } else {
        double opa = (mi - 0.5) * 2.0;
        if (opa < 0) opa = 0;
        if (opa > 1) opa = 1;
        ui_set_layered_opa(m->layer, (lv_opa_t)(opa * 255));
        ui_set_hidden(m->layer, opa < 0.01);
    }
}

lv_obj_t *mini_player_obj(const MiniPlayer *m) { return m ? m->layer : NULL; }

void mini_player_destroy(MiniPlayer *m) {
    if (!m) return;
    /* Widgets are children of the content layer, which ui.c deletes. */
    free(m);
}
