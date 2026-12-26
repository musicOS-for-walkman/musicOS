// SPDX-License-Identifier: GPL-3.0-or-later
/* indev_lvgl.h - thin LVGL pointer/key adapter over libmusicos_platform.a
 * (ADR-0105 D4).  Lives strictly inside frontends/lvgl/ so libmusicos_platform
 * remains 100% LVGL-free. */
#ifndef MUSICOS_LVGL_INDEV_H
#define MUSICOS_LVGL_INDEV_H

#include "lvgl/lvgl.h"

typedef void (*IndevKeyCb)(int keycode, void *ctx);
typedef int  (*IndevActivityCb)(void *ctx);
typedef void (*IndevTouchStateCb)(void *ctx, int down);

int  indev_lvgl_init(lv_display_t *disp);
void indev_lvgl_close(void);

void indev_lvgl_set_key_cb(IndevKeyCb cb, void *ctx);
void indev_lvgl_poll_keys(void);

/* Called on pointer press; returning non-zero swallows the gesture until
 * release (wake-on-touch without clicking underneath). */
void indev_lvgl_set_activity_cb(IndevActivityCb cb, void *ctx);
void indev_lvgl_set_touch_state_cb(IndevTouchStateCb cb, void *ctx);

int  indev_lvgl_should_quit(void);
void indev_lvgl_idle(int ms);
int  indev_lvgl_fd(void);
int  indev_lvgl_key_fd(void);

#endif /* MUSICOS_LVGL_INDEV_H */
