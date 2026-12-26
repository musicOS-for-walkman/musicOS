// SPDX-License-Identifier: GPL-3.0-or-later
/* platform_input_test.c - unit tests for libmusicos_platform input queue,
 * touch trace ring, and axis mapping (ADR-0105 Batch P1). */
#include "musicos_platform/input.h"
#include "platform/common/mp_input_queue.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static MpInputEvent make_ptr(MpInputKind kind, int x, int y, bool pressed,
                             uint64_t ts) {
    MpInputEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = kind;
    ev.x = x;
    ev.y = y;
    ev.pressed = pressed;
    ev.timestamp_us = ts;
    return ev;
}

static MpInputEvent make_key(int code, bool repeat, uint64_t ts) {
    MpInputEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = MP_IN_KEY;
    ev.keycode = code;
    ev.repeat = repeat;
    ev.timestamp_us = ts;
    return ev;
}

static void test_fast_tap_and_move_order(void) {
    MpInputQueue q;
    mp__iq_reset(&q);

    MpInputEvent e1 = make_ptr(MP_IN_PRESS, 100, 200, true, 1000);
    MpInputEvent e2 = make_ptr(MP_IN_MOVE, 110, 205, true, 1010);
    MpInputEvent e3 = make_ptr(MP_IN_MOVE, 120, 210, true, 1020);
    MpInputEvent e4 = make_ptr(MP_IN_RELEASE, 120, 210, false, 1030);
    assert(mp__iq_push(&q, &e1));
    assert(mp__iq_push(&q, &e2));
    assert(mp__iq_push(&q, &e3));
    assert(mp__iq_push(&q, &e4));

    MpInputEvent got;
    assert(mp__iq_pop(&q, &got) && got.kind == MP_IN_PRESS && got.x == 100);
    assert(mp__iq_pop(&q, &got) && got.kind == MP_IN_MOVE && got.x == 110);
    assert(mp__iq_pop(&q, &got) && got.kind == MP_IN_MOVE && got.x == 120);
    assert(mp__iq_pop(&q, &got) && got.kind == MP_IN_RELEASE && !got.pressed);
    assert(!mp__iq_pop(&q, &got));
}

static void test_move_coalesce_preserves_release_and_key(void) {
    MpInputQueue q;
    mp__iq_reset(&q);

    MpInputEvent p = make_ptr(MP_IN_PRESS, 10, 20, true, 1);
    assert(mp__iq_push(&q, &p));
    /* Flood 200 MOVE samples (far above queue capacity 64). */
    for (int i = 0; i < 200; i++) {
        MpInputEvent m = make_ptr(MP_IN_MOVE, 10 + i, 20 + i, true,
                                  (uint64_t)(100 + i));
        (void)mp__iq_push(&q, &m);
    }
    MpInputEvent k = make_key(115, false, 500);
    MpInputEvent r = make_ptr(MP_IN_RELEASE, 209, 219, false, 600);
    assert(mp__iq_push(&q, &k));
    assert(mp__iq_push(&q, &r));

    int saw_press = 0, saw_key = 0, saw_release = 0;
    int last_move_x = -1;
    MpInputEvent got;
    while (mp__iq_pop(&q, &got)) {
        if (got.kind == MP_IN_PRESS) saw_press++;
        else if (got.kind == MP_IN_MOVE) last_move_x = got.x;
        else if (got.kind == MP_IN_KEY && got.keycode == 115) saw_key++;
        else if (got.kind == MP_IN_RELEASE) saw_release++;
    }
    assert(saw_press == 1);
    assert(saw_key == 1);
    assert(saw_release == 1);
    assert(last_move_x == 209);
}

static void test_axis_mapping(void) {
    assert(mp__map_axis(0, 0, 959, 480) == 0);
    assert(mp__map_axis(959, 0, 959, 480) == 479);
    assert(mp__map_axis(-10, 0, 959, 480) == 0);
    assert(mp__map_axis(2000, 0, 959, 480) == 479);
    assert(mp__map_axis(500, 100, 100, 480) == 0);
    assert(mp__map_axis(800, 0, 1599, 854) == 426);
}

static void test_touch_trace_ring(void) {
    MpTouchTrace tr;
    memset(&tr, 0, sizeof(tr));

    mp__touch_trace_frame(&tr, 1000000u);
    assert(tr.frames == 1 && tr.count == 0 && tr.down == 1);
    mp__touch_trace_frame(&tr, 1016000u);
    assert(tr.frames == 2 && tr.count == 1 && tr.gap_us[0] == 16000u);

    /* Gap >= 2 s re-bases without recording a bogus huge gap. */
    mp__touch_trace_frame(&tr, 4000000u);
    assert(tr.frames == 3 && tr.count == 1);

    /* Release resets gesture boundary. */
    mp__touch_trace_release(&tr);
    assert(tr.down == 0 && tr.last_us == 0);

    /* Wrap around 256 entries. */
    uint64_t t = 5000000u;
    mp__touch_trace_frame(&tr, t);
    for (int i = 0; i < MP_TOUCH_TRACE_MAX + 10; i++) {
        t += 12500u;
        mp__touch_trace_frame(&tr, t);
    }
    assert(tr.count == MP_TOUCH_TRACE_MAX);
    assert(tr.gap_us[(tr.head + MP_TOUCH_TRACE_MAX - 1) % MP_TOUCH_TRACE_MAX] == 12500u);
}

int main(void) {
    test_fast_tap_and_move_order();
    test_move_coalesce_preserves_release_and_key();
    test_axis_mapping();
    test_touch_trace_ring();
    printf("platform_input_test: OK\n");
    return 0;
}
