/* shell_ui_events.h - daemon events, input and power/display hooks for the
 * full-UI shell (split and in-process targets share this module).
 */
#ifndef PLAYER_APP_SHELL_UI_EVENTS_H
#define PLAYER_APP_SHELL_UI_EVENTS_H

#include "musicos_frontend/mf_client.h"
#include "musicos_frontend/mf_dsp.h"
#include "shared/power.h"
#include "shared/display_config.h"
#include "frontends/lvgl/ui/ui.h"

extern PlayerUI g_ui;
extern MfClient *g_mf;
extern int g_screen_off;
extern int g_panel_error;
extern int g_dimmed;
extern int g_ui_ready;

void on_mf_event(void *ctx, const MfEvent *ev);
void shell_power_shutdown(void *ctx, int reboot);
void shell_power_cancel(void *ctx);
void shell_power_cfg_get(void *ctx, PowerConfig *out);
int  shell_power_cfg_set(void *ctx, const PowerConfig *cfg);
int  shell_display_save(void *ctx, const DisplayConfig *cfg);
void shell_battery_update(void);
void shell_region_apply(void);
void shell_sync_bt_addon_modal(const MfBtView *bt);
void shell_sync_dsp_addon_modal(const MfDspView *dsp);
int  shell_battery_read(void *ctx, int *pct, int *charging, int *mv);
int  on_activity(void *ctx);
void on_key(int keycode, void *ctx);
int on_long_key(int keycode, void *ctx);
void on_hold(void *ctx, int on, int moved);
void sync_key_capture(void);

#endif /* PLAYER_APP_SHELL_UI_EVENTS_H */
