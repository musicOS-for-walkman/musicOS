// SPDX-License-Identifier: GPL-3.0-or-later
/* classic_wheel.c - Click Wheel angular physics + hybrid LCD touch gestures. */
#include "classic_wheel.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define CW_PI 3.14159265358979323846f
/* ~17 degrees per click detent feels crisp on a 176 px radius virtual wheel. */
#define CW_DETENT_RAD 0.30f
#define CW_DRAG_PX    14
#define CW_LONG_US    600000u
#define CW_LCD_ROW_PX 46
#define CW_LCD_COL_PX 58

void classic_wheel_init(ClassicWheel *w) {
    if (w) memset(w, 0, sizeof(*w));
}

ClassicWheelZone classic_wheel_hit(const ClassicLayout *lay, int x, int y) {
    float dx = (float)(x - lay->wheel_cx);
    float dy = (float)(y - lay->wheel_cy);
    float r = sqrtf(dx * dx + dy * dy);
    if (r <= (float)lay->center_r) return WHEEL_CENTER;
    if (r < (float)lay->wheel_r_in || r > (float)(lay->wheel_r_out + 18))
        return WHEEL_NONE;

    float ang = atan2f(dy, dx); /* -PI..+PI, 0=right, -PI/2=top, +PI/2=bottom */
    float abs_top = fabsf(ang + CW_PI * 0.5f);
    float abs_bot = fabsf(ang - CW_PI * 0.5f);
    float abs_rgt = fabsf(ang);
    float abs_lft = CW_PI - fabsf(ang);
    const float cone = 0.55f; /* ~31 deg half-angle per compass button */
    if (abs_top < cone) return WHEEL_MENU;
    if (abs_bot < cone) return WHEEL_PLAY;
    if (abs_rgt < cone) return WHEEL_NEXT;
    if (abs_lft < cone) return WHEEL_PREV;
    return WHEEL_RING;
}

static bool point_in_lcd(int x, int y) {
    return x >= CLASSIC_LCD_X && x < CLASSIC_LCD_X + CLASSIC_LCD_W &&
           y >= CLASSIC_LCD_Y && y < CLASSIC_LCD_Y + CLASSIC_LCD_H;
}

static float wrap_delta(float a, float b) {
    float d = a - b;
    while (d > CW_PI)  d -= 2.0f * CW_PI;
    while (d < -CW_PI) d += 2.0f * CW_PI;
    return d;
}

static int accel_step(uint64_t dt_us, bool *fast_out) {
    if (dt_us > 0 && dt_us < 28000u) {
        if (fast_out) *fast_out = true;
        return 6;
    }
    if (dt_us > 0 && dt_us < 55000u) {
        if (fast_out) *fast_out = true;
        return 3;
    }
    if (dt_us > 0 && dt_us < 95000u) {
        if (fast_out) *fast_out = false;
        return 2;
    }
    if (fast_out) *fast_out = false;
    return 1;
}

