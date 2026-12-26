// SPDX-License-Identifier: GPL-3.0-or-later
/* Additional Sony EGL/GLES linking permission: ../../LICENSE-EXCEPTION.md. */
#ifndef MUSICOS_PLATFORM_COMMON_INPUT_QUEUE_H
#define MUSICOS_PLATFORM_COMMON_INPUT_QUEUE_H

#include "musicos_platform/input.h"

#define MP_INPUT_QUEUE_CAP 64
#define MP_INPUT_MOVE_HIGH_WATER 48

typedef struct MpInputQueue {
    MpInputEvent slots[MP_INPUT_QUEUE_CAP];
    int          head;
    int          count;
} MpInputQueue;

void mp__iq_reset(MpInputQueue *q);

/* Push an event into the bounded ring.  PRESS/RELEASE/KEY/QUIT are never
 * coalesced.  When count >= MP_INPUT_MOVE_HIGH_WATER, a trailing MOVE is
 * coalesced in place so high-rate drags cannot starve RELEASE/KEY events. */
bool mp__iq_push(MpInputQueue *q, const MpInputEvent *ev);
bool mp__iq_pop(MpInputQueue *q, MpInputEvent *out);

/* Monotonic microsecond clock helper (CLOCK_MONOTONIC). */
uint64_t mp__mono_us(void);

/* Linear axis mapping clamped to [0..out_len - 1]. */
int mp__map_axis(int v, int min_v, int max_v, int out_len);

/* Record one delivered touch frame interval into the trace ring. */
void mp__touch_trace_frame(MpTouchTrace *tr, uint64_t us);
void mp__touch_trace_release(MpTouchTrace *tr);

#endif /* MUSICOS_PLATFORM_COMMON_INPUT_QUEUE_H */
