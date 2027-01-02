// SPDX-License-Identifier: GPL-3.0-or-later
/* Additional Sony EGL/GLES linking permission: ../../../LICENSE-EXCEPTION.md. */
/* musicos_platform/input.h - UI-framework-free pointer & key input contract.
 *
 * Implemented per target inside libmusicos_platform.a:
 *   - device (Linux evdev touch + optional key EVIOCGRAB): input_evdev.c
 *   - desktop (SDL3 mouse + keyboard): input_sdl3.c
 *   - browser (Emscripten DOM pointer/wheel/key): input_web.c
 *
 * Zero LVGL, zero SDK, zero compile-time panel dimensions.  Frontends pass
 * their active coordinate space to mp_input_init(w, h) and consume raw
 * PRESS/MOVE/RELEASE/KEY/QUIT events in their own loop.  Wake-swallow and
 * power-poke policy stay in the frontend, never here (ADR-0105 D3).
 */
#ifndef MUSICOS_PLATFORM_INPUT_H
#define MUSICOS_PLATFORM_INPUT_H

#include <stdbool.h>
#include <stdint.h>

typedef enum MpInputKind {
    MP_IN_NONE = 0,
    MP_IN_PRESS,      /* pointer down: x, y, pressed=true, timestamp_us */
    MP_IN_MOVE,       /* pointer move: x, y, pressed, timestamp_us */
    MP_IN_RELEASE,    /* pointer up:   x, y, pressed=false, timestamp_us */
    MP_IN_KEY,        /* evdev keycode (164/163/165/115/114/116...), repeat */
    MP_IN_QUIT,       /* window close / Esc quit on desktop or web */
    MP_IN_HOLD        /* HOLD switch moved: pressed=true while engaged */
} MpInputKind;

typedef struct MpInputEvent {
    MpInputKind kind;
    int         x;
    int         y;
    bool        pressed;
    int         keycode;
    bool        repeat;
    uint64_t    timestamp_us;
} MpInputEvent;

#define MP_TOUCH_TRACE_MAX 256

typedef struct MpTouchTrace {
    uint32_t frames;
    uint32_t seq;
    int      count;
    int      head;
    int      down;
    uint64_t last_us;
    uint32_t gap_us[MP_TOUCH_TRACE_MAX];
} MpTouchTrace;

/* Initialise pointer/key input mapped to [0..w-1] x [0..h-1]. */
int  mp_input_init(int w, int h);
void mp_input_close(void);

/* Drain pending backend events into the internal bounded ring and pop one
 * event into *out.  Returns 1 if an event was delivered, 0 when empty. */
int  mp_input_poll(MpInputEvent *out);

/* Device-only: grab non-power hardware keys while the panel is on so the
 * frontend owns side-button focus; releasing returns blind operation to
 * musicosd.  No-op on host and wasm.  Grabbing also re-reads the HOLD switch
 * and queues MP_IN_HOLD when it moved while the keys were not ours. */
void mp_input_set_key_grab(bool on);

/* True while a hardware key is down.  The side keys of the handheld send one
 * press and no repeats, so this is how a frontend tells a long press.  False
 * when the keys are not ours (see above) and in the browser. */
bool mp_input_key_down(int keycode);

/* Pollable file descriptors for event-driven loops (-1 when unavailable). */
int  mp_input_fd(void);
int  mp_input_key_fd(void);

/* Touch report-rate diagnostics (raw SYN_REPORT timestamps on device). */
uint32_t mp_input_touch_frames(void);
void     mp_input_touch_trace(MpTouchTrace *out);

/* Quit state and cross-platform idle wait. */
bool mp_input_should_quit(void);
void mp_input_idle(int ms);

#endif /* MUSICOS_PLATFORM_INPUT_H */
