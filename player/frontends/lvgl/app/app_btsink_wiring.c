/* app_btsink_wiring.c - see frontends/lvgl/app/app_ports_internal.h (ADR-0100 Phase 3 review D6). */
#include "frontends/lvgl/settings/settings.h"
#include "frontends/lvgl/ui/ui_internal.h"
#include "frontends/lvgl/ui/ui_view.h"
#include "frontends/lvgl/page/statusbar.h"
#include "frontends/lvgl/usbdac/usbdac.h"

#include "frontends/lvgl/app/app_ports_internal.h"
#include "frontends/lvgl/app/app_peripherals.h"
#include "frontends/lvgl/btsink/btsink.h"
#include "frontends/lvgl/browser/browser.h"
#include "frontends/lvgl/page/playlist.h"
#include "frontends/lvgl/page/statusbar.h"
#include "frontends/lvgl/ui/ui.h"
#include "shared/i18n.h"

static void btsink_get_status_cb(void *ctx, BtSinkStatus *out) {
    periph_btsink_status((PlayerUI *)ctx, out);
}

static int btsink_get_scope_cb(void *ctx, int32_t *dst, int max_frames,
                               int *rate, int *channels) {
    return periph_btsink_scope((PlayerUI *)ctx, dst, max_frames, rate, channels);
}

static int btsink_forget_hook(void *ctx, const char *address) {
    return periph_btsink_forget((PlayerUI *)ctx, address);
}

static int btsink_activate_hook(void *ctx) {
    return periph_btsink_set_power((PlayerUI *)ctx, 1);
}

static int btsink_deactivate_hook(void *ctx) {
    return periph_btsink_set_power((PlayerUI *)ctx, 0);
}

/* The page hides itself first; drop page_depth and the status-bar override
 * after it, so the bar falls back to the track / transport state. */
static void btsink_on_close_cb(void *ctx) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (!ui) return;
    statusbar_set_aux(ui->statusbar, NULL);
    ui_page_leave(ui);
}

static void ensure_btsink(PlayerUI *ui) {
    if (!ui || ui->btsink) return;
    BtSinkHooks hooks = {
        .activate = btsink_activate_hook,
        .deactivate = btsink_deactivate_hook,
        .get_status = btsink_get_status_cb,
        .get_scope = btsink_get_scope_cb,
        .forget = btsink_forget_hook,
        .on_close = btsink_on_close_cb,
        .on_toast = app_settings_on_toast,
        .ctx = ui,
    };
    ui->btsink = btsink_ui_create(ui->content, &ui->fonts, &hooks);
}

void player_ui_open_bt_sink(PlayerUI *ui) {
    if (!ui) return;
    ensure_btsink(ui);
    if (!ui->btsink) return;

    if (!btsink_ui_is_demo(ui->btsink)) {
        const MfView *v = ui_view(ui);
        int btsink_available = v ? (v->btsink.present && v->btsink.available) : 0;
        if (!btsink_available)
            btsink_ui_set_unavailable(ui->btsink, TR(STR_HOME_BTSINK_UNSUPPORTED));
    }

    if (ui->usbdac && usbdac_ui_is_open(ui->usbdac)) usbdac_ui_close(ui->usbdac);
    app_close_eq(ui);
    if (ui->settings && settings_ui_is_open(ui->settings))
        settings_ui_close(ui->settings);
    if (ui->browser && browser_ui_is_open(ui->browser))
        browser_ui_close(ui->browser);
    if (playlist_view_is_open(ui->playlist))
        playlist_view_close(ui->playlist);

    /* Open in the idle/confirmation state.  Unlike USB DAC, receiver mode
     * stops local playback and takes over hw:0,0, so activation is an explicit
     * button press on the page (the idle page already warns about it). */
    int was_open = btsink_ui_is_open(ui->btsink);
    if (!was_open) {
        statusbar_set_aux(ui->statusbar, "");
        ui_page_enter(ui);
    }
    btsink_ui_open(ui->btsink);

    char line[64];
    btsink_ui_status_line(ui->btsink, line, sizeof(line));
    statusbar_set_aux(ui->statusbar, line);
    ui_refresh_status(ui);
}

void player_ui_debug_btsink(PlayerUI *ui, const char *state) {
    if (!ui) return;
    ensure_btsink(ui);
    if (!ui->btsink) return;
    btsink_ui_set_demo(ui->btsink, state);
    player_ui_open_bt_sink(ui);
}
