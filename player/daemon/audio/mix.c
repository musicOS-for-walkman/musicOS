/* audio/mix.c - see mix.h.
 *
 * Stage 1 of ADR-0091: the output session is independent of the local engine.
 * The device is opened/closed at the session level (so a handover can roll
 * back on open failure), the thread only mixes and writes, and every source
 * has its own ring so one source stopping never stops the output.
 */
#define _GNU_SOURCE
#include "daemon/audio/mix.h"
#include "shared/log.h"

#include <libavutil/channel_layout.h>
#include <libswresample/swresample.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MIX_RING_MS 250
#define MIX_UNITY_Q20 (1 << 20)
/* Drift budget matches btsink: +-0.5%. */
#define MIX_DRIFT_MAX_PPM 5000

typedef struct {
    int32_t *buf;            /* interleaved, g_spec.channels per frame */
    size_t cap;              /* frames */
    size_t rd, count;        /* frames */
    int gain_q20;
    int flush_seq;           /* bumped by mix_source_flush(); aborts feeds */
    /* D3 resampling: feed rate -> session rate.  swr == NULL means the feed
     * already runs at the session rate (straight copy). */
    struct SwrContext *swr;
    int in_rate, in_channels;
    int drop_oldest;         /* realtime source: bound latency, never block */
    /* Drift control (external clocks only). */
    int drift_on;
    long drift_target;       /* session-rate frames to hold in the ring */
    /* Serialises mix_feed() for this source and keeps swr/scratch alive: the
     * resample must run outside g_mu (it allocates and can take milliseconds)
     * but still have a stable swr, and mix_close() frees swr after taking
     * this mutex.  Lock order is feed_mu -> g_mu; mix_close() takes feed_mu
     * *without* holding g_mu, so the two cannot deadlock. */
    pthread_mutex_t feed_mu;
    /* Drift correction requested by the mixer thread, applied by mix_feed()
     * under feed_mu (F-01). */
    int pending_ppm;
    int ppm_dirty;
    int32_t *scratch;        /* resample output, grown under feed_mu */
    size_t scratch_frames;   /* frames of capacity */
} MixSourceRing;

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;
static pthread_t g_thread;
static int g_running;        /* session open; guards everything below */
static OutputSpec g_spec;
static MixSourceRing g_src[MIX_SRC_COUNT];
static long g_write_errors;
/* D7 metering: per-chunk peaks on the (dBFS+60)/60 x100 scale, and the
 * overload latch (a clamp happened since the last mix_clip_take()). */
static atomic_int g_lvl_out;
static atomic_int g_lvl_src[MIX_SRC_COUNT];
static atomic_int g_clip_latch;
static MixTapSink g_tap_sink;
static void *g_tap_ctx;
static MixSfxSink g_sfx_sink;
static void *g_sfx_ctx;
static MixDspOps g_dsp_ops;
static void *g_dsp_ctx;

void mix_set_tap_sink(MixTapSink fn, void *ctx) { g_tap_sink = fn; g_tap_ctx = ctx; }
void mix_set_sfx_sink(MixSfxSink fn, void *ctx) { g_sfx_sink = fn; g_sfx_ctx = ctx; }
void mix_set_dsp_ops(const MixDspOps *ops, void *ctx) {
    if (ops) g_dsp_ops = *ops; else memset(&g_dsp_ops, 0, sizeof(g_dsp_ops));
    g_dsp_ctx = ctx;
}

static void *thread_main(void *arg);

static MixSourceRing *ring_of(MixSource src) {
    return (src < 0 || src >= MIX_SRC_COUNT) ? NULL : &g_src[src];
}
static size_t ring_channels(void) { return (size_t)g_spec.channels; }

/* D3: per-source feed-rate -> session-rate converter (straight copy when the
 * rates match).  Caller holds g_mu. */
