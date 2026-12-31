/* app_ports_internal.h - shared wiring between the app_ports_* modules.
 *
 * ADR-0100 D6: app_ports.c shrinks to page navigation and shared hooks; the
 * settings/browser/EQ/USB-DAC/BT-sink wiring each live in their own file.
 */
#ifndef PLAYER_APP_APP_PORTS_INTERNAL_H
#define PLAYER_APP_APP_PORTS_INTERNAL_H

#include "frontends/lvgl/settings/settings.h"
#include "frontends/lvgl/ui/ui.h"

void app_settings_on_toast(void *ctx, const char *text);
void app_close_eq(PlayerUI *ui);
void app_close_btsink(PlayerUI *ui);
void app_mark_resync(void);
int app_settings_get_usbdac_latency(void *ctx);
int app_settings_set_usbdac_latency(void *ctx, int ms);

/* Settings > Web & Sync hooks (app_web_wiring.c). */
void settings_get_web_cb(void *ctx, SettingsWebStatus *st);
int settings_web_set_mode_cb(void *ctx, const char *mode);
int settings_web_set_high_sec_cb(void *ctx, int on);
int settings_web_pair_start_cb(void *ctx);
int settings_web_pair_stop_cb(void *ctx);
int settings_web_revoke_all_cb(void *ctx);
int settings_web_sync_cb(void *ctx, const char *host_id);

#endif /* PLAYER_APP_APP_PORTS_INTERNAL_H */
