/* app/shell_restore.c - see shell_restore.h. */
#define _GNU_SOURCE
#include "frontends/lvgl/app/shell_restore.h"

#include <string.h>

#include "frontends/lvgl/app/display_lvgl.h"
#include "frontends/lvgl/app/app_runtime.h"
#include "frontends/lvgl/ui/ui_library.h"
#include "shared/log.h"
#include "musicos_platform/present.h"

static int g_mem_resume_wait;

void shell_restore_set_mem_resume_wait(int on) { g_mem_resume_wait = on; }
int shell_restore_mem_resume_wait(void) { return g_mem_resume_wait; }

int shell_restore_presenter_rebuild(void) {
    (void)present_panel_on();
    display_set_paused(1);
    int rc = present_reinit();
    display_set_paused(0);
    g_mem_resume_wait = 0;
    return rc;
}

void shell_sync_screen_from_snapshot(MfClient *client, PlayerUI *ui,
                                     int *screen_off) {
    (void)ui;
    const MfView *v = client ? mf_view(client) : NULL;
    const char *ps = v ? v->power.state : "active";
    int off = !strcmp(ps, "off") || !strcmp(ps, "screen_off");
    int active = !strcmp(ps, "active");
    if (off) {
        if (screen_off) *screen_off = 1;
        display_set_paused(1);
        (void)present_panel_off();
    } else if (active) {
        if (screen_off) *screen_off = 0;
        display_set_paused(0);
        (void)present_panel_on();
        display_force_redraw();
    }
}

int shell_try_reconnect(MfClient *client, PlayerUI *ui, int *screen_off) {
    if (!client) return 0;
    if (mf_reconnect(client) != MF_OK) return 0;
    ui_audio_tap_invalidate();
    shell_restore_mark_resync();
    (void)ui;
    (void)screen_off;
    LOG_I("rpc", "reconnected to daemon\n");
    return 1;
}

static int g_resync_pending;
static int g_resyncing;

void shell_restore_mark_resync(void) {
    __atomic_store_n(&g_resync_pending, 1, __ATOMIC_RELEASE);
}

int shell_restore_take_resync(void) {
    return __atomic_exchange_n(&g_resync_pending, 0, __ATOMIC_ACQ_REL);
}

int shell_media_resyncing(void) { return g_resyncing; }

void shell_media_resync(MfClient *client, PlayerUI *ui, int *screen_off) {
    g_resyncing = 1;
    if (client && mf_sync_state(client) == MF_SYNC_ONLINE) {
        (void)ui_lib_reload();
        player_ui_sync_view(ui);
        shell_sync_screen_from_snapshot(client, ui, screen_off);
    }
    /* When the SDK is still RESYNCING its old view stays readable; the next
     * VIEW_COMMITTED calls us again through the event callback. */
    g_resyncing = 0;
}
