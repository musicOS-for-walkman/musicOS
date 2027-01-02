/* app_peripherals.h - view/command projections for the app hook tables.
 *
 * The settings, USB DAC and A2DP-sink pages receive their snapshot through
 * SettingsHooks / UsbdacHooks / BtSinkHooks.  This module answers those
 * snapshots from the committed MfView and turns page intent into mf_cmd_*
 * calls; it is frontend code (no backend headers), shared by the split shell
 * and the in-process SDK bridge (ADR-0100 Phase 3 review P0-1).
 */
#ifndef PLAYER_APP_PERIPHERALS_H
#define PLAYER_APP_PERIPHERALS_H

#include <stdint.h>

#include "shared/btsink_status.h"
#include "frontends/lvgl/settings/settings.h"
#include "frontends/lvgl/ui/ui.h"
#include "shared/usbdac_status.h"

void periph_bt_status(PlayerUI *ui, SettingsBtStatus *st);
int periph_bt_cmd(PlayerUI *ui, int kind, const char *address, int seconds);
int periph_bt_set_codec(PlayerUI *ui, const char *codec,
                        const char *ldac_quality);

void periph_wifi_status(PlayerUI *ui, SettingsWifiStatus *st);
int periph_wifi_cmd(PlayerUI *ui, int kind, const char *ssid, const char *psk,
                    int flag);

void periph_airplay_status(PlayerUI *ui, SettingsAirplayStatus *st);
int periph_airplay_cmd(PlayerUI *ui, int kind, const char *id, const char *pin,
                       int flag);

void periph_web_status(PlayerUI *ui, SettingsWebStatus *st);
int periph_web_cmd(PlayerUI *ui, int kind, const char *arg, int flag);

void periph_region_status(PlayerUI *ui, SettingsRegionStatus *st);
int periph_region_set(PlayerUI *ui, const char *timezone, int clock_24h,
                      int ntp_auto);
int periph_region_set_statusbar_clock(PlayerUI *ui, int on);
int periph_region_set_locale(PlayerUI *ui, const char *locale);
int periph_region_set_time(PlayerUI *ui, long long epoch_s);
int periph_region_ntp_sync(PlayerUI *ui);

void periph_shell_prefs_register(PlayerUI *ui);
void periph_shell_prefs_sync(PlayerUI *ui);
int  periph_lockscreen_get(PlayerUI *ui);
int  periph_lockscreen_set(PlayerUI *ui, int on);
int  periph_battery_pct_get(PlayerUI *ui);
int  periph_battery_pct_set(PlayerUI *ui, int on);

/* Main-menu arrangement, as SettingsHooks callbacks (ctx is the PlayerUI). */
void periph_home_tiles_get(void *ctx, HomeTiles *out);
int  periph_home_tiles_set(void *ctx, const HomeTiles *tiles);
/* The user changed the order of All Tracks (BrowserHooks.on_tracks_view). */
void periph_tracks_view_set(void *ctx, int by_title);

void periph_usbdac_status(PlayerUI *ui, UsbDacStatus *out);
int periph_usbdac_scope(PlayerUI *ui, int32_t *dst, int max_frames,
                        int *rate, int *channels);
int periph_usbdac_set_buffer(PlayerUI *ui, int ms);
int periph_usbdac_set_power(PlayerUI *ui, int on);

void periph_btsink_status(PlayerUI *ui, BtSinkStatus *out);
int periph_btsink_scope(PlayerUI *ui, int32_t *dst, int max_frames,
                        int *rate, int *channels);
int periph_btsink_forget(PlayerUI *ui, const char *address);
int periph_btsink_set_power(PlayerUI *ui, int on);

void periph_opt_usage(PlayerUI *ui, SettingsOptUsage *out);
int periph_opt_usage_refresh(PlayerUI *ui);
int periph_opt_reset(PlayerUI *ui, unsigned mask);

#endif /* PLAYER_APP_PERIPHERALS_H */
