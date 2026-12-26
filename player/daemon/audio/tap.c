/* audio/tap.c - the visualizer tap.
 *
 * The writer publishes each chunk it takes from the FIFO for output
 * (audio/writer.c), before the possibly blocking backend write.  That is
 * deliberately later than the decoder: the decoder may sit up to a
 * FIFO-second ahead of what is audible.  The tap keeps interleaved 16-bit
 * stereo, duplicates mono sources, and is cleared on stop/seek.
 *
 * It is a read-only diagnostic surface: nothing in the playback path reads it,
 * and dropping a frame here must never change what is heard.
 */
#include "daemon/audio/audio.h"
#include "daemon/audio/engine.h"

#include <string.h>

static AudioTapSink g_sink;
static void *g_sink_ctx;

void audio_tap_set_sink(AudioTapSink fn, void *ctx) {
    g_sink = fn;
    g_sink_ctx = ctx;
}

/* Conversion scratch for the sink.  The writer hands us chunks of at most a
 * FIFO second; cap the per-call publish so a large chunk cannot overflow this
 * stack buffer - the sink simply receives it in several pieces. */
#define TAP_SINK_MAX 1024

void push_ring(const int32_t *pcm, size_t frames, int channels) {
    if (!pcm || frames == 0 || channels <= 0) return;
    pthread_mutex_lock(&g_eng.ring_mu);
    int at = g_eng.ring_n;
    for (size_t i = 0; i < frames; i++) {
        int32_t l = pcm[i * (size_t)channels];
        int32_t r = channels > 1 ? pcm[i * (size_t)channels + 1] : l;
        g_eng.ring[at * 2] = (int16_t)(l >> 16);
        g_eng.ring[at * 2 + 1] = (int16_t)(r >> 16);
        at = (at + 1) % AUDIO_TAP_FRAMES;
    }
    g_eng.ring_n = at;
    if (g_eng.ring_count < AUDIO_TAP_FRAMES) {
        g_eng.ring_count += (int)frames;
        if (g_eng.ring_count > AUDIO_TAP_FRAMES)
            g_eng.ring_count = AUDIO_TAP_FRAMES;
    }
    pthread_mutex_unlock(&g_eng.ring_mu);

    /* Hand the same chunk to the SHM sink in one piece (or a few, for very
     * large writes) so the visualizer sees every frame exactly once. */
    AudioTapSink sink = g_sink;
    if (!sink) return;
    int16_t scratch[TAP_SINK_MAX * 2];
    size_t off = 0;
    while (off < frames) {
        size_t n = frames - off;
        if (n > TAP_SINK_MAX) n = TAP_SINK_MAX;
        for (size_t i = 0; i < n; i++) {
            int32_t l = pcm[(off + i) * (size_t)channels];
            int32_t r = channels > 1 ? pcm[(off + i) * (size_t)channels + 1] : l;
            scratch[i * 2 + 0] = (int16_t)(l >> 16);
            scratch[i * 2 + 1] = (int16_t)(r >> 16);
        }
        sink(g_sink_ctx, scratch, (int)n, g_eng.rate);
        off += n;
    }
}

void audio_ring_clear(void) {
    pthread_mutex_lock(&g_eng.ring_mu);
    g_eng.ring_n = 0;
    g_eng.ring_count = 0;
    pthread_mutex_unlock(&g_eng.ring_mu);
}

int audio_read_pcm_stereo(int16_t *dst, int max_frames, int *rate,
                          int *channels) {
    if (rate) *rate = 0;
    if (channels) *channels = 0;
    if (!dst || max_frames <= 0) return 0;

    pthread_mutex_lock(&g_eng.mu);
    int active = g_eng.started && !g_eng.finished;
    int stream_rate = g_eng.rate;
    pthread_mutex_unlock(&g_eng.mu);
    if (!active) return 0;

    pthread_mutex_lock(&g_eng.ring_mu);
    int n = g_eng.ring_count;
    if (n > max_frames) n = max_frames;
    int start = (g_eng.ring_n - n + AUDIO_TAP_FRAMES) % AUDIO_TAP_FRAMES;
    for (int i = 0; i < n; i++) {
        int idx = (start + i) % AUDIO_TAP_FRAMES;
        dst[i * 2] = g_eng.ring[idx * 2];
        dst[i * 2 + 1] = g_eng.ring[idx * 2 + 1];
    }
    pthread_mutex_unlock(&g_eng.ring_mu);

    if (rate) *rate = stream_rate;
    if (channels) *channels = 2;
    return n;
}

int audio_read_pcm(int16_t *dst, int max_samples) {
    if (!dst || max_samples <= 0) return 0;
    pthread_mutex_lock(&g_eng.ring_mu);
    int n = g_eng.ring_count;
    if (n > max_samples) n = max_samples;
    int start = (g_eng.ring_n - n + AUDIO_TAP_FRAMES) % AUDIO_TAP_FRAMES;
    for (int i = 0; i < n; i++) {
        int idx = (start + i) % AUDIO_TAP_FRAMES;
        int32_t l = g_eng.ring[idx * 2];
        int32_t r = g_eng.ring[idx * 2 + 1];
        dst[i] = (int16_t)((l + r) / 2);
    }
    pthread_mutex_unlock(&g_eng.ring_mu);
    return n;
}