static struct SwrContext *src_swr_open(MixSourceRing *r) {
    struct SwrContext *swr = NULL;
    AVChannelLayout in_ch = {0}, out_ch = {0};
    av_channel_layout_default(&in_ch, r->in_channels);
    av_channel_layout_default(&out_ch, g_spec.channels);
    int rc = swr_alloc_set_opts2(&swr, &out_ch, AV_SAMPLE_FMT_S32,
                                 (int)g_spec.rate,
                                 &in_ch, AV_SAMPLE_FMT_S32, r->in_rate,
                                 0, NULL);
    av_channel_layout_uninit(&in_ch);
    av_channel_layout_uninit(&out_ch);
    if (rc < 0 || !swr) {
        if (swr) swr_free(&swr);
        return NULL;
    }
    if (swr_init(swr) < 0) {
        swr_free(&swr);
        return NULL;
    }
    return swr;
}

static void src_swr_reset(MixSourceRing *r) {
    if (!r->swr) return;
    swr_free(&r->swr);
    r->swr = src_swr_open(r);
}

static void ring_push(MixSourceRing *r, const int32_t *pcm, size_t frames) {
    size_t ch = ring_channels();
    size_t wr = (r->rd + r->count) % r->cap;
    size_t first = r->cap - wr;
    if (first > frames) first = frames;
    memcpy(&r->buf[wr * ch], pcm, first * ch * sizeof(int32_t));
    if (frames > first)
        memcpy(r->buf, &pcm[first * ch], (frames - first) * ch * sizeof(int32_t));
    r->count += frames;
}

int mix_open(const OutputSpec *spec) {
    if (!spec || spec->channels < 1 || spec->rate == 0) return -1;
    pthread_mutex_lock(&g_mu);
    if (g_running) { pthread_mutex_unlock(&g_mu); return -1; }

    OutputSpec opened = *spec;
    if (audio_out_ops.open(&opened) != 0) {
        pthread_mutex_unlock(&g_mu);
        LOG_I("mix", "output open failed (%u Hz/%d ch/%d)\n",
              spec->rate, spec->channels, spec->bits);
        return -1;
    }
    g_spec = opened;
    size_t ch = ring_channels();
    size_t cap = (size_t)g_spec.rate * MIX_RING_MS / 1000;
    if (cap < 4096) cap = 4096;
    for (int s = 0; s < MIX_SRC_COUNT; s++) {
        MixSourceRing *r = &g_src[s];
        r->buf = (int32_t *)calloc(cap * ch, sizeof(int32_t));
        if (!r->buf) {
            for (int t = 0; t < s; t++) {
                free(g_src[t].buf);
                g_src[t].buf = NULL;
                pthread_mutex_destroy(&g_src[t].feed_mu);
            }
            audio_out_ops.close(0);
            pthread_mutex_unlock(&g_mu);
            LOG_I("mix", "ring alloc failed\n");
            return -1;
        }
        r->cap = cap;
        r->rd = 0;
        r->count = 0;
        r->gain_q20 = MIX_UNITY_Q20;
        r->flush_seq = 0;
        /* Sources run at the session rate until mix_source_config() says
         * otherwise; the realtime external source bounds its latency by
         * dropping oldest instead of blocking its capture path. */
        r->swr = NULL;
        r->in_rate = (int)g_spec.rate;
        r->in_channels = g_spec.channels;
        r->drop_oldest = (s == MIX_SRC_EXTERNAL);
        r->drift_on = 0;
        r->drift_target = 0;
        r->pending_ppm = 0;
        r->ppm_dirty = 0;
        pthread_mutex_init(&r->feed_mu, NULL);
        r->scratch = NULL;
        r->scratch_frames = 0;
    }
    g_write_errors = 0;
    g_running = 1;
    if (pthread_create(&g_thread, NULL, thread_main, NULL) != 0) {
        g_running = 0;
        for (int s = 0; s < MIX_SRC_COUNT; s++) {
            free(g_src[s].buf);
            g_src[s].buf = NULL;
            pthread_mutex_destroy(&g_src[s].feed_mu);
        }
        audio_out_ops.close(0);
        pthread_mutex_unlock(&g_mu);
        LOG_I("mix", "thread create failed\n");
        return -1;
    }
    LOG_I("mix", "open %u Hz/%d ch/%d\n",
          g_spec.rate, g_spec.channels, g_spec.bits);
    pthread_mutex_unlock(&g_mu);
    return 0;
}

