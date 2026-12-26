/* queue_order_test.c - host unit test for the deterministic queue shuffle.
 *
 * The session file stores a seed and an anchor instead of the permutation
 * (ADR-0081), so replaying a pass at boot must produce exactly the order the
 * player had at save time.  This checks the pure ordering helpers only: no
 * LVGL, no library, no files.
 *
 *   make queue-order-test
 */
#include "daemon/core/queue_order.h"

#include <stdio.h>
#include <string.h>

static int g_failures;

#define EXPECT(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "%s:%d: FAILED: %s\n", __FILE__, __LINE__, #cond); \
        g_failures++; \
    } \
} while (0)

#define EXPECT_INT(a, b) do { \
    long _a = (long)(a), _b = (long)(b); \
    if (_a != _b) { \
        fprintf(stderr, "%s:%d: FAILED: %s == %ld, want %ld\n", \
                __FILE__, __LINE__, #a, _a, _b); \
        g_failures++; \
    } \
} while (0)

static int same(const int *a, const int *b, int n) {
    return memcmp(a, b, (size_t)n * sizeof(*a)) == 0;
}

static void test_permutation(void) {
    int base[64], out[64];
    for (int i = 0; i < 64; i++) base[i] = i;

    queue_order_shuffle(out, base, 64, 0x12345678u);
    EXPECT(!same(out, base, 64));          /* a seed must reorder */
    int seen[64] = {0};
    for (int i = 0; i < 64; i++) {
        EXPECT(out[i] >= 0 && out[i] < 64);
        seen[out[i]]++;
    }
    for (int i = 0; i < 64; i++) EXPECT_INT(seen[i], 1);

    /* Same seed, same order; different seed, different order. */
    int again[64], other[64];
    queue_order_shuffle(again, base, 64, 0x12345678u);
    EXPECT(same(out, again, 64));
    queue_order_shuffle(other, base, 64, 0x12345679u);
    EXPECT(!same(out, other, 64));

    /* seed == 0 means "not shuffled": plain copy. */
    queue_order_shuffle(out, base, 64, 0);
    EXPECT(same(out, base, 64));
}

static void test_anchor_and_row(void) {
    int base[32], out[32];
    for (int i = 0; i < 32; i++) base[i] = 100 + i;

    /* Entering shuffle puts the playing track first. */
    int row = queue_order_build(out, base, 32, 0xabcdef01u, 1, 105, 105);
    EXPECT_INT(row, 0);
    EXPECT_INT(out[0], 105);

    /* End of a shuffled pass keeps the old track last. */
    row = queue_order_build(out, base, 32, 0xabcdef01u, 2, 105, 105);
    EXPECT_INT(row, 31);
    EXPECT_INT(out[31], 105);

    /* A plain pass (swap 0) does not move the anchor. */
    row = queue_order_build(out, base, 32, 0xabcdef01u, 0, 105, 107);
    EXPECT(row >= 0);
    EXPECT_INT(out[row], 107);

    /* current not in the queue. */
    EXPECT_INT(queue_order_build(out, base, 32, 0xabcdef01u, 0, -1, 999), -1);

    /* Missing anchor degrades to a plain shuffle of the same seed. */
    int plain[32];
    queue_order_shuffle(plain, base, 32, 0xabcdef01u);
    queue_order_build(out, base, 32, 0xabcdef01u, 1, 999, 100);
    EXPECT(same(out, plain, 32));
}

/* The guarantee the session restore relies on: replaying (base, seed, swap,
 * anchor) yields the exact order the pass produced live, at any later row. */
static void test_replay_matches_live(void) {
    int base[200], live[200], replayed[200];
    for (int i = 0; i < 200; i++) base[i] = i;

    for (uint32_t seed = 1; seed <= 8; seed++) {
        for (int swap = 0; swap <= 2; swap++) {
            int anchor = swap == 0 ? -1 : 42;
            int live_row = queue_order_build(live, base, 200, seed, swap,
                                             anchor, anchor >= 0 ? anchor : -1);
            if (swap) EXPECT_INT(live_row, swap == 1 ? 0 : 199);

            /* Playback advanced to some other row before the save. */
            int current = live[(live_row + 7) % 200];
            int row = queue_order_build(replayed, base, 200, seed, swap,
                                        anchor, current);
            EXPECT(same(replayed, live, 200));
            EXPECT_INT(row, (live_row + 7) % 200);
            EXPECT_INT(replayed[row], current);
        }
    }

    /* Unshuffled custom queues round-trip unchanged. */
    queue_order_build(replayed, base, 200, 0, 0, -1, 100);
    EXPECT(same(replayed, base, 200));
}

static void test_base_alias(void) {
    int base[16], out[16];
    for (int i = 0; i < 16; i++) base[i] = i;
    memcpy(out, base, sizeof(base));
    queue_order_shuffle(out, out, 16, 0x5a5a5a5au);   /* in-place live path */
    int ref[16];
    queue_order_shuffle(ref, base, 16, 0x5a5a5a5au);
    EXPECT(same(out, ref, 16));
}

int main(void) {
    test_permutation();
    test_anchor_and_row();
    test_replay_matches_live();
    test_base_alias();

    if (g_failures) {
        fprintf(stderr, "queue_order_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("queue_order_test: ok\n");
    return 0;
}
