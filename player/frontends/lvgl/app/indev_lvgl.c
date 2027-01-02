// SPDX-License-Identifier: GPL-3.0-or-later
/* indev_lvgl.c - LVGL indev glue consuming mp_input_* (ADR-0105 D4). */
#include "frontends/lvgl/app/indev_lvgl.h"
#include "musicos_platform/input.h"

static lv_indev_t *g_indev;
static int g_x;
static int g_y;
static int g_down;
static int g_swallow;
static int g_quit;
/* The slider can bounce when it is knocked.  g_hold_raw follows it at once and
 * is enough to refuse a touch; g_hold, and the message that goes with it, only
 * changes after the slider has been still for HOLD_SETTLE_MS. */
#define HOLD_SETTLE_MS 300
static int g_hold;
static int g_hold_raw;
static uint32_t g_hold_moved;
/* True once touch_read_cb() has actually reported the current press to LVGL.
 * If a complete press+release arrives before the next LVGL read, tap_pending
 * replays one PRESSED frame followed by one RELEASED frame. */
static int g_reported_pressed;
static int g_tap_pending; /* 0=none, 1=synthetic press, 2=release */
static int g_tap_x;
static int g_tap_y;
static int g_tap_swallow;

/* The volume key that is down since its press was delivered, 0 = none. */
static int g_long_key;
static uint32_t g_long_since;
static int g_long_state;  /* 0 = waiting, 1 = reported, 2 = reported and used */

static IndevLongKeyCb    g_long_key_cb;
static void             *g_long_key_ctx;
static IndevKeyCb        g_key_cb;
static void             *g_key_ctx;
static IndevActivityCb   g_activity_cb;
static void             *g_activity_ctx;
static IndevTouchStateCb g_touch_cb;
static void             *g_touch_ctx;
static IndevHoldCb       g_hold_cb;
static void             *g_hold_ctx;

/* Engaging HOLD mid-touch abandons the gesture: after lv_indev_wait_release()
 * the next (released) read sends PRESS_LOST, which the sliders and the pull-down
 * already handle, instead of turning the release into a click. */
static void set_hold(int on) {
    g_hold = on;
    if (on) {
        int was_down = g_down;
        if (g_indev && g_reported_pressed) lv_indev_wait_release(g_indev);
        g_down = 0;
        g_swallow = 0;
        g_tap_pending = 0;
        g_reported_pressed = 0;
        if (was_down && g_touch_cb) g_touch_cb(g_touch_ctx, 0);
    }
    if (g_hold_cb) g_hold_cb(g_hold_ctx, on, 1);
}

static void settle_hold(void) {
    if (g_hold_raw != g_hold && lv_tick_elaps(g_hold_moved) >= HOLD_SETTLE_MS)
        set_hold(g_hold_raw);
}

static void key_event(int keycode, int repeat) {
    /* A repeat (desktop) before the long press is decided would already move
     * the volume, and after it was used it would keep doing so. */
    if (repeat && keycode == g_long_key && g_long_state != 1) return;
    if (!repeat) {
        g_long_key = keycode == 115 || keycode == 114 ? keycode : 0;
        g_long_since = lv_tick_get();
        g_long_state = 0;
    }
    if (g_key_cb) g_key_cb(keycode, g_key_ctx);
}

static void check_long_key(void) {
    if (!g_long_key) return;
    if (!g_key_cb || !mp_input_key_down(g_long_key)) {
        g_long_key = 0;
        return;
    }
    if (g_long_state || lv_tick_elaps(g_long_since) < INDEV_LONG_KEY_MS) return;
    int used = g_long_key_cb && !g_hold && !g_hold_raw &&
               g_long_key_cb(g_long_key, g_long_key_ctx);
    g_long_state = used ? 2 : 1;
}