void mix_close(void) {
    pthread_mutex_lock(&g_mu);
    if (!g_running) { pthread_mutex_unlock(&g_mu); return; }
    g_running = 0;
    pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_mu);
    pthread_join(g_thread, NULL);
    /* The mixer thread is joined and g_running is clear, so the only possible
     * user left is a feed that grabbed feed_mu before we got here.  Wait it
     * out, then release the buffers without g_mu (lock order feed_mu -> g_mu;
     * holding g_mu while waiting for feed_mu would deadlock a live feed). */
    for (int s = 0; s < MIX_SRC_COUNT; s++) {
        MixSourceRing *r = &g_src[s];
        pthread_mutex_lock(&r->feed_mu);
        free(r->buf);
        r->buf = NULL;
        if (r->swr) { swr_free(&r->swr); r->swr = NULL; }
        free(r->scratch);
        r->scratch = NULL;
        r->scratch_frames = 0;
        pthread_mutex_unlock(&r->feed_mu);
        pthread_mutex_destroy(&r->feed_mu);
    }
    audio_out_ops.close(0);
    LOG_I("mix", "close\n");
}

int mix_is_open(void) {
    pthread_mutex_lock(&g_mu);
    int v = g_running;
    pthread_mutex_unlock(&g_mu);
    return v;
}

/* Grow the resample scratch to hold `frames` session-rate frames.  Called
 * with feed_mu held and g_mu released: realloc under the ring lock would stall
 * the mixer thread for the duration of the allocator (2026-11-24 review
 * AUD-06). */
static int scratch_reserve(MixSourceRing *r, size_t frames, size_t ch) {
    if (r->scratch && r->scratch_frames >= frames) return 0;
    size_t want = frames + frames / 4 + 64;
    int32_t *p = (int32_t *)realloc(r->scratch, want * ch * sizeof(int32_t));
    if (!p) return -1;
    r->scratch = p;
    r->scratch_frames = want;
    return 0;
}

