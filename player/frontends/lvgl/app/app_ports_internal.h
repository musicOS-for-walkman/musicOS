/* app_ports_internal.h - shared wiring between the app_ports_* modules.
 *
 * ADR-0100 D6: app_ports.c shrinks to page navigation and shared hooks; the
 * settings/browser/EQ/USB-DAC/BT-sink wiring each live in their own file.
 */
#ifndef PLAYER_APP_APP_PORTS_INTERNAL_H
#define PLAYER_APP_APP_PORTS_INTERNAL_H

#include "frontends/lvgl/ui/ui.h"

void app_settings_on_toast(void *ctx, const char *text);
void app_close_eq(PlayerUI *ui);
/* The equalizer profile in use, "" when none. */
const char *app_eq_profile_name(PlayerUI *ui);
void app_close_btsink(PlayerUI *ui);
void app_mark_resync(void);
int app_settings_get_usbdac_latency(void *ctx);
int app_settings_set_usbdac_latency(void *ctx, int ms);

#endif /* PLAYER_APP_APP_PORTS_INTERNAL_H */
