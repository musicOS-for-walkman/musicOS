/* power_ui.h - shutdown dialog for the power long press.
 *
 * The dialog is a child of the player's content layer (like the playlist and
 * settings overlays) so the status bar stays visible.  It owns no policy: the
 * buttons call back into power.c through PlayerUI hooks.
 */
#ifndef PLAYER_POWER_UI_H
#define PLAYER_POWER_UI_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"

typedef struct PowerUI PowerUI;


typedef struct {
    void (*on_shutdown)(void *ctx, int reboot);
    void (*on_cancel)(void *ctx);
    void *ctx;
} PowerUIHooks;

PowerUI *power_ui_create(lv_obj_t *parent, const UiFonts *fonts,
                         const PowerUIHooks *hooks);
void power_ui_set_hooks(PowerUI *d, const PowerUIHooks *hooks);
void power_ui_open(PowerUI *d);
void power_ui_close(PowerUI *d);
int power_ui_is_open(const PowerUI *d);
/* Root overlay object, for GPU overlay snapshot compositing. */
lv_obj_t *power_ui_obj(const PowerUI *d);
void power_ui_destroy(PowerUI *d);

#endif /* PLAYER_POWER_UI_H */