int mix_feed(MixSource src, const int32_t *pcm, size_t frames) {
    MixSourceRing *r = ring_of(src);
    if (!r || !pcm) return -1;

    pthread_mutex_lock(&r->feed_mu);
    pthread_mutex_lock(&g_mu);
    if (!g_running) {
        pthread_mutex_unlock(&g_mu);
        pthread_mutex_unlock(&r->feed_mu);
        return -1;
    }
    int my_flush = r->flush_seq;
    size_t ch = ring_channels();
    /* Only the local source applies backpressure (it waits on g_cv when the
     * ring is full); the realtime external source always drops. */
    int may_block = !r->drop_oldest;
    struct SwrContext *swr = r->swr;
    int ppm = r->pending_ppm;
    int have_ppm = r->ppm_dirty;
    if (have_ppm) r->ppm_dirty = 0;
    pthread_mutex_unlock(&g_mu);

    /* D3: convert the feed to session-rate scratch first (straight copy at
     * equal rates).  The resample runs without g_mu so a slow conversion
     * cannot delay the mixer thread. */
    const int32_t *in = pcm;
    size_t out_frames = frames;
    int32_t *handoff = NULL;
    if (swr) {
        /* Drift correction is computed by the mixer thread but applied here,
         * under feed_mu: swr_set_compensation() mutates the converter
         * (2026-11-26 review F-01). */
        if (have_ppm) swr_set_compensation(swr, ppm, 1000000);
        int need = swr_get_out_samples(swr, (int)frames) + 32;
        if (need < 1) need = (int)frames + 32;
        if (scratch_reserve(r, (size_t)need, ch) != 0) {
            pthread_mutex_unlock(&r->feed_mu);
            return -1;
        }
        uint8_t *outp = (uint8_t *)r->scratch;
        const uint8_t *inp = (const uint8_t *)pcm;
        int got = swr_convert(swr, &outp, need, &inp, (int)frames);
        if (got < 0) {
            pthread_mutex_unlock(&r->feed_mu);
            return -1;
        }
        out_frames = (size_t)got;
        in = r->scratch;
        if (may_block) {
            /* The push below can wait for ring space, and it must not hold
             * feed_mu while it does (see below); r->scratch is realloc()ed
             * under feed_mu, so hand the converted frames over in a private
             * block instead of dereferencing it unlocked. */
            handoff = (int32_t *)malloc(out_frames * ch * sizeof(int32_t));
            if (!handoff) {
                pthread_mutex_unlock(&r->feed_mu);
                return -1;
            }
            memcpy(handoff, r->scratch, out_frames * ch * sizeof(int32_t));
            in = handoff;
        }
    }
    /* A feed that may sleep on g_cv must not hold feed_mu: mix_source_flush()
     * and mix_source_drain() take feed_mu -> g_mu, so a blocked feed holding
     * feed_mu would deadlock against a seek/pause/stop (2026-11-26 F-01). */
    if (may_block) pthread_mutex_unlock(&r->feed_mu);

    /* Push the converted frames honouring the source's backpressure policy:
     * local blocks (the writer is paced by the output), the realtime external
     * source drops oldest frames to bound latency. */
    size_t done = 0;
    int rc = (int)frames;
    pthread_mutex_lock(&g_mu);
    while (done < out_frames) {
        if (!g_running) {
            rc = -1;
            goto out;
        }
        if (r->flush_seq != my_flush) {
            rc = -2;
            goto out;
        }
        if (r->count >= r->cap) {
            if (r->drop_oldest) {
                size_t want = out_frames - done < r->cap ? out_frames - done : r->cap;
                if (r->count > r->cap - want) {
                    size_t over = r->count - (r->cap - want);
                    r->rd = (r->rd + over) % r->cap;
                    r->count -= over;
                }
            } else {
                while (r->count >= r->cap && g_running && r->flush_seq == my_flush)
                    pthread_cond_wait(&g_cv, &g_mu);
                continue;
            }
        }
        size_t space = r->cap - r->count;
        size_t take = out_frames - done < space ? out_frames - done : space;
        ring_push(r, in + done * ch, take);
        done += take;
        pthread_cond_broadcast(&g_cv);   /* wake the mixer */
    }
out:
    pthread_mutex_unlock(&g_mu);
    if (!may_block) pthread_mutex_unlock(&r->feed_mu);
    free(handoff);
    return rc;
}

void mix_source_flush(MixSource src) {
    MixSourceRing *r = ring_of(src);
    if (!r) return;
    /* swr is owned by feed_mu: freeing it under g_mu alone raced a live
     * swr_convert() in mix_feed() (heap UAF, 2026-11-26 review F-01).  Lock
     * order is feed_mu -> g_mu, and no feed ever waits for ring space while
     * holding feed_mu, so this cannot deadlock. */
    pthread_mutex_lock(&r->feed_mu);
    pthread_mutex_lock(&g_mu);
    if (g_running) {
        r->flush_seq++;
        r->rd = 0;
        r->count = 0;
        r->pending_ppm = 0;
        r->ppm_dirty = 0;
        src_swr_reset(r);      /* conversion state starts clean again */
        pthread_cond_broadcast(&g_cv);   /* wake blocked feeds */
    }
    pthread_mutex_unlock(&g_mu);
    pthread_mutex_unlock(&r->feed_mu);
}

