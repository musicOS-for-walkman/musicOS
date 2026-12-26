// SPDX-License-Identifier: GPL-3.0-or-later
/* classic_wheel.h - virtual Click Wheel & hybrid LCD touch gesture engine. */
#ifndef MUSICOS_CLASSIC_WHEEL_H
#define MUSICOS_CLASSIC_WHEEL_H

#include <stdbool.h>
#include <stdint.h>

#include "classic_app.h"
#include "musicos_platform/input.h"

typedef enum ClassicWheelActionKind {
    CW_ACT_NONE = 0,
    CW_ACT_SCROLL,         /* delta (+CW/-CCW), fast=true when accelerated */
    CW_ACT_CENTER,
    CW_ACT_MENU,
    CW_ACT_MENU_LONG,
    CW_ACT_PLAY,
    CW_ACT_PREV,
    CW_ACT_NEXT,
    CW_ACT_LCD_TAP,        /* x, y inside panel */
    CW_ACT_LCD_SCROLL,     /* delta rows from direct vertical drag */
    CW_ACT_LCD_SCROLL_X,   /* delta items from direct horizontal drag */
    CW_ACT_LCD_SWIPE_BACK  /* right-swipe back gesture */
} ClassicWheelActionKind;

typedef struct ClassicWheelAction {
    ClassicWheelActionKind kind;
    int                    delta;
    bool                   fast;
    int                    x;
    int                    y;
} ClassicWheelAction;

typedef struct ClassicWheel {
    bool             active;
    bool             in_lcd;
    ClassicWheelZone down_zone;
    int              down_x;
    int              down_y;
    int              last_x;
    int              last_y;
    uint64_t         down_us;
    uint64_t         last_tick_us;
    float            last_angle;
    float            accum_rad;
    float            total_rad;
    bool             dragged;
    bool             menu_long_fired;
    int              lcd_drag_accum_y;
    int              lcd_drag_accum_x;
    float            glow_angle;
} ClassicWheel;

void classic_wheel_init(ClassicWheel *w);

/* Hit-test panel coordinates into a Click Wheel zone. */
ClassicWheelZone classic_wheel_hit(const ClassicLayout *lay, int x, int y);

/* Feed one pointer event; fills *act (CW_ACT_NONE if no action yet). */
void classic_wheel_feed(ClassicWheel *w, const ClassicLayout *lay,
                        const MpInputEvent *ev, ClassicWheelAction *act);

/* Poll time-based gestures (e.g. long-press MENU >= 600 ms). */
void classic_wheel_tick(ClassicWheel *w, uint64_t now_us,
                        ClassicWheelAction *act);

#endif /* MUSICOS_CLASSIC_WHEEL_H */
