/* power_ui.c - Power shutdown dialog (power off / reboot / cancel).
 *
 * Visual language matches settings.c and usbdac.c: black scrim, elevated card,
 * 24 px title, 16 px hint, 20 px button labels, warm accent for the destructive
 * action.
 */
#include "power_ui.h"
#include "shared/i18n.h"
#include "shared/log.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CARD_W 400
#define CARD_H 328
#define CARD_X ((UI_SCREEN_W - CARD_W) / 2)
#define CARD_Y UI_CENTER_Y(CARD_H)

struct PowerUI {
    const UiFonts *fonts;
    PowerUIHooks hooks;
    lv_obj_t *overlay;
    int visible;
};

static void cancel_cb(lv_event_t *e) {
    PowerUI *d = (PowerUI *)lv_event_get_user_data(e);
    if (!d) return;
    power_ui_close(d);
    if (d->hooks.on_cancel) d->hooks.on_cancel(d->hooks.ctx);
}

static void shutdown_cb(lv_event_t *e) {
    PowerUI *d = (PowerUI *)lv_event_get_user_data(e);
    if (!d) return;
    int reboot = lv_obj_get_user_data(lv_event_get_current_target_obj(e)) ? 1 : 0;
    if (d->hooks.on_shutdown) d->hooks.on_shutdown(d->hooks.ctx, reboot);
}



PowerUI *power_ui_create(lv_obj_t *parent, const UiFonts *fonts,
                         const PowerUIHooks *hooks) {
    if (!parent) return NULL;
    PowerUI *d = calloc(1, sizeof(*d));
    if (!d) return NULL;
    d->fonts = fonts;
    if (hooks) d->hooks = *hooks;

    lv_obj_t *ov = ui_obj_new(parent, 0, 0, UI_SCREEN_W, UI_CONTENT_H);
    lv_obj_set_style_bg_color(ov, C_SCRIM, 0);
    lv_obj_set_style_bg_opa(ov, LV_OPA_70, 0);
    lv_obj_add_flag(ov, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(ov, LV_OBJ_FLAG_USER_1);
    d->overlay = ov;

    lv_obj_t *card = ui_obj_new(ov, CARD_X, CARD_Y, CARD_W, CARD_H);
    lv_obj_set_style_bg_color(card, C_ELEV, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, C_LINE, 0);
    lv_obj_set_style_border_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 6, 0);

    ui_label_new(card, TR(STR_POWER_TITLE), d->fonts->text_lg, C_STRONG, 24, 18);

    /* The handler is shared; user_data carries "reboot instead of poweroff". */
    lv_obj_t *btn = ui_button(card, 24, 72, CARD_W - 48, 72, TR(STR_POWER_OFF),
                              d->fonts->text_base, UI_BTN_DANGER, shutdown_cb, d);
    lv_obj_set_user_data(btn, (void *)(intptr_t)0);
    btn = ui_button(card, 24, 156, CARD_W - 48, 72, TR(STR_POWER_REBOOT), d->fonts->text_base,
                    UI_BTN_OUTLINE, shutdown_cb, d);
    lv_obj_set_user_data(btn, (void *)(intptr_t)1);
    ui_button(card, 24, 240, CARD_W - 48, 72, TR(STR_CANCEL), d->fonts->text_base,
              UI_BTN_OUTLINE, cancel_cb, d);

    ui_set_hidden(ov, 1);
    return d;
}

void power_ui_set_hooks(PowerUI *d, const PowerUIHooks *hooks) {
    if (!d || !hooks) return;
    d->hooks = *hooks;
}

void power_ui_open(PowerUI *d) {
    if (!d) return;
    d->visible = 1;
    ui_set_hidden(d->overlay, 0);
    lv_obj_move_foreground(d->overlay);
    LOG_I("power-ui", "dialog open\n");
}

void power_ui_close(PowerUI *d) {
    if (!d || !d->visible) return;
    d->visible = 0;
    ui_set_hidden(d->overlay, 1);
    LOG_I("power-ui", "dialog close\n");
}

lv_obj_t *power_ui_obj(const PowerUI *d) { return d ? d->overlay : NULL; }

int power_ui_is_open(const PowerUI *d) { return d && d->visible; }

void power_ui_destroy(PowerUI *d) {
    if (!d) return;
    if (d->overlay) lv_obj_delete(d->overlay);
    free(d);
}
