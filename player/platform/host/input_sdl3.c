// SPDX-License-Identifier: GPL-3.0-or-later
/* Additional Sony EGL/GLES linking permission: ../../LICENSE-EXCEPTION.md. */
/* input_sdl3.c - desktop SDL3 pointer & keyboard input (zero LVGL).
 *
 * Maps mouse events through present_window_to_ui() and keyboard shortcuts to
 * the Walkman evdev keycodes:
 *   Space        164 (play / pause)
 *   Right / Left 163 / 165 (next / previous)
 *   Up / Down    115 / 114 (volume +/-; allows key repeat)
 *   P            116 (short power press)
 *   H            HOLD switch (toggles)
 *   Esc          MP_IN_QUIT
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "musicos_platform/input.h"
#include "musicos_platform/present.h"
#include "../common/mp_input_queue.h"

#include <SDL3/SDL.h>
#include <string.h>

static int          g_w = 480;
static int          g_h = 800;
static bool         g_down;
static bool         g_quit;
static bool         g_hold;
static MpInputQueue g_queue;
static MpTouchTrace g_trace;

static int map_sdl_key(SDL_Keycode sym) {
    switch (sym) {
    case SDLK_SPACE: return 164;
    case SDLK_RIGHT: return 163;
    case SDLK_LEFT:  return 165;
    case SDLK_UP:    return 115;
    case SDLK_DOWN:  return 114;
    case SDLK_P:     return 116;
    default:         return 0;
    }
}

static void clamp_ui(int *x, int *y) {
    if (*x < 0) *x = 0;
    if (*x >= g_w) *x = g_w - 1;
    if (*y < 0) *y = 0;
    if (*y >= g_h) *y = g_h - 1;
}

static void drain_sdl(void) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        uint64_t ts = mp__mono_us();
        switch (e.type) {
        case SDL_EVENT_QUIT: {
            g_quit = true;
            MpInputEvent ev;
            memset(&ev, 0, sizeof(ev));
            ev.kind = MP_IN_QUIT;
            ev.timestamp_us = ts;
            mp__iq_push(&g_queue, &ev);
            break;
        }
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
            if (e.button.button == SDL_BUTTON_LEFT) {
                int ux = 0, uy = 0;
                present_window_to_ui((int)e.button.x, (int)e.button.y,
                                     &ux, &uy);
                clamp_ui(&ux, &uy);
                g_down = true;
                g_trace.last_us = 0;
                mp__touch_trace_frame(&g_trace, ts);
                MpInputEvent ev;
                memset(&ev, 0, sizeof(ev));
                ev.kind = MP_IN_PRESS;
                ev.x = ux;
                ev.y = uy;
                ev.pressed = true;
                ev.timestamp_us = ts;
                mp__iq_push(&g_queue, &ev);
            }
            break;
        case SDL_EVENT_MOUSE_MOTION: {
            int ux = 0, uy = 0;
            present_window_to_ui((int)e.motion.x, (int)e.motion.y, &ux, &uy);
            clamp_ui(&ux, &uy);
            if (g_down) mp__touch_trace_frame(&g_trace, ts);
            MpInputEvent ev;
            memset(&ev, 0, sizeof(ev));
            ev.kind = MP_IN_MOVE;
            ev.x = ux;
            ev.y = uy;
            ev.pressed = g_down;
            ev.timestamp_us = ts;
            mp__iq_push(&g_queue, &ev);
            break;
        }
        case SDL_EVENT_MOUSE_BUTTON_UP:
            if (e.button.button == SDL_BUTTON_LEFT) {
                int ux = 0, uy = 0;
                present_window_to_ui((int)e.button.x, (int)e.button.y,
                                     &ux, &uy);
                clamp_ui(&ux, &uy);
                g_down = false;
                mp__touch_trace_release(&g_trace);
                MpInputEvent ev;
                memset(&ev, 0, sizeof(ev));
                ev.kind = MP_IN_RELEASE;
                ev.x = ux;
                ev.y = uy;
                ev.pressed = false;
                ev.timestamp_us = ts;
                mp__iq_push(&g_queue, &ev);
            }
            break;
        case SDL_EVENT_KEY_DOWN: {
            if (e.key.key == SDLK_ESCAPE) {
                if (!e.key.repeat) {
                    g_quit = true;
                    MpInputEvent ev;
                    memset(&ev, 0, sizeof(ev));
                    ev.kind = MP_IN_QUIT;
                    ev.timestamp_us = ts;
                    mp__iq_push(&g_queue, &ev);
                }
                break;
            }
            if (e.key.key == SDLK_H) {
                if (e.key.repeat) break;
                g_hold = !g_hold;
                MpInputEvent ev;
                memset(&ev, 0, sizeof(ev));
                ev.kind = MP_IN_HOLD;
                ev.pressed = g_hold;
                ev.timestamp_us = ts;
                mp__iq_push(&g_queue, &ev);
                break;
            }
            int code = map_sdl_key(e.key.key);
            if (!code) break;
            bool repeat_ok = (code == 115 || code == 114);
            if (e.key.repeat && !repeat_ok) break;
            MpInputEvent ev;
            memset(&ev, 0, sizeof(ev));
            ev.kind = MP_IN_KEY;
            ev.keycode = code;
            ev.repeat = e.key.repeat;
            ev.timestamp_us = ts;
            mp__iq_push(&g_queue, &ev);
            break;
        }
        default:
            break;
        }
    }
}

int mp_input_init(int w, int h) {
    g_w = w > 0 ? w : 480;
    g_h = h > 0 ? h : 800;
    g_down = false;
    g_quit = false;
    g_hold = false;
    memset(&g_trace, 0, sizeof(g_trace));
    mp__iq_reset(&g_queue);
    return 0;
}

void mp_input_close(void) {
    g_down = false;
    mp__iq_reset(&g_queue);
}

int mp_input_poll(MpInputEvent *out) {
    if (!out) return 0;
    drain_sdl();
    return mp__iq_pop(&g_queue, out) ? 1 : 0;
}

void mp_input_set_key_grab(bool on) { (void)on; }
bool mp_input_key_down(int keycode) {
    int n = 0;
    const bool *keys = SDL_GetKeyboardState(&n);
    for (int i = 0; keys && i < n; i++)
        if (keys[i] && map_sdl_key(SDL_GetKeyFromScancode((SDL_Scancode)i,
                                       SDL_KMOD_NONE, false)) == keycode)
            return true;
    return false;
}
int  mp_input_fd(void) { return -1; }
int  mp_input_key_fd(void) { return -1; }

uint32_t mp_input_touch_frames(void) { return g_trace.frames; }

void mp_input_touch_trace(MpTouchTrace *out) {
    if (out) *out = g_trace;
}

bool mp_input_should_quit(void) { return g_quit; }

void mp_input_idle(int ms) {
    if (ms <= 0) ms = 1;
    (void)SDL_WaitEventTimeout(NULL, ms);
}
