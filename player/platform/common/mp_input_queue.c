// SPDX-License-Identifier: GPL-3.0-or-later
/* Additional Sony EGL/GLES linking permission: ../../LICENSE-EXCEPTION.md. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "mp_input_queue.h"

#include <string.h>
#include <time.h>

void mp__iq_reset(MpInputQueue *q) {
    if (!q) return;
    q->head = 0;
    q->count = 0;
}

bool mp__iq_push(MpInputQueue *q, const MpInputEvent *ev) {
    if (!q || !ev || ev->kind == MP_IN_NONE) return false;

    if (ev->kind == MP_IN_MOVE && q->count >= MP_INPUT_MOVE_HIGH_WATER) {
        int tail = (q->head + q->count - 1) % MP_INPUT_QUEUE_CAP;
        if (q->slots[tail].kind == MP_IN_MOVE &&
            q->slots[tail].pressed == ev->pressed) {
            q->slots[tail] = *ev;
            return true;
        }
        /* Under pressure with a non-MOVE at tail: drop new MOVE rather than
         * letting drags consume the reserve slots kept for RELEASE/KEY. */
        if (q->count >= MP_INPUT_QUEUE_CAP - 8) return false;
    }

    if (q->count >= MP_INPUT_QUEUE_CAP) {
        /* Last-resort eviction: scan oldest-to-newest for a MOVE to evict so
         * PRESS/RELEASE/KEY/QUIT survive even extreme bursts. */
        for (int i = 0; i < q->count; i++) {
            int idx = (q->head + i) % MP_INPUT_QUEUE_CAP;
            if (q->slots[idx].kind == MP_IN_MOVE) {
                for (int j = i; j + 1 < q->count; j++) {
                    int a = (q->head + j) % MP_INPUT_QUEUE_CAP;
                    int b = (q->head + j + 1) % MP_INPUT_QUEUE_CAP;
                    q->slots[a] = q->slots[b];
                }
                q->count--;
                break;
            }
        }
        if (q->count >= MP_INPUT_QUEUE_CAP) return false;
    }

    int pos = (q->head + q->count) % MP_INPUT_QUEUE_CAP;
    q->slots[pos] = *ev;
    q->count++;
    return true;
}

bool mp__iq_pop(MpInputQueue *q, MpInputEvent *out) {
    if (!q || !out || q->count <= 0) return false;
    *out = q->slots[q->head];
    q->head = (q->head + 1) % MP_INPUT_QUEUE_CAP;
    q->count--;
    return true;
}

uint64_t mp__mono_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)(ts.tv_nsec / 1000u);
}

int mp__map_axis(int v, int min_v, int max_v, int out_len) {
    if (out_len <= 1 || max_v <= min_v) return 0;
    if (v < min_v) v = min_v;
    if (v > max_v) v = max_v;
    return (int)(((int64_t)(v - min_v) * (int64_t)(out_len - 1)) /
                 (int64_t)(max_v - min_v));
}

void mp__touch_trace_frame(MpTouchTrace *tr, uint64_t us) {
    if (!tr) return;
    if (tr->last_us && us > tr->last_us && us - tr->last_us < 2000000u) {
        tr->gap_us[tr->head] = (uint32_t)(us - tr->last_us);
        tr->head = (tr->head + 1) % MP_TOUCH_TRACE_MAX;
        if (tr->count < MP_TOUCH_TRACE_MAX) tr->count++;
        tr->seq++;
    }
    tr->last_us = us;
    tr->frames++;
    tr->down = 1;
}

void mp__touch_trace_release(MpTouchTrace *tr) {
    if (!tr) return;
    tr->last_us = 0;
    tr->down = 0;
}