void classic_wheel_feed(ClassicWheel *w, const ClassicLayout *lay,
                        const MpInputEvent *ev, ClassicWheelAction *act) {
    if (!w || !lay || !ev || !act) return;
    memset(act, 0, sizeof(*act));

    if (ev->kind == MP_IN_PRESS) {
        w->active = true;
        w->down_x = w->last_x = ev->x;
        w->down_y = w->last_y = ev->y;
        w->down_us = ev->timestamp_us;
        w->last_tick_us = 0;
        w->accum_rad = 0.0f;
        w->total_rad = 0.0f;
        w->dragged = false;
        w->menu_long_fired = false;
        w->lcd_drag_accum_y = 0;
        w->lcd_drag_accum_x = 0;
        if (point_in_lcd(ev->x, ev->y)) {
            w->in_lcd = true;
            w->down_zone = WHEEL_NONE;
        } else {
            w->in_lcd = false;
            w->down_zone = classic_wheel_hit(lay, ev->x, ev->y);
            float dx = (float)(ev->x - lay->wheel_cx);
            float dy = (float)(ev->y - lay->wheel_cy);
            w->last_angle = atan2f(dy, dx);
            w->glow_angle = w->last_angle;
        }
        return;
    }

    if (!w->active) return;

    if (ev->kind == MP_IN_MOVE) {
        int move_dx = ev->x - w->down_x;
        int move_dy = ev->y - w->down_y;
        if (move_dx * move_dx + move_dy * move_dy >= CW_DRAG_PX * CW_DRAG_PX)
            w->dragged = true;

        if (w->in_lcd) {
            int dx = ev->x - w->last_x;
            int dy = ev->y - w->last_y;
            w->last_x = ev->x;
            w->last_y = ev->y;
            if (w->dragged) {
                if (abs(move_dx) > abs(move_dy) + 8) {
                    w->lcd_drag_accum_x += dx;
                    if (w->lcd_drag_accum_x >= CW_LCD_COL_PX ||
                        w->lcd_drag_accum_x <= -CW_LCD_COL_PX) {
                        int steps = w->lcd_drag_accum_x / CW_LCD_COL_PX;
                        w->lcd_drag_accum_x -= steps * CW_LCD_COL_PX;
                        act->kind = CW_ACT_LCD_SCROLL_X;
                        /* Swipe left = next (+1), swipe right = prev (-1). */
                        act->delta = -steps;
                    }
                } else {
                    w->lcd_drag_accum_y += dy;
                    if (w->lcd_drag_accum_y >= CW_LCD_ROW_PX ||
                        w->lcd_drag_accum_y <= -CW_LCD_ROW_PX) {
                        int steps = w->lcd_drag_accum_y / CW_LCD_ROW_PX;
                        w->lcd_drag_accum_y -= steps * CW_LCD_ROW_PX;
                        act->kind = CW_ACT_LCD_SCROLL;
                        /* Drag down = scroll list up (-1), drag up = down (+1). */
                        act->delta = -steps;
                    }
                }
            }
            return;
        }

        /* Click Wheel angular tracking (only outside center button). */
        if (w->down_zone != WHEEL_NONE && w->down_zone != WHEEL_CENTER) {
            float dx = (float)(ev->x - lay->wheel_cx);
            float dy = (float)(ev->y - lay->wheel_cy);
            float r = sqrtf(dx * dx + dy * dy);
            if (r >= (float)(lay->wheel_r_in - 16)) {
                float ang = atan2f(dy, dx);
                float d = wrap_delta(ang, w->last_angle);
                w->last_angle = ang;
                w->glow_angle = ang;
                w->accum_rad += d;
                w->total_rad += fabsf(d);
                if (w->total_rad > 0.20f) w->dragged = true;

                if (fabsf(w->accum_rad) >= CW_DETENT_RAD) {
                    int dir = w->accum_rad > 0.0f ? 1 : -1;
                    int detents = (int)(fabsf(w->accum_rad) / CW_DETENT_RAD);
                    w->accum_rad -= (float)(dir * detents) * CW_DETENT_RAD;
                    uint64_t dt = (w->last_tick_us && ev->timestamp_us > w->last_tick_us)
                                      ? (ev->timestamp_us - w->last_tick_us)
                                      : 0;
                    w->last_tick_us = ev->timestamp_us;
                    bool fast = false;
                    int mult = accel_step(dt, &fast);
                    act->kind = CW_ACT_SCROLL;
                    act->delta = dir * detents * mult;
                    act->fast = fast;
                }
            }
        }
        w->last_x = ev->x;
        w->last_y = ev->y;
        return;
    }

    if (ev->kind == MP_IN_RELEASE) {
        bool was_drag = w->dragged;
        bool was_lcd = w->in_lcd;
        ClassicWheelZone zone = w->down_zone;
        bool long_fired = w->menu_long_fired;
        int dx = ev->x - w->down_x;
        int dy = ev->y - w->down_y;
        int down_x = w->down_x;

        w->active = false;
        w->in_lcd = false;
        w->down_zone = WHEEL_NONE;

        if (was_lcd) {
            if (!was_drag) {
                act->kind = CW_ACT_LCD_TAP;
                act->x = ev->x;
                act->y = ev->y;
            } else if (down_x < CLASSIC_LCD_X + 70 && dx > 90 &&
                       abs(dy) < 60) {
                act->kind = CW_ACT_LCD_SWIPE_BACK;
            }
            return;
        }

        if (was_drag || long_fired) return;
        switch (zone) {
        case WHEEL_CENTER: act->kind = CW_ACT_CENTER; break;
        case WHEEL_MENU:   act->kind = CW_ACT_MENU;   break;
        case WHEEL_PLAY:   act->kind = CW_ACT_PLAY;   break;
        case WHEEL_PREV:   act->kind = CW_ACT_PREV;   break;
        case WHEEL_NEXT:   act->kind = CW_ACT_NEXT;   break;
        default: break;
        }
    }
}

void classic_wheel_tick(ClassicWheel *w, uint64_t now_us,
                        ClassicWheelAction *act) {
    if (!w || !act) return;
    memset(act, 0, sizeof(*act));
    if (w->active && !w->in_lcd && !w->dragged && !w->menu_long_fired &&
        w->down_zone == WHEEL_MENU && now_us >= w->down_us &&
        now_us - w->down_us >= CW_LONG_US) {
        w->menu_long_fired = true;
        act->kind = CW_ACT_MENU_LONG;
    }
}
