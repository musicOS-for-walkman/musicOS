/* ui_cards.c - see ui_cards.h. */
#include "frontends/lvgl/ui/ui_cards.h"

#include "frontends/lvgl/ui/assets/airplay_icon.h"
#include "frontends/lvgl/ui/ui_controls.h"
#include "frontends/lvgl/ui/ui_rows.h"
#include "frontends/lvgl/ui/ui_sheet.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#include <string.h>

#define CARD_W    (UI_SCREEN_W - 2 * UI_MARGIN)
#define CARD_H    92
#define CARD_PAD  18
#define ICON_PX   32

UiSummary ui_summary(lv_obj_t *parent, int y, const UiFonts *fonts,
                     const char *icon, const char *title, const char *sub) {
    UiSummary c;
    memset(&c, 0, sizeof(c));
    c.h = CARD_H;
    c.card = ui_card(parent, UI_MARGIN, y, CARD_W, c.h);
    int x = CARD_PAD;
    if (icon) {
        int iy = (CARD_H - ICON_PX) / 2;
        if (strcmp(icon, UI_ICON_AIRPLAY) == 0)
            c.icon = ui_airplay_icon_new(c.card, ICON_PX, C_ACCENT, x, iy);
        else
            c.icon = ui_label_new(c.card, icon, ui_icon(ICON_PX), C_ACCENT, x, iy);
        x += ICON_PX + CARD_PAD;
    }
    int w = CARD_W - CARD_PAD - x;
    c.title = ui_label_new(c.card, title, fonts->text_md, C_STRONG, x, 17);
    ui_label_dot(c.title, w, 32, LV_TEXT_ALIGN_LEFT);
    c.sub = ui_label_new(c.card, sub, fonts->text_xs, C_MUTED, x, 50);
    ui_label_dot(c.sub, w, 26, LV_TEXT_ALIGN_LEFT);
    return c;
}

void ui_summary_actions(UiSummary *c, const UiFonts *fonts,
                        const char *left, lv_event_cb_t left_cb,
                        const char *right, lv_event_cb_t right_cb, void *user) {
    int w = (CARD_W - 2 * CARD_PAD - UI_GAP) / 2;
    ui_button(c->card, CARD_PAD, c->h, w, UI_TOUCH, left, fonts->text_base,
              UI_BTN_OUTLINE, left_cb, user);
    ui_button(c->card, CARD_PAD + w + UI_GAP, c->h, w, UI_TOUCH, right,
              fonts->text_base, UI_BTN_OUTLINE, right_cb, user);
    c->h += UI_TOUCH + CARD_PAD;
    lv_obj_set_height(c->card, c->h);
}

lv_obj_t *ui_facts_sheet(lv_obj_t *parent, const UiFonts *fonts,
                         const char *title, const char *sub,
                         const UiFact *facts, int count,
                         const char *left, lv_event_cb_t left_cb,
                         const char *right, lv_event_cb_t right_cb,
                         void *user) {
    UiSheet sh;
    ui_sheet_open(&sh, parent, fonts,
                  UI_SHEET_HEAD + count * UI_ROW_S + UI_MARGIN + UI_BUTTON_H +
                      UI_MARGIN,
                  title, sub, right_cb, user);

    int y = 0;
    for (int i = 0; i < count; i++) {
        UiRow r = ui_fact_row(sh.body, y, fonts, facts[i].name, facts[i].value,
                              NULL, NULL);
        if (facts[i].out) *facts[i].out = r.value;
        y += r.h;
    }
    y += UI_MARGIN;
    int w = (CARD_W - UI_GAP) / 2;
    ui_button(sh.body, UI_MARGIN, y, w, UI_BUTTON_H, left, fonts->text_md,
              UI_BTN_OUTLINE, left_cb, user);
    ui_button(sh.body, UI_MARGIN + w + UI_GAP, y, w, UI_BUTTON_H, right,
              fonts->text_md, UI_BTN_ACCENT, right_cb, user);
    return sh.shade;
}
