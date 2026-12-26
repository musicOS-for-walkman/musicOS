// SPDX-License-Identifier: GPL-3.0-or-later
/* classic_wheel_test.c - unit tests for Click Wheel angular physics & touch. */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "classic_wheel.h"

#define TEST_PI 3.14159265358979323846f

static ClassicLayout make_layout(int panel_h) {
    ClassicLayout lay;
    lay.panel_w = CLASSIC_PANEL_W;
    lay.panel_h = panel_h;
    lay.wheel_cx = 240;
    lay.wheel_cy = (panel_h >= 854) ? 619 : 592;
    lay.wheel_r_out = (panel_h >= 854) ? 186 : 172;
    lay.wheel_r_in = (panel_h >= 854) ? 68 : 64;
    lay.center_r = (panel_h >= 854) ? 66 : 62;
    return lay;
}

static MpInputEvent ptr_ev(MpInputKind kind, int x, int y, uint64_t ts_us) {
    MpInputEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = kind;
    ev.x = x;
    ev.y = y;
    ev.timestamp_us = ts_us;
    return ev;
}

static void test_hit_zones(void) {
    ClassicLayout lay = make_layout(800);
    assert(classic_wheel_hit(&lay, lay.wheel_cx, lay.wheel_cy) == WHEEL_CENTER);
    assert(classic_wheel_hit(&lay, lay.wheel_cx, lay.wheel_cy - 120) == WHEEL_MENU);
    assert(classic_wheel_hit(&lay, lay.wheel_cx, lay.wheel_cy + 120) == WHEEL_PLAY);
    assert(classic_wheel_hit(&lay, lay.wheel_cx - 120, lay.wheel_cy) == WHEEL_PREV);
    assert(classic_wheel_hit(&lay, lay.wheel_cx + 120, lay.wheel_cy) == WHEEL_NEXT);
    /* 45-degree diagonal sits on the capacitive ring */
    assert(classic_wheel_hit(&lay, lay.wheel_cx + 90, lay.wheel_cy + 90) == WHEEL_RING);
    assert(classic_wheel_hit(&lay, 10, 10) == WHEEL_NONE);
}

static void test_taps_and_long_press(void) {
    ClassicLayout lay = make_layout(800);
    ClassicWheel w;
    ClassicWheelAction act;
    classic_wheel_init(&w);

    /* Center tap */
    MpInputEvent e = ptr_ev(MP_IN_PRESS, lay.wheel_cx, lay.wheel_cy, 10000);
    classic_wheel_feed(&w, &lay, &e, &act);
    assert(act.kind == CW_ACT_NONE);
    e = ptr_ev(MP_IN_RELEASE, lay.wheel_cx + 3, lay.wheel_cy - 2, 50000);
    classic_wheel_feed(&w, &lay, &e, &act);
    assert(act.kind == CW_ACT_CENTER);

    /* Short MENU tap */
    e = ptr_ev(MP_IN_PRESS, lay.wheel_cx, lay.wheel_cy - 120, 100000);
    classic_wheel_feed(&w, &lay, &e, &act);
    classic_wheel_tick(&w, 300000, &act);
    assert(act.kind == CW_ACT_NONE);
    e = ptr_ev(MP_IN_RELEASE, lay.wheel_cx, lay.wheel_cy - 120, 310000);
    classic_wheel_feed(&w, &lay, &e, &act);
    assert(act.kind == CW_ACT_MENU);

    /* Long MENU press (>= 600ms) fires CW_ACT_MENU_LONG and suppresses release */
    e = ptr_ev(MP_IN_PRESS, lay.wheel_cx, lay.wheel_cy - 120, 500000);
    classic_wheel_feed(&w, &lay, &e, &act);
    classic_wheel_tick(&w, 1150000, &act);
    assert(act.kind == CW_ACT_MENU_LONG);
    e = ptr_ev(MP_IN_RELEASE, lay.wheel_cx, lay.wheel_cy - 120, 1200000);
    classic_wheel_feed(&w, &lay, &e, &act);
    assert(act.kind == CW_ACT_NONE);
}

