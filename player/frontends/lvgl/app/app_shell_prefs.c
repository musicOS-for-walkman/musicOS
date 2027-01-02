/* app_shell_prefs.c - the shell's own preferences: lock screen, battery
 * percentage, main-menu arrangement and the order of All Tracks.  Declared in app_peripherals.h.
 */
#include "frontends/lvgl/app/app_peripherals.h"

#include <stdio.h>
#include <string.h>

#include "musicos_frontend/mf.h"
#include "musicos_frontend/mf_commands.h"
#include "musicos_frontend/mf_prefs.h"
#include "frontends/lvgl/browser/browser.h"
#include "frontends/lvgl/page/quick.h"
#include "frontends/lvgl/page/statusbar.h"
#include "frontends/lvgl/ui/gpu_home.h"
#include "frontends/lvgl/ui/ui.h"

#define SHELL_PREFS_NS "shell"

void periph_shell_prefs_register(PlayerUI *ui) {
    if (!ui || !ui->mf) return;
    MfPrefItemDesc items[4];
    memset(items, 0, sizeof(items));
    items[0].key = "lockscreen";
    items[0].title = "Lock Screen on Wake";
    items[0].group = "Display";
    items[0].type = MF_PREF_BOOL;
    items[0].def_bool = true;
    items[1].key = "battery_pct";
    items[1].title = "Show Battery Percentage";
    items[1].group = "Power";
    items[1].type = MF_PREF_BOOL;
    items[1].def_bool = true;
    HomeTiles tiles;
    char tiles_def[HOME_TILES_TEXT];
    home_tiles_default(&tiles);
    home_tiles_format(&tiles, tiles_def, sizeof(tiles_def));
    items[2].key = "home_tiles";
    items[2].title = "Main Menu Tiles (- hides)";
    items[2].group = "Display";
    items[2].type = MF_PREF_STRING;
    items[2].def_str = tiles_def;
    items[3].key = "tracks_by_title";
    items[3].title = "All Tracks From A to Z";
    items[3].group = "Library";
    items[3].type = MF_PREF_BOOL;
    MfOpId op = 0;
    (void)mf_cmd_frontend_settings_register(ui->mf, SHELL_PREFS_NS,
                                            "musicOS Shell", items, 4, &op);
}

void periph_shell_prefs_sync(PlayerUI *ui) {
    if (!ui || !ui->mf) return;
    const MfPrefSnapshot *snap = mf_frontend_prefs_view(ui->mf);
    if (!snap || strcmp(snap->ns, SHELL_PREFS_NS) != 0) return;
    ui->lockscreen_enabled = mf_pref_get_bool(snap, "lockscreen", true) ? 1 : 0;
    ui->battery_pct_visible = mf_pref_get_bool(snap, "battery_pct", true) ? 1 : 0;
    statusbar_set_battery_pct_visible(ui->statusbar, ui->battery_pct_visible);
    home_tiles_parse(&ui->home_tiles, mf_pref_get_str(snap, "home_tiles", ""));
    quick_menu_set_layout(ui->quick, &ui->home_tiles);
    ui->tracks_by_title = mf_pref_get_bool(snap, "tracks_by_title", false) ? 1 : 0;
    browser_ui_set_tracks_view(ui->browser, ui->tracks_by_title);
    gpu_home_mark_dirty(GPU_HOME_DIRTY_STATUS);
    player_ui_statusbar_dirty();
}

void periph_home_tiles_get(void *ctx, HomeTiles *out) {
    *out = ((PlayerUI *)ctx)->home_tiles;
}

int periph_home_tiles_set(void *ctx, const HomeTiles *tiles) {
    PlayerUI *ui = (PlayerUI *)ctx;
    ui->home_tiles = *tiles;
    quick_menu_set_layout(ui->quick, tiles);
    if (!ui->mf) return -1;
    MfPrefEntry e;
    memset(&e, 0, sizeof(e));
    snprintf(e.key, sizeof(e.key), "home_tiles");
    e.val.type = MF_PREF_STRING;
    home_tiles_format(tiles, e.val.sval, sizeof(e.val.sval));
    MfOpId op = 0;
    return mf_cmd_frontend_prefs_set(ui->mf, SHELL_PREFS_NS, &e, 1, &op) == MF_OK
               ? 0 : -1;
}

static int shell_pref_set_bool(PlayerUI *ui, const char *key, int on) {
    if (!ui || !ui->mf || !key) return -1;
    MfPrefEntry e;
    memset(&e, 0, sizeof(e));
    snprintf(e.key, sizeof(e.key), "%s", key);
    e.val.type = MF_PREF_BOOL;
    e.val.bval = on != 0;
    MfOpId op = 0;
    return mf_cmd_frontend_prefs_set(ui->mf, SHELL_PREFS_NS, &e, 1, &op) == MF_OK
               ? 1 : -1;
}

void periph_tracks_view_set(void *ctx, int by_title) {
    PlayerUI *ui = (PlayerUI *)ctx;
    ui->tracks_by_title = by_title;
    (void)shell_pref_set_bool(ui, "tracks_by_title", by_title);
}

int periph_lockscreen_get(PlayerUI *ui) {
    return ui ? (ui->lockscreen_enabled ? 1 : 0) : 1;
}

int periph_lockscreen_set(PlayerUI *ui, int on) {
    int want = on ? 1 : 0;
    if (shell_pref_set_bool(ui, "lockscreen", want) < 0) return -1;
    ui->lockscreen_enabled = want;
    return 1;
}

int periph_battery_pct_get(PlayerUI *ui) {
    return ui ? (ui->battery_pct_visible ? 1 : 0) : 1;
}

int periph_battery_pct_set(PlayerUI *ui, int on) {
    int want = on ? 1 : 0;
    if (shell_pref_set_bool(ui, "battery_pct", want) < 0) return -1;
    ui->battery_pct_visible = want;
    statusbar_set_battery_pct_visible(ui->statusbar, want);
    gpu_home_mark_dirty(GPU_HOME_DIRTY_STATUS);
    player_ui_statusbar_dirty();
    return 1;
}
