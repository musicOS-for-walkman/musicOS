/* page_mini.c - see page_mini.h. */
#include "frontends/lvgl/page/mini.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#include <stdlib.h>

struct MiniPlayer {
    lv_obj_t *layer;
    lv_obj_t *btn_play;
    lv_obj_t *play_icon;
    lv_obj_t *btn_next;
    const UiFonts *fonts;
    MiniPlayerHooks hooks;
};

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

    /* Beside the cover row that page/nowplaying.c draws. */
    lv_obj_t *layer = ui_obj_new(parent, UI_SCREEN_W - 12 - 2 * UI_TOUCH, 4,
                                 2 * UI_TOUCH, UI_COVER_MINI);
    ui_set_hidden(layer, 1);
    m->layer = layer;
    m->btn_play = ui_icon_button(layer, 0, 0, UI_TOUCH, UI_COVER_MINI,
                                 LV_SYMBOL_PAUSE, 40, C_ACCENT, cb_toggle, m);
    m->play_icon = lv_obj_get_child(m->btn_play, 0);
    m->btn_next = ui_icon_button(layer, UI_TOUCH, 0, UI_TOUCH, UI_COVER_MINI,
                                 LV_SYMBOL_NEXT, 32, C_TEXT, cb_next, m);
    return m;
}

void mini_player_set_playing(MiniPlayer *m, int playing) {
    if (!m) return;
    lv_label_set_text(m->play_icon, playing ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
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
