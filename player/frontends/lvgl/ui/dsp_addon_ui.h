/* dsp_addon_ui.h - global on-device confirmation modal for DSP add-on drop-ins.
 *
 * Shown over active shell content whenever musicosd detects a pending
 * `/contents/musicOS/addons/dsp-<id>.tar.gz` (install) or `dsp-<id>.remove`
 * (uninstall) drop-in (RFC-0004 Phase 2).
 */
#ifndef PLAYER_UI_DSP_ADDON_UI_H
#define PLAYER_UI_DSP_ADDON_UI_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"

#include <stdint.h>

typedef struct DspAddonUI DspAddonUI;

typedef void (*DspAddonDecideFn)(void *ctx, const char *provider_id,
                                 const char *action, int confirm);

DspAddonUI *dsp_addon_ui_create(lv_obj_t *parent, const UiFonts *fonts,
                                DspAddonDecideFn on_decide, void *ctx);
void dsp_addon_ui_show(DspAddonUI *u, const char *provider_id,
                       const char *action, const char *file, int64_t size);
void dsp_addon_ui_hide(DspAddonUI *u);
int dsp_addon_ui_is_open(const DspAddonUI *u);
void dsp_addon_ui_destroy(DspAddonUI *u);

#endif /* PLAYER_UI_DSP_ADDON_UI_H */
