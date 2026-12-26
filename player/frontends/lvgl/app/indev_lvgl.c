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
/* True once touch_read_cb() has actually reported the current press to LVGL.
 * If a complete press+release arrives before the next LVGL read, tap_pending
 * replays one PRESSED frame followed by one RELEASED frame. */
static int g_reported_pressed;
static int g_tap_pending; /* 0=none, 1=synthetic press, 2=release */
static int g_tap_x;
static int g_tap_y;
static int g_tap_swallow;

static IndevKeyCb        g_key_cb;
static void             *g_key_ctx;
static IndevActivityCb   g_activity_cb;
static void             *g_activity_ctx;
static IndevTouchStateCb g_touch_cb;
static void             *g_touch_ctx;

static void drain_platform(void) {
    MpInputEvent ev;
    while (mp_input_poll(&ev)) {
        switch (ev.kind) {
        case MP_IN_PRESS: {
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
            if (g_key_cb) g_key_cb(ev.keycode, g_key_ctx);
            break;
        case MP_IN_QUIT:
            g_quit = 1;
            break;
        default:
            break;
        }
    }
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

void indev_lvgl_poll_keys(void) { drain_platform(); }

void indev_lvgl_set_activity_cb(IndevActivityCb cb, void *ctx) {
    g_activity_cb = cb;
    g_activity_ctx = ctx;
}

void indev_lvgl_set_touch_state_cb(IndevTouchStateCb cb, void *ctx) {
    g_touch_cb = cb;
    g_touch_ctx = ctx;
}

int  indev_lvgl_should_quit(void) { return g_quit || mp_input_should_quit(); }
void indev_lvgl_idle(int ms) { mp_input_idle(ms); }
int  indev_lvgl_fd(void) { return mp_input_fd(); }
int  indev_lvgl_key_fd(void) { return mp_input_key_fd(); }