int mix_source_drain(MixSource src, int timeout_ms) {
    MixSourceRing *r = ring_of(src);
    if (!r) return -1;
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += timeout_ms / 1000;
    ts.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
    if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
    for (;;) {
        /* Wait for the ring to empty while holding only g_mu. */
        pthread_mutex_lock(&g_mu);
        while (g_running && r->count > 0) {
            if (pthread_cond_timedwait(&g_cv, &g_mu, &ts) != 0) {
                int left = (int)r->count;
                pthread_mutex_unlock(&g_mu);
                LOG_I("mix", "src %d drain timeout, %d frames left\n",
                      (int)src, left);
                return -1;
            }
        }
        if (!g_running) { pthread_mutex_unlock(&g_mu); return -1; }
        int have_swr = r->swr != NULL;
        pthread_mutex_unlock(&g_mu);
        if (!have_swr) break;
        /* Review round 2 P2: the ring can empty while the resampler still
         * holds a recoverable tail - flush it out and let it play too.  swr is
         * owned by feed_mu (F-01); the sleep above never held it. */
        pthread_mutex_lock(&r->feed_mu);
        pthread_mutex_lock(&g_mu);
        if (!r->swr || !g_running) {
            pthread_mutex_unlock(&g_mu);
            pthread_mutex_unlock(&r->feed_mu);
            break;
        }
        int32_t tail[256 * 2];
        uint8_t *outp = (uint8_t *)tail;
        int got = swr_convert(r->swr, &outp, 256, NULL, 0);
        if (got <= 0) {
            pthread_mutex_unlock(&g_mu);
            pthread_mutex_unlock(&r->feed_mu);
            break;
        }
        ring_push(r, tail, (size_t)got);
        pthread_cond_broadcast(&g_cv);
        pthread_mutex_unlock(&g_mu);
        pthread_mutex_unlock(&r->feed_mu);
    }
    return 0;
}

int mix_source_config(MixSource src, int rate, int channels) {
    MixSourceRing *r = ring_of(src);
    if (!r || rate <= 0 || channels < 1 || channels > 2) return -1;
    /* feed_mu first: a feed in flight is using r->swr, and the lock order is
     * feed_mu -> g_mu everywhere (2026-11-24 review AUD-06). */
    pthread_mutex_lock(&r->feed_mu);
    pthread_mutex_lock(&g_mu);
    if (!g_running) {
        pthread_mutex_unlock(&g_mu);
        pthread_mutex_unlock(&r->feed_mu);
        return -1;
    }
    int same = r->in_rate == rate && r->in_channels == channels;
    if (same) {
        pthread_mutex_unlock(&g_mu);
        pthread_mutex_unlock(&r->feed_mu);
        return 0;
    }
    r->in_rate = rate;
    r->in_channels = channels;
    r->flush_seq++;
    r->rd = 0;
    r->count = 0;
    if (r->swr) { swr_free(&r->swr); r->swr = NULL; }
    /* Equal-rate sources still get a resampler when drift correction is on:
     * an external clock drifts against the codec at the same nominal rate
     * (2026-11-19 review P1-8). */
    if (rate != (int)g_spec.rate || channels != g_spec.channels || r->drift_on) {
        r->swr = src_swr_open(r);
        if (!r->swr) {
            pthread_mutex_unlock(&g_mu);
            pthread_mutex_unlock(&r->feed_mu);
            LOG_I("mix", "src %d resampler open failed (%d Hz/%d ch)\n",
                  (int)src, rate, channels);
            return -1;
        }
    }
    pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_mu);
    pthread_mutex_unlock(&r->feed_mu);
    LOG_I("mix", "src %d configured %d Hz/%d ch\n", (int)src, rate, channels);
    return 0;
}

void mix_source_drift_enable(MixSource src, int target_ms) {
    MixSourceRing *r = ring_of(src);
    if (!r) return;
    pthread_mutex_lock(&r->feed_mu);
    pthread_mutex_lock(&g_mu);
    r->drift_on = target_ms > 0;
    r->drift_target = (long)g_spec.rate * target_ms / 1000;
    if (r->drift_on && !r->swr && g_running) {
        /* Equal nominal rate still needs a variable-ratio resampler to steer
         * an external clock (review P1-8). */
        r->swr = src_swr_open(r);
    }
    if (r->swr) swr_set_compensation(r->swr, 0, 1000000);
    r->pending_ppm = 0;
    r->ppm_dirty = 0;
    pthread_mutex_unlock(&g_mu);
    pthread_mutex_unlock(&r->feed_mu);
}

void mix_source_gain_set(MixSource src, int gain_q20) {
    MixSourceRing *r = ring_of(src);
    if (!r) return;
    if (gain_q20 < 1) gain_q20 = 1;
    if (gain_q20 > MIX_UNITY_Q20) gain_q20 = MIX_UNITY_Q20;
    pthread_mutex_lock(&g_mu);
    r->gain_q20 = gain_q20;
    pthread_mutex_unlock(&g_mu);
}

