/* buffer_test.c - host unit test for the receiver ring and resampler.
 *
 *   make sink-test
 *
 * No ALSA/BlueZ: these are the pieces where an off-by-one in the carried phase
 * would silently drop or repeat audio on the device.
 */
#include "daemon/btsink/buffer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define CHECK(cond, ...) do { \
    if (!(cond)) { failures++; printf("FAIL %s:%d ", __FILE__, __LINE__); \
                   printf(__VA_ARGS__); printf("\n"); } \
} while (0)

static void put_frames(int16_t *buf, int start, int n) {
    for (int i = 0; i < n; i++) {
        buf[i * 2] = (int16_t)((start + i) % 30000);
        buf[i * 2 + 1] = (int16_t)(-((start + i) % 30000));
    }
}

static void test_ring_wrap(void) {
    FrameRing r;
    CHECK(frame_ring_init(&r, 10) == 0, "init");
    int16_t in[16 * 2], out[16 * 2];

    put_frames(in, 0, 7);
    frame_ring_push(&r, in, 7);
    CHECK(frame_ring_count(&r) == 7, "count after push=%d", frame_ring_count(&r));

    int n = frame_ring_pop(&r, out, 3);
    CHECK(n == 3, "pop3=%d", n);
    CHECK(out[0] == 0 && out[2] == 1 && out[4] == 2, "pop order");

    put_frames(in, 7, 6);
    frame_ring_push(&r, in, 6);
    CHECK(frame_ring_count(&r) == 10, "count after wrap=%d", frame_ring_count(&r));

    n = frame_ring_pop(&r, out, 10);
    CHECK(n == 10, "pop10=%d", n);
    for (int i = 0; i < 10; i++)
        CHECK(out[i * 2] == 3 + i, "wrap frame %d = %d", i, out[i * 2]);
    frame_ring_free(&r);
}

static void test_ring_overflow(void) {
    FrameRing r;
    CHECK(frame_ring_init(&r, 8) == 0, "init");
    int16_t in[16 * 2], out[16 * 2];

    put_frames(in, 0, 6);
    frame_ring_push(&r, in, 6);
    put_frames(in, 6, 6);
    frame_ring_push(&r, in, 6);

    CHECK(frame_ring_count(&r) == 8, "count=%d", frame_ring_count(&r));
    CHECK(frame_ring_dropped(&r) == 4, "dropped=%d", frame_ring_dropped(&r));

    int n = frame_ring_pop(&r, out, 8);
    CHECK(n == 8, "pop=%d", n);
    for (int i = 0; i < 8; i++)
        CHECK(out[i * 2] == 4 + i, "kept frame %d = %d", i, out[i * 2]);
    frame_ring_free(&r);
}

static void test_resampler_passthrough(void) {
    FrameRing r;
    CHECK(frame_ring_init(&r, 48000) == 0, "init");
    Resampler rs;
    resampler_reset(&rs);
    rs.step = 1.0;

    int16_t in[2000 * 2], out[1000 * 2];
    put_frames(in, 0, 2000);
    frame_ring_push(&r, in, 2000);

    int starved = 0;
    resampler_fill(&rs, &r, out, 500, &starved);
    CHECK(!starved, "starved first");
    for (int i = 0; i < 500; i++)
        CHECK(out[i * 2] == in[i * 2], "first window %d", i);

    resampler_fill(&rs, &r, out, 500, &starved);
    CHECK(!starved, "starved second");
    for (int i = 0; i < 500; i++)
        CHECK(out[i * 2] == in[(500 + i) * 2], "second window %d", i);
    frame_ring_free(&r);
}

static void test_resampler_carry(void) {
    FrameRing r;
    CHECK(frame_ring_init(&r, 48000) == 0, "init");
    Resampler rs;
    resampler_reset(&rs);
    rs.step = 1.0;

    const int chunks = 50, per = 100;
    int16_t in[(chunks + 1) * per * 2], out[per * 2];
    put_frames(in, 0, (chunks + 1) * per);
    /* One frame of lookahead: interpolation needs the next input sample.
     * Push the whole stream up front so the test only exercises the carried
     * phase across block boundaries, not the producer. */
    frame_ring_push(&r, in, (chunks + 1) * per);

    int starved = 0;
    for (int c = 0; c < chunks; c++) {
        resampler_fill(&rs, &r, out, per, &starved);
        if (starved) {
            CHECK(0, "starved at chunk %d (ring has %d)",
                  c, frame_ring_count(&r));
            break;
        }
        for (int i = 0; i < per; i++) {
            int idx = c * per + i;
            if (out[i * 2] != in[idx * 2]) {
                CHECK(0, "carry mismatch at %d: %d != %d",
                      idx, out[i * 2], in[idx * 2]);
                c = chunks;
                break;
            }
        }
    }
    frame_ring_free(&r);
}

static void test_resampler_drift(void) {
    FrameRing r;
    CHECK(frame_ring_init(&r, 48000) == 0, "init");
    Resampler rs;
    resampler_reset(&rs);

    int16_t *in = malloc(48000 * 2 * sizeof(int16_t));
    int16_t *out = malloc(4096 * 2 * sizeof(int16_t));
    put_frames(in, 0, 48000);
    frame_ring_push(&r, in, 48000);

    int starved = 0;
    int before = frame_ring_count(&r);
    rs.step = 0.995;
    for (int i = 0; i < 48; i++) resampler_fill(&rs, &r, out, 100, &starved);
    int used_slow = before - frame_ring_count(&r);
    /* 4800 output frames should consume ~4776 input frames. */
    CHECK(used_slow >= 4770 && used_slow <= 4783, "slow used=%d", used_slow);

    before = frame_ring_count(&r);
    rs.step = 1.005;
    for (int i = 0; i < 48; i++) resampler_fill(&rs, &r, out, 100, &starved);
    int used_fast = before - frame_ring_count(&r);
    /* ~4824, but carry at block boundaries makes it +/-2 frames. */
    CHECK(used_fast >= 4818 && used_fast <= 4830, "fast used=%d", used_fast);

    free(in);
    free(out);
    frame_ring_free(&r);
}

static void test_starvation(void) {
    FrameRing r;
    CHECK(frame_ring_init(&r, 1000) == 0, "init");
    Resampler rs;
    resampler_reset(&rs);
    rs.step = 1.0;

    int16_t out[64 * 2];
    memset(out, 0x55, sizeof(out));
    int starved = 0;
    resampler_fill(&rs, &r, out, 64, &starved);
    CHECK(starved == 1, "starved flag");
    for (int i = 0; i < 64 * 2; i++)
        CHECK(out[i] == 0, "silence %d = %d", i, out[i]);
    frame_ring_free(&r);
}

int main(void) {
    test_ring_wrap();
    test_ring_overflow();
    test_resampler_passthrough();
    test_resampler_carry();
    test_resampler_drift();
    test_starvation();

    if (failures) {
        printf("BUFFER TEST FAILED (%d)\n", failures);
        return 1;
    }
    printf("BUFFER TEST PASSED\n");
    return 0;
}
