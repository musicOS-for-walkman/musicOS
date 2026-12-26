/* buffer.h - the receiver's frame ring and drift-trimming resampler.
 *
 * Kept free of ALSA/BlueZ so it can be exercised by `make sink-test` on a
 * desktop without a Bluetooth adapter.
 */
#ifndef PLAYER_BTSINK_BUFFER_H
#define PLAYER_BTSINK_BUFFER_H

#include <stdint.h>

/* Stereo interleaved ring, SPSC guarded by a short mutex. */
typedef struct {
    int16_t *data;          /* cap frames * 2 channels */
    int cap;
    int head;               /* write index, frames */
    int count;
    int dropped;
} FrameRing;

int  frame_ring_init(FrameRing *r, int cap);
void frame_ring_free(FrameRing *r);
void frame_ring_reset(FrameRing *r);
int  frame_ring_count(FrameRing *r);
/* Pushes n frames; when full, the oldest frames are dropped and counted. */
void frame_ring_push(FrameRing *r, const int16_t *frames, int n);
/* Pops up to n frames in chronological order; returns the frame count. */
int  frame_ring_pop(FrameRing *r, int16_t *dst, int n);
int  frame_ring_dropped(FrameRing *r);

/* Linear resampler with carried phase and up to 8 unconsumed input frames.
 * `step` is input frames per output frame; 1.0 is a 1:1 copy. */
typedef struct {
    double step;
    double phase;
    int16_t prev[2];
    int have_prev;
    int16_t carry[8][2];
    int carry_n;
} Resampler;

void resampler_reset(Resampler *rs);
/* Fills n_out stereo frames from the ring.  Starvation holds the last sample
 * (or silence before the first) and sets *starved once. */
void resampler_fill(Resampler *rs, FrameRing *ring, int16_t *out, int n_out,
                    int *starved);

#endif /* PLAYER_BTSINK_BUFFER_H */
