/* ui_transport.c - see ui_transport.h. */
#include "frontends/lvgl/ui/ui_transport.h"
#include "frontends/lvgl/ui/ui_fonts.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"

enum { MODE_PAUSE, MODE_SEQ, MODE_SHUFFLE, MODE_ONE };

#define BUTTON_CB(name) \
    static void name##_cb(lv_event_t *e) { \
        const UiTransportHooks *h = lv_event_get_user_data(e); \
        if (h && h->on_##name) h->on_##name(h->ctx); \
    }
BUTTON_CB(list)
BUTTON_CB(prev)
BUTTON_CB(toggle)
BUTTON_CB(next)
BUTTON_CB(mode)

void ui_transport(UiTransport *out, lv_obj_t *parent, int x, int y, int w,
                  const UiTransportHooks *hooks) {
    void *u = (void *)hooks;
    lv_obj_t *row = ui_obj_new(parent, x, y, w, UI_TRANSPORT_H);
    out->row = row;
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 0, 0);
    ui_icon_button(row, 0, 0, 76, 84, LV_SYMBOL_LIST, 32, C_MUTED, list_cb, u);
    ui_icon_button(row, 0, 0, 84, 84, LV_SYMBOL_PREV, 40, C_TEXT, prev_cb, u);
    lv_obj_t *play = ui_icon_button(row, 0, 0, 100, UI_TRANSPORT_H,
                                    LV_SYMBOL_PAUSE, 60, C_ACCENT, toggle_cb, u);
    out->play_icon = lv_obj_get_child(play, 0);
    ui_icon_button(row, 0, 0, 84, 84, LV_SYMBOL_NEXT, 40, C_TEXT, next_cb, u);
    lv_obj_t *mode = ui_icon_button(row, 0, 0, 76, 84, LV_SYMBOL_LOOP, 32,
                                    C_MUTED, mode_cb, u);
    out->mode_icon = lv_obj_get_child(mode, 0);
    out->mode_badge = ui_label_new_overflow(mode, "×", ui_icon(14), C_MUTED, 0, 0);
    lv_obj_align(out->mode_badge, LV_ALIGN_CENTER, 20, 14);
}

void ui_transport_set_playing(UiTransport *t, int playing) {
    lv_label_set_text(t->play_icon, playing ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
}

void ui_transport_set_mode(UiTransport *t, int play_mode) {
    const char *icon = LV_SYMBOL_LOOP;
    const char *badge = NULL;
    lv_color_t color = C_MUTED;
    switch (play_mode) {
    case MODE_PAUSE:
        badge = "×";
        break;
    case MODE_SEQ:
        icon = LV_SYMBOL_RIGHT;
        color = C_TEXT;
        break;
    case MODE_SHUFFLE:
        icon = LV_SYMBOL_SHUFFLE;
        color = C_ACCENT;
        break;
    case MODE_ONE:
        badge = "1";
        color = C_ACCENT;
        break;
    }
    lv_label_set_text(t->mode_icon, icon);
    lv_obj_set_style_text_color(t->mode_icon, color, 0);
    if (badge) {
        lv_label_set_text(t->mode_badge, badge);
        lv_obj_set_style_text_color(t->mode_badge, color, 0);
    }
    ui_set_hidden(t->mode_badge, !badge);
}
