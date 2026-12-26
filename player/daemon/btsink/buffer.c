/* buffer.c - see buffer.h. */
#include "daemon/btsink/buffer.h"

#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

static pthread_mutex_t g_ring_mu = PTHREAD_MUTEX_INITIALIZER;

int frame_ring_init(FrameRing *r, int cap) {
    if (!r || cap <= 0) return -1;
    memset(r, 0, sizeof(*r));
    r->data = calloc((size_t)cap * 2, sizeof(int16_t));
    if (!r->data) return -1;
    r->cap = cap;
    return 0;
}

void frame_ring_free(FrameRing *r) {
    if (!r) return;
    free(r->data);
    r->data = NULL;
    r->cap = r->count = r->head = r->dropped = 0;
}

void frame_ring_reset(FrameRing *r) {
    if (!r || !r->data) return;
    pthread_mutex_lock(&g_ring_mu);
    r->head = 0;
    r->count = 0;
    r->dropped = 0;
    pthread_mutex_unlock(&g_ring_mu);
}

int frame_ring_count(FrameRing *r) {
    if (!r || !r->data) return 0;
    pthread_mutex_lock(&g_ring_mu);
    int n = r->count;
    pthread_mutex_unlock(&g_ring_mu);
    return n;
}

void frame_ring_push(FrameRing *r, const int16_t *frames, int n) {
    if (!r || !r->data || n <= 0) return;
    pthread_mutex_lock(&g_ring_mu);
    int over = r->count + n - r->cap;
    if (over > 0) {
        /* Bound latency: drop the oldest audio rather than growing forever.
         * The read tail is derived from head-count, so shrinking the count is
         * all that is needed. */
        r->count -= over;
        r->dropped += over;
    }
    int pos = r->head;
    int first = r->cap - pos;
    if (first > n) first = n;
    memcpy(r->data + (size_t)pos * 2, frames, (size_t)first * 2 * sizeof(int16_t));
    if (n > first)
        memcpy(r->data, frames + (size_t)first * 2,
               (size_t)(n - first) * 2 * sizeof(int16_t));
    r->head = (pos + n) % r->cap;
    r->count += n;
    pthread_mutex_unlock(&g_ring_mu);
}

int frame_ring_pop(FrameRing *r, int16_t *dst, int n) {
    if (!r || !r->data || n <= 0) return 0;
    pthread_mutex_lock(&g_ring_mu);
    if (n > r->count) n = r->count;
    int tail = (r->head - r->count + r->cap * 2) % r->cap;
    int first = r->cap - tail;
    if (first > n) first = n;
    memcpy(dst, r->data + (size_t)tail * 2, (size_t)first * 2 * sizeof(int16_t));
    if (n > first)
        memcpy(dst + (size_t)first * 2, r->data,
               (size_t)(n - first) * 2 * sizeof(int16_t));
    r->count -= n;
    pthread_mutex_unlock(&g_ring_mu);
    return n;
}

int frame_ring_dropped(FrameRing *r) {
    if (!r || !r->data) return 0;
    pthread_mutex_lock(&g_ring_mu);
    int n = r->dropped;
    pthread_mutex_unlock(&g_ring_mu);
    return n;
}

void resampler_reset(Resampler *rs) {
    if (!rs) return;
    memset(rs, 0, sizeof(*rs));
    rs->step = 1.0;
}

void resampler_fill(Resampler *rs, FrameRing *ring, int16_t *out, int n_out,
                    int *starved) {
    int16_t in[4096 * 2];
    int n = rs->carry_n;
    if (n > 8) n = 8;
    memcpy(in, rs->carry, (size_t)n * 2 * sizeof(int16_t));
    rs->carry_n = 0;

    int want = (int)(n_out * rs->step) + 4 - n;
    if (want < 0) want = 0;
    if (n + want > 4096) want = 4096 - n;
    n += frame_ring_pop(ring, in + (size_t)n * 2, want);

    int i = 0;
    int shortage = 0;
    for (int o = 0; o < n_out; o++) {
        if (!rs->have_prev) {
            if (i >= n) {
                out[o * 2] = out[o * 2 + 1] = 0;
                shortage = 1;
                continue;
            }
            rs->prev[0] = in[i * 2];
            rs->prev[1] = in[i * 2 + 1];
            i++;
            rs->have_prev = 1;
        }
        if (i < n) {
            double v0 = (double)rs->prev[0];
            double v1 = (double)in[i * 2];
            double s0 = v0 + (v1 - v0) * rs->phase;
            v0 = (double)rs->prev[1];
            v1 = (double)in[i * 2 + 1];
            double s1 = v0 + (v1 - v0) * rs->phase;
            out[o * 2] = (int16_t)lrint(s0);
            out[o * 2 + 1] = (int16_t)lrint(s1);
        } else {
            out[o * 2] = rs->prev[0];
            out[o * 2 + 1] = rs->prev[1];
            shortage = 1;
        }
        rs->phase += rs->step;
        /* A step above 1.0 crosses more than one input frame every so often
         * (e.g. 1.005 crosses two every 200 outputs); the loop, not a single
         * subtraction, is what makes "drain the ring faster" actually work. */
        while (rs->phase >= 1.0) {
            rs->phase -= 1.0;
            if (i < n) {
                rs->prev[0] = in[i * 2];
                rs->prev[1] = in[i * 2 + 1];
                i++;
            } else {
                /* Nothing left to advance to; restart the phase on resume. */
                rs->phase = 0.0;
                shortage = 1;
                break;
            }
        }
    }

    int left = n - i;
    if (left > 8) left = 8;
    if (left > 0)
        memcpy(rs->carry, in + (size_t)i * 2,
               (size_t)left * 2 * sizeof(int16_t));
    rs->carry_n = left;
    if (starved) *starved = shortage;
}