static void test_angular_scroll_and_wrap(void) {
    ClassicLayout lay = make_layout(800);
    ClassicWheel w;
    ClassicWheelAction act;
    classic_wheel_init(&w);

    /* Spin clockwise across the +PI / -PI branch cut (left side of wheel). */
    float start_ang = TEST_PI - 0.15f;
    float r = 125.0f;
    int sx = lay.wheel_cx + (int)(cosf(start_ang) * r);
    int sy = lay.wheel_cy + (int)(sinf(start_ang) * r);
    MpInputEvent e = ptr_ev(MP_IN_PRESS, sx, sy, 1000000);
    classic_wheel_feed(&w, &lay, &e, &act);

    int total_cw = 0;
    for (int i = 1; i <= 12; i++) {
        float ang = start_ang + (float)i * 0.12f;
        int x = lay.wheel_cx + (int)(cosf(ang) * r);
        int y = lay.wheel_cy + (int)(sinf(ang) * r);
        /* Slow 120ms spacing -> 1x step, non-fast */
        e = ptr_ev(MP_IN_MOVE, x, y, 1000000u + (uint64_t)i * 120000u);
        classic_wheel_feed(&w, &lay, &e, &act);
        if (act.kind == CW_ACT_SCROLL) {
            assert(act.delta > 0);
            assert(!act.fast);
            total_cw += act.delta;
        }
    }
    assert(total_cw >= 3);

    /* Release after wheel drag must NOT fire a compass button tap */
    e = ptr_ev(MP_IN_RELEASE, lay.wheel_cx - 120, lay.wheel_cy, 3000000);
    classic_wheel_feed(&w, &lay, &e, &act);
    assert(act.kind == CW_ACT_NONE);

    /* Fast CCW spin triggers velocity acceleration + fast flag */
    e = ptr_ev(MP_IN_PRESS, lay.wheel_cx + 125, lay.wheel_cy, 4000000);
    classic_wheel_feed(&w, &lay, &e, &act);
    bool saw_fast = false;
    int total_ccw = 0;
    for (int i = 1; i <= 10; i++) {
        float ang = -(float)i * 0.35f;
        int x = lay.wheel_cx + (int)(cosf(ang) * r);
        int y = lay.wheel_cy + (int)(sinf(ang) * r);
        e = ptr_ev(MP_IN_MOVE, x, y, 4000000u + (uint64_t)i * 20000u);
        classic_wheel_feed(&w, &lay, &e, &act);
        if (act.kind == CW_ACT_SCROLL) {
            assert(act.delta < 0);
            if (act.fast) saw_fast = true;
            total_ccw += act.delta;
        }
    }
    assert(saw_fast);
    assert(total_ccw <= -10);
}

static void test_lcd_hybrid_gestures(void) {
    ClassicLayout lay = make_layout(854);
    ClassicWheel w;
    ClassicWheelAction act;
    classic_wheel_init(&w);

    /* Direct LCD tap */
    MpInputEvent e = ptr_ev(MP_IN_PRESS, 140, 120, 10000);
    classic_wheel_feed(&w, &lay, &e, &act);
    e = ptr_ev(MP_IN_RELEASE, 142, 121, 30000);
    classic_wheel_feed(&w, &lay, &e, &act);
    assert(act.kind == CW_ACT_LCD_TAP);
    assert(act.x == 142 && act.y == 121);

    /* Direct LCD vertical drag up -> positive scroll down */
    e = ptr_ev(MP_IN_PRESS, 200, 240, 50000);
    classic_wheel_feed(&w, &lay, &e, &act);
    e = ptr_ev(MP_IN_MOVE, 200, 180, 70000);
    classic_wheel_feed(&w, &lay, &e, &act);
    assert(act.kind == CW_ACT_LCD_SCROLL);
    assert(act.delta > 0);
    e = ptr_ev(MP_IN_RELEASE, 200, 180, 90000);
    classic_wheel_feed(&w, &lay, &e, &act);
    assert(act.kind == CW_ACT_NONE);

    /* Left-edge swipe right -> back */
    e = ptr_ev(MP_IN_PRESS, CLASSIC_LCD_X + 12, 160, 100000);
    classic_wheel_feed(&w, &lay, &e, &act);
    e = ptr_ev(MP_IN_MOVE, CLASSIC_LCD_X + 130, 165, 130000);
    classic_wheel_feed(&w, &lay, &e, &act);
    e = ptr_ev(MP_IN_RELEASE, CLASSIC_LCD_X + 150, 165, 150000);
    classic_wheel_feed(&w, &lay, &e, &act);
    assert(act.kind == CW_ACT_LCD_SWIPE_BACK);

    /* Horizontal LCD drag (away from left edge) -> Cover Flow browse steps */
    e = ptr_ev(MP_IN_PRESS, CLASSIC_LCD_X + 240, 180, 200000);
    classic_wheel_feed(&w, &lay, &e, &act);
    e = ptr_ev(MP_IN_MOVE, CLASSIC_LCD_X + 160, 184, 220000);
    classic_wheel_feed(&w, &lay, &e, &act);
    assert(act.kind == CW_ACT_LCD_SCROLL_X);
    assert(act.delta > 0);
    e = ptr_ev(MP_IN_MOVE, CLASSIC_LCD_X + 290, 182, 240000);
    classic_wheel_feed(&w, &lay, &e, &act);
    assert(act.kind == CW_ACT_LCD_SCROLL_X);
    assert(act.delta < 0);
    e = ptr_ev(MP_IN_RELEASE, CLASSIC_LCD_X + 290, 182, 260000);
    classic_wheel_feed(&w, &lay, &e, &act);
    assert(act.kind == CW_ACT_NONE);
}

int main(void) {
    test_hit_zones();
    test_taps_and_long_press();
    test_angular_scroll_and_wrap();
    test_lcd_hybrid_gestures();
    printf("classic_wheel_test: OK\n");
    return 0;
}
