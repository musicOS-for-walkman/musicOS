// SPDX-License-Identifier: GPL-3.0-or-later
/* indev_lvgl.h - thin LVGL pointer/key adapter over libmusicos_platform.a
 * (ADR-0105 D4).  Lives strictly inside frontends/lvgl/ so libmusicos_platform
 * remains 100% LVGL-free. */
#ifndef MUSICOS_LVGL_INDEV_H
#define MUSICOS_LVGL_INDEV_H

#include "lvgl/lvgl.h"

typedef void (*IndevKeyCb)(int keycode, void *ctx);
/* A volume key stayed down for INDEV_LONG_KEY_MS.  Non-zero: the long press did
 * something, so the key does nothing more until it is released. */
typedef int  (*IndevLongKeyCb)(int keycode, void *ctx);
#define INDEV_LONG_KEY_MS 600
typedef int  (*IndevActivityCb)(void *ctx);
typedef void (*IndevTouchStateCb)(void *ctx, int down);
/* moved=1: the HOLD switch settled at `on`.  moved=0: a touch was refused. */
typedef void (*IndevHoldCb)(void *ctx, int on, int moved);

int  indev_lvgl_init(lv_display_t *disp);
void indev_lvgl_close(void);

void indev_lvgl_set_key_cb(IndevKeyCb cb, void *ctx);
/* Not called while HOLD is engaged. */
void indev_lvgl_set_long_key_cb(IndevLongKeyCb cb, void *ctx);
void indev_lvgl_poll_keys(void);

/* Called on pointer press; returning non-zero swallows the gesture until
 * release (wake-on-touch without clicking underneath). */
void indev_lvgl_set_activity_cb(IndevActivityCb cb, void *ctx);
void indev_lvgl_set_touch_state_cb(IndevTouchStateCb cb, void *ctx);
/* While HOLD is engaged no touch reaches LVGL or the activity callback; the
 * side keys keep working. */
void indev_lvgl_set_hold_cb(IndevHoldCb cb, void *ctx);

int  indev_lvgl_should_quit(void);
void indev_lvgl_idle(int ms);
int  indev_lvgl_fd(void);
int  indev_lvgl_key_fd(void);

#endif /* MUSICOS_LVGL_INDEV_H */
