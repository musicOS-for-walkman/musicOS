/* app_eq_wiring.c - see app/app_ports_internal.h (ADR-0100 Phase 3 review D6). */
#include "frontends/lvgl/usbdac/usbdac.h"
#include "frontends/lvgl/ui/ui_internal.h"
#include "frontends/lvgl/settings/settings.h"
#include "frontends/lvgl/browser/browser.h"
#include "frontends/lvgl/page/playlist.h"
#include "frontends/lvgl/eq/eq.h"

#include "frontends/lvgl/app/app_ports_internal.h"
#include "frontends/lvgl/app/app_runtime.h"
#include "frontends/lvgl/eq/eq_frontend.h"
#include "frontends/lvgl/ui/ui.h"
#include "shared/eq_profile.h"
#include "shared/pathcfg.h"

#include <stdio.h>

static void eq_on_close_cb(void *ctx) {
    ui_page_leave((PlayerUI *)ctx);
}

void app_close_eq(PlayerUI *ui) {
    if (ui && ui->eq && eq_ui_is_open(ui->eq)) eq_ui_close(ui->eq);
}

/* The audio gate and the loudness compensation live in app/eq_service.c: the
 * boot-time apply and the page must use the same gate, or the boot path could
 * write the codec under a live external stream (2026-11-24 review AUD-03). */
/* The daemon owns the tone gate and the loudness compensation in the split
 * stack; the page's hooks only exist for the in-process service. */
static int eq_gate_noop(void *ctx, int enter, char *err, size_t errn) {
    (void)ctx; (void)enter;
    if (err && errn) err[0] = 0;
    return 0;
}
static double eq_comp_read(void *ctx, double want_db) {
    (void)ctx; (void)want_db;
    return ui_eq_applied_comp_db(NULL);
}

static void eq_settings_cb(void *ctx, const char *page) {
    player_ui_open_settings((PlayerUI *)ctx, page);
}

static void ensure_eq(PlayerUI *ui) {
    if (!ui || ui->eq) return;
    EqHooks hooks = {
        .on_close = eq_on_close_cb,
        .on_toast = app_settings_on_toast,
        .apply_gate = eq_gate_noop,
        .on_compensation = eq_comp_read,
        .on_settings = eq_settings_cb,
        .ctx = ui,
    };
    ui->eq = eq_ui_create(ui->content, &ui->fonts, &hooks);
    if (ui->eq) {
        /* From here the page's EqState is authoritative: the boot service must
         * not rewrite the tone RAM behind the user's back. */
    }
}

const char *app_eq_profile_name(PlayerUI *ui) {
    /* The page knows it once it exists; before that active.conf does. */
    static char name[EQ_PROFILE_NAME_MAX + 1];
    static int read;
    if (ui->eq) return eq_ui_profile_name(ui->eq);
    if (!read) {
        char dir[512], id[sizeof(((EqProfileInfo *)0)->id)];
        snprintf(dir, sizeof(dir), "%s/eq", music_config_dir());
        if (eq_profile_store_active_load(dir, id, sizeof(id), name, sizeof(name)) != 0)
            name[0] = 0;
        read = 1;
    }
    return name;
}

static void open_eq(PlayerUI *ui, int full) {
    if (!ui) return;
    ensure_eq(ui);
    if (!ui->eq) return;

    app_close_btsink(ui);
    if (ui->settings && settings_ui_is_open(ui->settings))
        settings_ui_close(ui->settings);
    if (ui->browser && browser_ui_is_open(ui->browser))
        browser_ui_close(ui->browser);
    if (ui->usbdac && usbdac_ui_is_open(ui->usbdac))
        usbdac_ui_close(ui->usbdac);
    if (playlist_view_is_open(ui->playlist))
        playlist_view_close(ui->playlist);

    int was_open = eq_ui_is_open(ui->eq);
    if (!was_open) ui_page_enter(ui);
    eq_ui_open(ui->eq, full);
    ui_refresh_status(ui);
}

void player_ui_open_eq(PlayerUI *ui) { open_eq(ui, 0); }
void player_ui_open_eq_full(PlayerUI *ui) { open_eq(ui, 1); }

void player_ui_debug_eq(PlayerUI *ui, const char *state) {
    if (!ui) return;
    ensure_eq(ui);
    if (!ui->eq) return;
    eq_ui_debug(ui->eq, state);
    player_ui_open_eq(ui);
}
