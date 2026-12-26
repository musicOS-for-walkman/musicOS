/* app_ports.c - see app/app_ports_internal.h (ADR-0100 Phase 3 review D6). */
/* app_ports.c - the assembly layer between the player screen and its pages.
 *
 * These are the SettingsHooks / BrowserHooks / UsbDacHooks / PowerUIHooks
 * implementations plus the player_ui_open_* entry points that build the
 * pages.  They used to live at the bottom of ui.c, which made the screen
 * translation unit also the place where every other page got wired up.
 *
 * See ADR-0027: app/ is the only layer allowed to know both a page and the
 * player.  The handful of ui.c facilities it needs are in ui_internal.h.
 */
#include "frontends/lvgl/app/app_runtime.h"
#ifdef MUSICOS_SPLIT_SHELL
#include "frontends/lvgl/app/shell_restore.h"
#endif

void app_mark_resync(void) {
#ifdef MUSICOS_SPLIT_SHELL
    shell_restore_mark_resync();
#endif
}
#include "shared/fsutil.h"
#include "frontends/lvgl/app/display_lvgl.h"
#include "frontends/lvgl/ui/ui.h"
#include "frontends/lvgl/ui/ui_view.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/overlay_tex.h"
#include "frontends/lvgl/ui/ui_internal.h"

#include "frontends/lvgl/browser/browser.h"
#include "frontends/lvgl/eq/eq.h"
#include "frontends/lvgl/btsink/btsink.h"
#include "frontends/lvgl/app/app_peripherals.h"
#include "shared/pathcfg.h"
#include "shared/platform.h"
#include "shared/log.h"
#include "frontends/lvgl/page/cover.h"
#include "frontends/lvgl/page/nowplaying.h"
#include "frontends/lvgl/page/playlist.h"
#include "frontends/lvgl/page/trackinfo.h"
#include "frontends/lvgl/page/statusbar.h"
#include "frontends/lvgl/page/volume.h"
#include "frontends/lvgl/ui/power_ui.h"
#include "frontends/lvgl/visualizer/visualizer.h"
#include "frontends/lvgl/settings/settings.h"
#include "frontends/lvgl/usbdac/usbdac.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifndef MUSICOS_HOST
#include <sys/wait.h>
#endif

#include "frontends/lvgl/app/app_ports_internal.h"

void app_settings_on_toast(void *ctx, const char *text) {
    ui_show_toast((PlayerUI *)ctx, text);
}
void app_close_btsink(PlayerUI *ui) {
    if (ui && ui->btsink && btsink_ui_is_open(ui->btsink))
        btsink_ui_close(ui->btsink);
}

static void power_dialog_shutdown_cb(void *ctx, int reboot) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (ui && ui->power_on_shutdown) ui->power_on_shutdown(ui->power_ctx, reboot);
}

static void power_dialog_cancel_cb(void *ctx) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (ui && ui->power_on_cancel) ui->power_on_cancel(ui->power_ctx);
}

static void ensure_power_dialog(PlayerUI *ui) {
    if (!ui || ui->power_dialog) return;
    PowerUIHooks hooks = {
        .on_shutdown = power_dialog_shutdown_cb,
        .on_cancel = power_dialog_cancel_cb,
        .ctx = ui,
    };
    ui->power_dialog = power_ui_create(ui->content, &ui->fonts, &hooks);
    if (ui->power_dialog)
        overlay_tex_register(power_ui_obj(ui->power_dialog));
}
void player_ui_set_power_config_hooks(PlayerUI *ui,
                                      void (*get)(void *ctx, PowerConfig *out),
                                      int (*set)(void *ctx, const PowerConfig *cfg),
                                      void *ctx) {
    if (!ui) return;
    ui->power_get_config = get;
    ui->power_set_config = set;
    ui->power_config_ctx = ctx;
}

void player_ui_set_power_hooks(PlayerUI *ui,
                               void (*on_shutdown)(void *ctx, int reboot),
                               void (*on_cancel)(void *ctx), void *ctx) {
    if (!ui) return;
    ui->power_on_shutdown = on_shutdown;
    ui->power_on_cancel = on_cancel;
    ui->power_ctx = ctx;
}

void player_ui_power_dialog(PlayerUI *ui, int open) {
    if (!ui) return;
    ensure_power_dialog(ui);
    if (!ui->power_dialog) return;
    if (open) {
        /* The visualizer is a root-level full-screen layer and would cover
         * the power dialog (which lives under content).  Leave it first so
         * the modal is both visible and touchable. */
        if (ui->visualizer && visualizer_ui_is_fullscreen(ui->visualizer))
            visualizer_ui_close_full(ui->visualizer);
        /* Keep whatever is behind the dialog (library, settings, queue) so the
         * long press does not silently navigate away; the dialog is a child
         * of the content layer and is raised above it. */
        power_ui_open(ui->power_dialog);
    } else {
        power_ui_close(ui->power_dialog);
    }
}

int player_ui_power_dialog_open(const PlayerUI *ui) {
    return ui && power_ui_is_open(ui->power_dialog);
}