static void drain_platform(void) {
    MpInputEvent ev;
    while (mp_input_poll(&ev)) {
        switch (ev.kind) {
        case MP_IN_PRESS: {
            if (g_hold || (g_hold_raw && !g_down)) {
                if (g_hold && g_hold_cb) g_hold_cb(g_hold_ctx, 1, 0);
                break;
            }
            int was_down = g_down;
            g_x = ev.x;
            g_y = ev.y;
            g_down = 1;
            if (!was_down) {
                g_swallow = g_activity_cb
                                ? (g_activity_cb(g_activity_ctx) != 0)
                                : 0;
                if (g_touch_cb) g_touch_cb(g_touch_ctx, 1);
            }
            break;
        }
        case MP_IN_MOVE:
            if (g_hold) break;
            g_x = ev.x;
            g_y = ev.y;
            break;
        case MP_IN_RELEASE: {
            int was_down = g_down;
            int press_swallow = g_swallow;
            g_x = ev.x;
            g_y = ev.y;
            if (was_down && !g_reported_pressed && g_tap_pending == 0) {
                g_tap_pending = 1;
                g_tap_x = ev.x;
                g_tap_y = ev.y;
                g_tap_swallow = press_swallow;
            }
            g_down = 0;
            g_swallow = 0;
            if (was_down && g_touch_cb) g_touch_cb(g_touch_ctx, 0);
            break;
        }
        case MP_IN_KEY:
            key_event(ev.keycode, ev.repeat);
            break;
        case MP_IN_HOLD:
            g_hold_raw = ev.pressed ? 1 : 0;
            g_hold_moved = lv_tick_get();
            break;
        case MP_IN_QUIT:
            g_quit = 1;
            break;
        default:
            break;
        }
    }
    settle_hold();
    check_long_key();
}

static void touch_read_cb(lv_indev_t *indev, lv_indev_data_t *data) {
    (void)indev;
    drain_platform();
    if (g_tap_pending == 1) {
        data->point.x = g_tap_x;
        data->point.y = g_tap_y;
        data->state = g_tap_swallow ? LV_INDEV_STATE_RELEASED
                                    : LV_INDEV_STATE_PRESSED;
        g_reported_pressed = (data->state == LV_INDEV_STATE_PRESSED);
        g_tap_pending = 2;
    } else if (g_tap_pending == 2) {
        data->point.x = g_x;
        data->point.y = g_y;
        data->state = LV_INDEV_STATE_RELEASED;
        g_reported_pressed = 0;
        g_tap_pending = 0;
    } else {
        data->point.x = g_x;
        data->point.y = g_y;
        data->state = (g_down && !g_swallow) ? LV_INDEV_STATE_PRESSED
                                             : LV_INDEV_STATE_RELEASED;
        g_reported_pressed = (data->state == LV_INDEV_STATE_PRESSED);
    }
}

int indev_lvgl_init(lv_display_t *disp) {
    int w = disp ? lv_display_get_horizontal_resolution(disp) : 480;
    int h = disp ? lv_display_get_vertical_resolution(disp) : 800;
    g_x = w / 2;
    g_y = h / 2;
    g_down = 0;
    g_swallow = 0;
    g_quit = 0;
    g_hold = 0;
    g_hold_raw = 0;
    g_long_key = 0;
    g_reported_pressed = 0;
    g_tap_pending = 0;

    if (mp_input_init(w, h) != 0) return -1;
    g_indev = lv_indev_create();
    if (!g_indev) {
        mp_input_close();
        return -1;
    }
    lv_indev_set_type(g_indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(g_indev, touch_read_cb);
    lv_indev_set_display(g_indev, disp);
    return 0;
}

void indev_lvgl_close(void) {
    if (g_indev) {
        lv_indev_delete(g_indev);
        g_indev = NULL;
    }
    g_key_cb = NULL;
    g_key_ctx = NULL;
    mp_input_close();
}

void indev_lvgl_set_key_cb(IndevKeyCb cb, void *ctx) {
    if (cb == g_key_cb && ctx == g_key_ctx) return;
    g_key_cb = cb;
    g_key_ctx = ctx;
    mp_input_set_key_grab(cb != NULL);
}

void indev_lvgl_set_long_key_cb(IndevLongKeyCb cb, void *ctx) {
    g_long_key_cb = cb;
    g_long_key_ctx = ctx;
}

void indev_lvgl_poll_keys(void) { drain_platform(); }

void indev_lvgl_set_activity_cb(IndevActivityCb cb, void *ctx) {
    g_activity_cb = cb;
    g_activity_ctx = ctx;
}

void indev_lvgl_set_touch_state_cb(IndevTouchStateCb cb, void *ctx) {
    g_touch_cb = cb;
    g_touch_ctx = ctx;
}

void indev_lvgl_set_hold_cb(IndevHoldCb cb, void *ctx) {
    g_hold_cb = cb;
    g_hold_ctx = ctx;
}

int  indev_lvgl_should_quit(void) { return g_quit || mp_input_should_quit(); }
void indev_lvgl_idle(int ms) { mp_input_idle(ms); }
int  indev_lvgl_fd(void) { return mp_input_fd(); }
int  indev_lvgl_key_fd(void) { return mp_input_key_fd(); }
