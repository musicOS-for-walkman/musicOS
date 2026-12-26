/* app_usbdac_wiring.c - see frontends/lvgl/app/app_ports_internal.h (ADR-0100 Phase 3 review D6). */
#include "frontends/lvgl/page/playlist.h"
#include "frontends/lvgl/browser/browser.h"
#include "frontends/lvgl/ui/ui_view.h"
#include "frontends/lvgl/ui/ui_internal.h"
#include "frontends/lvgl/page/statusbar.h"

#include "frontends/lvgl/app/app_ports_internal.h"
#include "frontends/lvgl/app/app_peripherals.h"
#include "frontends/lvgl/usbdac/usbdac.h"
#include "frontends/lvgl/ui/ui.h"
#include "shared/i18n.h"

static void usbdac_get_status_cb(void *ctx, UsbDacStatus *out) {
    periph_usbdac_status((PlayerUI *)ctx, out);
}

static int usbdac_get_scope_cb(void *ctx, int32_t *dst, int max_frames,
                               int *rate, int *channels) {
    return periph_usbdac_scope((PlayerUI *)ctx, dst, max_frames, rate, channels);
}

int app_settings_get_usbdac_latency(void *ctx) {
    const MfView *v = ui_view((PlayerUI *)ctx);
    return v ? v->usbdac.buffer_ms : 0;
}

int app_settings_set_usbdac_latency(void *ctx, int ms) {
    return periph_usbdac_set_buffer((PlayerUI *)ctx, ms);
}

static int usbdac_set_buffer_cb(void *ctx, int ms) {
    return periph_usbdac_set_buffer((PlayerUI *)ctx, ms);
}

static int usbdac_activate_cb(void *ctx) {
    return periph_usbdac_set_power((PlayerUI *)ctx, 1);
}

static int usbdac_deactivate_cb(void *ctx) {
    return periph_usbdac_set_power((PlayerUI *)ctx, 0);
}

static int usbdac_reconnect_cb(void *ctx) {
    if (periph_usbdac_set_power((PlayerUI *)ctx, 0) != 1) return -1;
    return periph_usbdac_set_power((PlayerUI *)ctx, 1);
}

/* The page hides itself first; drop page_depth and the status-bar override
 * afterwards so the bar falls back to the track / transport state. */
static void usbdac_on_close_cb(void *ctx) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (!ui) return;
    statusbar_set_aux(ui->statusbar, NULL);
    ui_page_leave(ui);
}

static void ensure_usbdac(PlayerUI *ui) {
    if (!ui || ui->usbdac) return;
    UsbDacHooks hooks = {
        .activate = usbdac_activate_cb,
        .deactivate = usbdac_deactivate_cb,
        .reconnect = usbdac_reconnect_cb,
        .get_status = usbdac_get_status_cb,
        .get_scope = usbdac_get_scope_cb,
        .set_buffer_ms = usbdac_set_buffer_cb,
        .on_close = usbdac_on_close_cb,
        .on_toast = app_settings_on_toast,
        .ctx = ui,
    };
    ui->usbdac = usbdac_ui_create(ui->content, &ui->fonts, &hooks);
}

void player_ui_open_usbdac(PlayerUI *ui) {
    if (!ui) return;
    ensure_usbdac(ui);
    if (!ui->usbdac) return;
    const MfView *uv = ui_view(ui);
    int available = uv ? (uv->usbdac.present && uv->usbdac.available) : 0;
    if (!available)
        usbdac_ui_set_unavailable(ui->usbdac, TR(STR_HOME_USBDAC_UNSUPPORTED));

    app_close_btsink(ui);
    app_close_eq(ui);
    if (ui->settings && settings_ui_is_open(ui->settings))
        settings_ui_close(ui->settings);
    if (ui->browser && browser_ui_is_open(ui->browser))
        browser_ui_close(ui->browser);
    if (playlist_view_is_open(ui->playlist))
        playlist_view_close(ui->playlist);

    int was_open = usbdac_ui_is_open(ui->usbdac);
    if (!was_open) {
        /* Page enter before the module refreshes its state, so the bar falls
         * back correctly if the module fails to build. */
        statusbar_set_aux(ui->statusbar, "");
        ui_page_enter(ui);
    }
    usbdac_ui_open(ui->usbdac);

    char line[64];
    usbdac_ui_status_line(ui->usbdac, line, sizeof(line));
    statusbar_set_aux(ui->statusbar, line);
    ui_refresh_status(ui);
}

void player_ui_debug_usbdac(PlayerUI *ui, const char *state) {
    if (!ui) return;
    ensure_usbdac(ui);
    if (!ui->usbdac) return;
    usbdac_ui_set_demo(ui->usbdac, state);
    player_ui_open_usbdac(ui);
}
