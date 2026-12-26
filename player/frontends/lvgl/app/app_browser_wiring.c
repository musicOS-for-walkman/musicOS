/* app_browser_wiring.c - see frontends/lvgl/app/app_ports_internal.h (ADR-0100 Phase 3 review D6). */
#include "frontends/lvgl/page/playlist.h"
#include "string.h"
#include "stdio.h"
#include "frontends/lvgl/btsink/btsink.h"
#include "frontends/lvgl/usbdac/usbdac.h"
#include "frontends/lvgl/settings/settings.h"
#include "frontends/lvgl/page/trackinfo.h"

#include "frontends/lvgl/app/app_ports_internal.h"
#include "frontends/lvgl/app/app_runtime.h"
#include "frontends/lvgl/browser/browser.h"
#include "frontends/lvgl/ui/ui.h"
#include "frontends/lvgl/page/quick.h"
#include "frontends/lvgl/ui/ui_internal.h"

static int browser_set_queue_cb(void *ctx, const int *indices, int count,
                                int start, const char *label,
                                const UiQueueOrigin *origin) {
    int rc = ui_queue_set((PlayerUI *)ctx, indices, count, start, label, origin);
    if (rc != 1) app_mark_resync();
    return rc;
}

static int browser_set_queue_shuffled_cb(void *ctx, const int *indices,
                                         int count, const char *label,
                                         const UiQueueOrigin *origin) {
    int rc = ui_queue_set_shuffled((PlayerUI *)ctx, indices, count, label, origin);
    if (rc != 1) app_mark_resync();
    return rc;
}

static void browser_on_open(void *ctx) {
    ui_page_enter((PlayerUI *)ctx);
}

static void browser_on_close(void *ctx) {
    ui_page_leave((PlayerUI *)ctx);
}

/* Leaving the receiver page through any other entry must drop its claim on
 * the DAC and the adapter's discoverable state. */

static void browser_track_info_cb(void *ctx, int idx) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (!ui || !ui->trackinfo) return;
    const MfTrackInfo *t = idx >= 0 ? ui_lib_borrow(idx) : NULL;
    if (t) track_info_open(ui->trackinfo, t);
}


static lv_obj_t *browser_statusbar_cb(void *ctx) {
    (void)ctx;
    return player_ui_statusbar_obj();
}

static unsigned browser_statusbar_version_cb(void *ctx) { (void)ctx; return player_ui_statusbar_version(); }

static int browser_status_animating_cb(void *ctx) {
    (void)ctx;
    return player_ui_status_animating();
}

static void browser_volume_pop_cb(void *ctx) {
    (void)ctx;
    player_ui_volume_pop_open();
}

static void browser_toast_test_cb(void *ctx) {
    (void)ctx;
    player_ui_toast_test();
}

static void browser_power_test_cb(void *ctx) {
    (void)ctx;
    player_ui_power_test();
}

static void browser_rescan_test_cb(void *ctx) {
    (void)ctx;
    player_ui_rescan_test();
}

static int ensure_browser(PlayerUI *ui) {
    if (!ui) return 0;
    if (ui->browser) return 1;
    BrowserHooks hooks = {
        .on_open = browser_on_open,
        .on_close = browser_on_close,
        .on_toast = app_settings_on_toast,
        .set_queue = browser_set_queue_cb,
        .set_queue_shuffled = browser_set_queue_shuffled_cb,
        .on_track_info = browser_track_info_cb,
        .statusbar_obj = browser_statusbar_cb,
        .statusbar_version = browser_statusbar_version_cb,
        .status_animating = browser_status_animating_cb,
        .volume_pop_open = browser_volume_pop_cb,
        .toast_test = browser_toast_test_cb,
        .power_test = browser_power_test_cb,
        .rescan_test = browser_rescan_test_cb,
        .ctx = ui,
    };
    ui->browser = browser_ui_create(ui->content, &ui->fonts, &hooks);
    /* The browser is lazy: apply the persisted GPU switch as soon as it
     * exists, including the first open through a library detail page (which
     * does not go through player_ui_open_browser). */
    if (ui->browser) player_ui_apply_display_config(ui);
    return ui->browser != NULL;
}

/* The browser owns the content layer: close the modes that also claim it and
 * the receiver's DAC/adaptor state. */
static void browser_prepare(PlayerUI *ui) {
    if (!ui) return;
    app_close_btsink(ui);
    app_close_eq(ui);
    /* Settings is a full-content overlay: close the browser underneath so
     * its header/list do not show through the settings shell. */
    if (ui->browser && browser_ui_is_open(ui->browser))
        browser_ui_close(ui->browser);
    if (ui->usbdac && usbdac_ui_is_open(ui->usbdac)) usbdac_ui_close(ui->usbdac);
    if (!browser_ui_is_open(ui->browser)) {
        if (ui->settings && settings_ui_is_open(ui->settings))
            settings_ui_close(ui->settings);
        if (playlist_view_is_open(ui->playlist))
            playlist_view_close(ui->playlist);
    }
}

void player_ui_open_browser(PlayerUI *ui, const char *kind, const char *page) {
    if (!ui || !ensure_browser(ui)) return;
    browser_prepare(ui);
    /* The browser is created lazily; apply the persisted display policy now so
     * a page opened after startup still honours the per-scene switch.  The
     * scene falls back to LVGL when EGL is unavailable (e.g. --dump). */
    player_ui_apply_display_config(ui);
    browser_ui_open(ui->browser, kind, page);
}

void player_ui_open_file_dir(PlayerUI *ui, const char *path) {
    if (!ui || !path || !path[0] || !ensure_browser(ui)) return;
    browser_prepare(ui);
    player_ui_apply_display_config(ui);
    browser_ui_open_file_dir(ui->browser, path);
}

/* Song-info index rows: UI_QUEUE_ORIGIN_LIB_ALBUM/LIB_ARTIST are page
 * descriptors, so the same UiQueueOrigin path used for queue jump-back builds
 * the parent stack (资料库 → 艺术家/专辑) and opens the detail page. */
int player_ui_open_library_page(PlayerUI *ui, UiQueueOriginKind kind,
                                const char *arg, const char *arg2) {
    if (!ui || !arg || !arg[0]) return 0;
    if (kind != UI_QUEUE_ORIGIN_LIB_ALBUM && kind != UI_QUEUE_ORIGIN_LIB_ARTIST)
        return 0;
    if (!ensure_browser(ui)) return 0;
    browser_prepare(ui);

    UiQueueOrigin origin;
    memset(&origin, 0, sizeof(origin));
    origin.kind = kind;
    snprintf(origin.arg, sizeof(origin.arg), "%s", arg);
    if (arg2) snprintf(origin.arg2, sizeof(origin.arg2), "%s", arg2);
    if (!browser_ui_open_origin(ui->browser, &origin)) return 0;
    return 1;
}
