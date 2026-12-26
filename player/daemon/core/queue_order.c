/* queue_order.c - see queue_order.h. */
#define _GNU_SOURCE
#include "daemon/core/queue_order.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

/* xorshift32: tiny, no state beyond the seed, and identical on the device and
 * the host.  The constants are part of the on-disk contract (ADR-0081). */
static uint32_t xs32(uint32_t *s) {
    uint32_t x = *s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x;
    return x;
}

uint32_t queue_order_new_seed(void) {
    struct timespec ts;
    uint32_t v = 0x9e3779b9u;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0) {
        v ^= (uint32_t)ts.tv_sec * 2654435761u;
        v ^= (uint32_t)ts.tv_nsec;
    }
    /* rand() is seeded with time(NULL) by the player; mixing it in keeps two
     * passes in the same second apart on hosts where the clock is coarse. */
    v ^= (uint32_t)rand() << 11;
    return v ? v : 0x9e3779b9u;
}

void queue_order_shuffle(int *out, const int *base, int n, uint32_t seed) {
    if (!out || !base || n <= 0) return;
    if (out != base) memcpy(out, base, (size_t)n * sizeof(*out));
    if (!seed) return;
    uint32_t state = seed;
    for (int i = n - 1; i > 0; i--) {
        uint32_t r = xs32(&state);
        int j = (int)(r % (uint32_t)(i + 1));
        int t = out[i];
        out[i] = out[j];
        out[j] = t;
    }
}

int queue_order_build(int *out, const int *base, int n, uint32_t seed,
                      int swap, int anchor, int current) {
    if (!out || !base || n <= 0) return -1;
    queue_order_shuffle(out, base, n, seed);
    if (seed && (swap == 1 || swap == 2) && anchor >= 0) {
        int at = -1;
        for (int i = 0; i < n; i++)
            if (out[i] == anchor) { at = i; break; }
        if (at >= 0) {
            int dst = swap == 1 ? 0 : n - 1;
            if (at != dst) {
                int t = out[dst];
                out[dst] = out[at];
                out[at] = t;
            }
        }
    }
    if (current < 0) return -1;
    for (int i = 0; i < n; i++)
        if (out[i] == current) return i;
    return -1;
}
