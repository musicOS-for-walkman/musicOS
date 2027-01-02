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
#include "frontends/lvgl/ui/ui_dialog.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>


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

    /* The handler is shared; the button's data is "reboot, not power off". */
    const UiChoice choices[] = {
        { TR(STR_POWER_OFF), UI_BTN_DANGER, shutdown_cb, (void *)(intptr_t)0 },
        { TR(STR_POWER_REBOOT), UI_BTN_OUTLINE, shutdown_cb, (void *)(intptr_t)1 },
        { TR(STR_CANCEL), UI_BTN_OUTLINE, cancel_cb, NULL },
    };
    lv_obj_t *ov = ui_choice_open(parent, fonts, TR(STR_POWER_TITLE), NULL,
                                  choices, 3, NULL, d);
    d->overlay = ov;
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
