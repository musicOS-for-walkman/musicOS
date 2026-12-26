/* volume_fader_test.c - round-trip tests for the source-fader coordinate
 * mapping (page/volume_fader.h, 2026-11-19 review P1-3/P2).
 *
 *   make volume-fader-test && ./volume_fader_test
 */
#include "daemon/core/volume_fader.h"

#include <stdio.h>

static int failures;
#define CHECK(c) do { if (!(c)) { \
    printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } \
} while (0)

int main(void) {
    /* Endpoints. */
    CHECK(volume_fader_pos_to_q20(VOLUME_FADER_MIN) == 1);        /* mute */
    CHECK(volume_fader_pos_to_q20(VOLUME_FADER_MAX) ==
          VOLUME_FADER_UNITY_Q20);                                /* 0 dB */
    CHECK(volume_fader_q20_to_pos(1) == VOLUME_FADER_MIN);
    CHECK(volume_fader_q20_to_pos(VOLUME_FADER_UNITY_Q20) ==
          VOLUME_FADER_MAX);

    /* The old bug: every legal position mapped to mute. */
    CHECK(volume_fader_pos_to_q20(VOLUME_FADER_MAX) != 1);
    CHECK(volume_fader_pos_to_q20(-60) != 1);
    /* -60 deci-dB = -6.00 dB = x0.5012... (the never-clip default is the
     * exact half at -6.0206 dB, stored as unity/2). */
    CHECK(volume_fader_pos_to_q20(-60) > VOLUME_FADER_UNITY_Q20 / 2 - 4096);
    CHECK(volume_fader_pos_to_q20(-60) < VOLUME_FADER_UNITY_Q20 / 2 + 4096);
    CHECK(volume_fader_q20_to_pos(VOLUME_FADER_UNITY_Q20 / 2) == -60);

    /* Round-trip: every slider position maps to a gain that maps back. */
    for (int pos = VOLUME_FADER_MIN; pos <= VOLUME_FADER_MAX; pos++) {
        int q = volume_fader_pos_to_q20(pos);
        int back = volume_fader_q20_to_pos(q);
        if (pos == VOLUME_FADER_MIN) {
            CHECK(back == VOLUME_FADER_MIN);
        } else {
            /* deci-dB rounding: exact except around the mute guard. */
            CHECK(back == pos);
        }
        if (failures) break;
    }

    /* Monotonic in both directions. */
    int prev = 0;
    for (int pos = VOLUME_FADER_MIN + 1; pos <= VOLUME_FADER_MAX; pos++) {
        int q = volume_fader_pos_to_q20(pos);
        CHECK(q > prev);
        prev = q;
        if (failures) break;
    }

    /* AVRCP absolute volume (ADR-0092 D2.1): linear in amplitude, 127 = unity,
     * 0 = mute, and it must never reach the master volume axis. */
    CHECK(volume_fader_avrcp_to_q20(0) == 1);
    CHECK(volume_fader_avrcp_to_q20(127) == VOLUME_FADER_UNITY_Q20);
    CHECK(volume_fader_avrcp_to_q20(200) == VOLUME_FADER_UNITY_Q20);
    CHECK(volume_fader_avrcp_to_q20(-5) == 1);
    /* Half scale is half amplitude (-6.02 dB), not half of a dB curve. */
    CHECK(volume_fader_avrcp_to_q20(64) > VOLUME_FADER_UNITY_Q20 / 2 - 8192);
    CHECK(volume_fader_avrcp_to_q20(64) < VOLUME_FADER_UNITY_Q20 / 2 + 8192);
    /* Monotonic and never above unity. */
    prev = 1;
    for (int level = 1; level <= 127; level++) {
        int q = volume_fader_avrcp_to_q20(level);
        CHECK(q >= prev);
        CHECK(q <= VOLUME_FADER_UNITY_Q20);
        prev = q;
    }
    /* Round-trip: q20 -> level -> q20 stays within one step. */
    for (int level = 1; level <= 127; level++) {
        int q = volume_fader_avrcp_to_q20(level);
        int back = volume_fader_q20_to_avrcp(q);
        CHECK(back == level);
        if (failures) break;
    }
    CHECK(volume_fader_q20_to_avrcp(1) == 0);
    CHECK(volume_fader_q20_to_avrcp(VOLUME_FADER_UNITY_Q20) == 127);

    if (failures) return 1;
    printf("volume_fader_test: PASS\n");
    return 0;
}