long mix_source_delay(MixSource src) {
    MixSourceRing *r = ring_of(src);
    if (!r) return 0;
    pthread_mutex_lock(&g_mu);
    long v = (long)r->count;
    pthread_mutex_unlock(&g_mu);
    return v;
}

int mix_session_rate(void) {
    pthread_mutex_lock(&g_mu);
    int v = (int)g_spec.rate;
    pthread_mutex_unlock(&g_mu);
    return v;
}

long mix_xruns(void) {
    pthread_mutex_lock(&g_mu);
    long v = g_write_errors;
    pthread_mutex_unlock(&g_mu);
    if (audio_out_ops.xruns) v += audio_out_ops.xruns();
    return v;
}

/* D7 metering points (UI polls these; see mix.h). */
int mix_level_out(void) { return atomic_load(&g_lvl_out); }
int mix_level_src(MixSource src) {
    return (src < 0 || src >= MIX_SRC_COUNT) ? 0 : atomic_load(&g_lvl_src[src]);
}
int mix_clip_take(void) { return atomic_exchange(&g_clip_latch, 0); }

/* (dBFS+60)/60 x100 - the scale every existing meter uses (HW-04r).  The
 * peak stays 64-bit end to end: |INT32_MIN| does not fit in int32, and the
 * old narrowing wrapped it back to a negative "silence" (review r3 P2). */
static int peak_to_level(int64_t peak) {
    if (peak <= 0) return 0;
    double db = 20.0 * log10((double)peak / 2147483648.0);
    if (db < -60.0) return 0;
    if (db > 0.0) db = 0.0;
    return (int)((db + 60.0) / 60.0 * 100.0);
}

/* Sum one chunk from every source's ring head into out (Q20 gain,
 * saturating).  Caller holds g_mu and has computed take[]; the ring cursors
 * are advanced separately so the maths is testable in isolation.  Peaks feed
 * the D7 metering points: per-source post-gain, output post-clamp. */
static int sum_chunk(int32_t *out, const size_t *take, size_t n) {
    size_t ch = ring_channels();
    memset(out, 0, n * ch * sizeof(int32_t));
    int64_t peak_src[MIX_SRC_COUNT] = { 0, 0 };
    int clipped = 0;
    for (int s = 0; s < MIX_SRC_COUNT; s++) {
        MixSourceRing *r = &g_src[s];
        int gain = r->gain_q20;
        for (size_t i = 0; i < take[s]; i++) {
            size_t idx = (r->rd + i) % r->cap;
            for (size_t c = 0; c < ch; c++) {
                int64_t v = r->buf[idx * ch + c];
                if (gain != MIX_UNITY_Q20)
                    v = (v * gain + (1LL << 19)) >> 20;
                int64_t a = v < 0 ? -v : v;
                if (a > peak_src[s]) peak_src[s] = a;
                v += out[i * ch + c];
                if (v > INT32_MAX) { v = INT32_MAX; clipped = 1; }
                if (v < INT32_MIN) { v = INT32_MIN; clipped = 1; }
                out[i * ch + c] = (int32_t)v;
            }
        }
    }
    int64_t peak_out = 0;
    for (size_t i = 0; i < n * ch; i++) {
        int32_t v = out[i];
        /* 64-bit abs: -INT32_MIN is not representable in int32 (UBSan). */
        int64_t a = v < 0 ? -(int64_t)v : (int64_t)v;
        if (a > peak_out) peak_out = a;
    }
    atomic_store(&g_lvl_out, peak_to_level(peak_out));
    for (int s = 0; s < MIX_SRC_COUNT; s++)
        atomic_store(&g_lvl_src[s], peak_to_level(peak_src[s]));
    if (clipped) atomic_store(&g_clip_latch, 1);
    return clipped;
}

