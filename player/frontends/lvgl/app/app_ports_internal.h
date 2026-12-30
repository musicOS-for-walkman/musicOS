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
void app_close_btsink(PlayerUI *ui);
void app_mark_resync(void);
int app_settings_get_usbdac_latency(void *ctx);
int app_settings_set_usbdac_latency(void *ctx, int ms);

/* The service's settings rows by key (app_settings_rows.c). */
int settings_read(PlayerUI *ui, const char *key, int *out);
int settings_write(PlayerUI *ui, const char *key, int value);
/* Sound Effects hooks (app_settings_rows.c). */
int settings_get_fx_cb(void *ctx, const char *key);
int settings_set_fx_cb(void *ctx, const char *key, int value);

#endif /* PLAYER_APP_APP_PORTS_INTERNAL_H */