static void *thread_main(void *arg) {
    (void)arg;
    size_t ch = ring_channels();
    size_t chunk = (size_t)g_spec.rate / 100;   /* 10 ms, like the writer */
    if (chunk < 256) chunk = 256;
    size_t dsp_cap = chunk + 4096u;
    int32_t *out = (int32_t *)calloc(chunk * ch, sizeof(int32_t));
    int32_t *dsp_out = g_dsp_ops.process ? (int32_t *)calloc(dsp_cap * ch, sizeof(int32_t)) : NULL;
    if (!out) { free(dsp_out); return NULL; }
    if (g_dsp_ops.on_open) g_dsp_ops.on_open(g_dsp_ctx, (int)g_spec.rate, (int)ch);
    int started = 0;

    for (;;) {
        size_t take[MIX_SRC_COUNT] = { 0, 0 };
        size_t n = 0;
        pthread_mutex_lock(&g_mu);
        for (;;) {
            if (!g_running) {
                pthread_mutex_unlock(&g_mu);
                if (g_dsp_ops.on_close) g_dsp_ops.on_close(g_dsp_ctx);
                free(dsp_out); free(out);
                return NULL;
            }
            n = 0;
            for (int s = 0; s < MIX_SRC_COUNT; s++) {
                take[s] = g_src[s].count < chunk ? g_src[s].count : chunk;
                if (take[s] > n) n = take[s];
            }
            if (n > 0) break;
            pthread_cond_wait(&g_cv, &g_mu);   /* no data: write nothing */
        }
        /* Sum each source (Q20 gain, saturating) into the chunk. */
        int clipped = sum_chunk(out, take, n);
        int rate = (int)g_spec.rate;
        for (int s = 0; s < MIX_SRC_COUNT; s++) {
            MixSourceRing *r = &g_src[s];
            r->rd = (r->rd + take[s]) % r->cap;
            r->count -= take[s];
            /* Drift control (external clocks): hold this source's ring at the
             * target watermark by nudging its resampler, clamped to the
             * +-0.5% budget (the btsink rule).  Sign per the libswresample
             * probe (2026-11-19 review P1-8): positive compensation emits
             * MORE output per input, so a too-full ring must get negative
             * compensation - the first version fed back the wrong way. */
            if (r->drift_on && r->swr) {
                long err = (long)r->count - r->drift_target;
                /* ARM32 long is 32-bit: err x 250000 overflows before the
                 * divide (empty 96k ring = 3.6e9), flipping the sign - widen
                 * first (2026-11-19 review round 2, P1). */
                long long ppm64 =
                    -(long long)err * 250000 /
                    (r->in_rate > 0 ? r->in_rate : 48000);
                long ppm = (long)ppm64;
                if (ppm > MIX_DRIFT_MAX_PPM) ppm = MIX_DRIFT_MAX_PPM;
                if (ppm < -MIX_DRIFT_MAX_PPM) ppm = -MIX_DRIFT_MAX_PPM;
                /* Record it only: swr belongs to feed_mu and is mutated by
                 * mix_feed() right before swr_convert() (F-01). */
                r->pending_ppm = (int)ppm;
                r->ppm_dirty = 1;
            }
        }
        pthread_cond_broadcast(&g_cv);   /* feeds waiting for ring space */
        pthread_mutex_unlock(&g_mu);

        int32_t *play_buf = out;
        size_t play_n = n;
        if (g_dsp_ops.process && dsp_out && n > 0) {
            play_n = g_dsp_ops.process(g_dsp_ctx, out, n, dsp_out, dsp_cap);
            play_buf = dsp_out;
        }
        MixTapSink tap = g_tap_sink;
        if (tap && play_n > 0) tap(g_tap_ctx, play_buf, play_n, (int)ch, rate, clipped);
        MixSfxSink sfx = g_sfx_sink;
        if (sfx && play_n > 0) sfx(g_sfx_ctx, play_buf, play_n, rate, (int)ch);

        if (!started && play_n > 0) { (void)audio_out_ops.start(); started = 1; }
        size_t done = 0;
        while (done < play_n) {
            ssize_t w = audio_out_ops.write(play_buf + done * ch, play_n - done);
            if (w < 0) {
                pthread_mutex_lock(&g_mu);
                g_write_errors++;
                pthread_mutex_unlock(&g_mu);
                LOG_I("mix", "write error, dropping %zu frames\n", n - done);
                break;
            }
            if (w == 0) break;   /* stopping */
            done += (size_t)w;
        }
    }
}
