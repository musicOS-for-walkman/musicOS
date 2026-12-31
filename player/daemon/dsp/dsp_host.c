/* daemon/dsp/dsp_host.c - real-time audio-thread DSP host & fallback engine (RFC-0004).
 *
 * Strictly real-time safe on writer_thread:
 *   - Zero JSON parsing, zero disk I/O, zero control-plane IPC.
 *   - Narrow g_dsp_rt_mu only protects active/retired DspDataSession handoff
 *     and DspSpecCache reads.
 *   - Any single 50 ms watchdog timeout, POLLHUP, provider error, or frozen-spec
 *     violation IMMEDIATELY retires the active session (never reusing its SHM)
 *     and falls back seamlessly to dry passthrough (1x) or lazy libswresample
 *     plain upsampling (rate_ratio > 1).
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "daemon/dsp/dsp_internal.h"
#include "shared/log.h"

#include <libavutil/channel_layout.h>
#include <libswresample/swresample.h>

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct {
    pthread_mutex_t mu;
    DspSpecCache spec_cache;
    DspDataSession *active;
    DspDataSession *retired[DSP_RETIRED_MAX];
    int retired_count;
    uint32_t last_fault_sid;
    unsigned fault_count;

    /* Stream-local state owned by writer_thread between open/close. */
    int stream_open;
    int src_rate;
    int out_rate;
    int rate_ratio;
    int channels;
    char route[16];
    int in_fallback;
    int need_reset;
    int was_wet;
    int xfade_rem;
    int xfade_total;
    int xfade_to_wet;
    size_t pending_in_count;
    uint32_t latency_frames;
    struct SwrContext *fallback_swr;
    int32_t pending_in[MUSICOS_DSP_MAX_FRAMES * 2u];
    int32_t dry_scratch[MUSICOS_DSP_MAX_FRAMES * 2u];
} DspHostRt;

static DspHostRt g_rt = {
    .mu = PTHREAD_MUTEX_INITIALIZER,
};

void dsp_host_destroy_session(DspDataSession *s) {
    if (!s) return;
    if (s->data_fd >= 0) close(s->data_fd);
    dsp_shm_unmap(&s->shm);
    free(s);
}

void dsp_host_reset_globals(void) {
    pthread_mutex_lock(&g_rt.mu);
    DspDataSession *a = g_rt.active;
    g_rt.active = NULL;
    DspDataSession *reap[DSP_RETIRED_MAX];
    int rc = g_rt.retired_count;
    for (int i = 0; i < rc; i++) {
        reap[i] = g_rt.retired[i];
        g_rt.retired[i] = NULL;
    }
    g_rt.retired_count = 0;
    memset(&g_rt.spec_cache, 0, sizeof(g_rt.spec_cache));
    g_rt.last_fault_sid = 0u;
    g_rt.fault_count = 0u;
    g_rt.pending_in_count = 0u;
    g_rt.latency_frames = 0u;
    g_rt.in_fallback = 0;
    pthread_mutex_unlock(&g_rt.mu);

    dsp_host_destroy_session(a);
    for (int i = 0; i < rc; i++) dsp_host_destroy_session(reap[i]);
}

void dsp_host_update_spec_cache(const DspSpecCache *cache) {
    if (!cache) return;
    pthread_mutex_lock(&g_rt.mu);
    g_rt.spec_cache = *cache;
    pthread_mutex_unlock(&g_rt.mu);
}

static void queue_retired_locked(DspDataSession *s) {
    if (!s) return;
    s->retired = 1;
    if (g_rt.retired_count < DSP_RETIRED_MAX) {
        g_rt.retired[g_rt.retired_count++] = s;
    } else {
        /* Extreme fallback if supervisor is completely wedged. */
        dsp_host_destroy_session(s);
    }
}

void dsp_host_publish_session(DspDataSession *sess) {
    DspDataSession *old = NULL;
    pthread_mutex_lock(&g_rt.mu);
    old = g_rt.active;
    g_rt.active = sess;
    if (sess) {
        g_rt.latency_frames = sess->latency_frames;
        g_rt.need_reset = 1;
    } else {
        g_rt.latency_frames = 0u;
    }
    pthread_mutex_unlock(&g_rt.mu);
    if (old) dsp_host_destroy_session(old);
}

DspDataSession *dsp_host_take_active_session(void) {
    pthread_mutex_lock(&g_rt.mu);
    DspDataSession *s = g_rt.active;
    g_rt.active = NULL;
    g_rt.latency_frames = 0u;
    pthread_mutex_unlock(&g_rt.mu);
    return s;
}

int dsp_host_pop_retired_sessions(DspDataSession **out, int max_out) {
    int n = 0;
    pthread_mutex_lock(&g_rt.mu);
    while (g_rt.retired_count > 0 && n < max_out) {
        out[n++] = g_rt.retired[--g_rt.retired_count];
        g_rt.retired[g_rt.retired_count] = NULL;
    }
    pthread_mutex_unlock(&g_rt.mu);
    return n;
}

static int effect_supports_rate(const int rate_count, const uint32_t *rates, int rate) {
    if (rate_count <= 0) return 1;
    for (int i = 0; i < rate_count; i++) {
        if ((int)rates[i] == rate) return 1;
    }
    return 0;
}

void dsp_host_query_output_spec(int src_rate, int channels, const char *route,
                                int *out_rate, int *rate_ratio,
                                int *promote_32bit) {
    int ratio = 1;
    int promote = 0;
    unsigned rbit = dsp_route_bit(route);

    pthread_mutex_lock(&g_rt.mu);
    const DspSpecCache *sc = &g_rt.spec_cache;
    if (sc->enabled && sc->has_provider && channels == 2 && src_rate > 0 &&
        (!(rbit & (DSP_ROUTE_MIX | DSP_ROUTE_USBDAC | DSP_ROUTE_BTSINK)) ||
         (sc->extra_route_mask & rbit) != 0u)) {
        int any_active = 0;
        for (int i = 0; i < sc->effect_count; i++) {
            if (!sc->effects[i].enabled) continue;
            if ((sc->effects[i].route_mask & rbit) == 0u) continue;
            if (!effect_supports_rate(sc->effects[i].rate_count,
                                      sc->effects[i].supported_rates, src_rate))
                continue;
            any_active = 1;
            if (sc->effects[i].changes_output_rate &&
                (rbit == DSP_ROUTE_WIRED || rbit == DSP_ROUTE_SIM)) {
                for (int j = 0; j < sc->effects[i].ratio_count; j++) {
                    if ((int)sc->effects[i].rate_ratios[j].rate == src_rate) {
                        int cand = (int)sc->effects[i].rate_ratios[j].ratio;
                        if (cand > ratio && (long long)src_rate * cand <= 192000LL)
                            ratio = cand;
                    }
                }
            }
        }
        if (any_active && (rbit == DSP_ROUTE_WIRED || rbit == DSP_ROUTE_SIM))
            promote = 1;
    }
    pthread_mutex_unlock(&g_rt.mu);

    if (out_rate) *out_rate = src_rate * ratio;
    if (rate_ratio) *rate_ratio = ratio;
    if (promote_32bit) *promote_32bit = promote;
}

static void free_fallback_swr(void) {
    if (g_rt.fallback_swr) swr_free(&g_rt.fallback_swr);
}

static int ensure_fallback_swr(void) {
    if (g_rt.fallback_swr) return 0;
    struct SwrContext *swr = NULL;
    AVChannelLayout ch = { 0 };
    av_channel_layout_default(&ch, g_rt.channels);
    int rc = swr_alloc_set_opts2(&swr, &ch, AV_SAMPLE_FMT_S32, g_rt.out_rate,
                                 &ch, AV_SAMPLE_FMT_S32, g_rt.src_rate, 0, NULL);
    av_channel_layout_uninit(&ch);
    if (rc < 0 || !swr || swr_init(swr) < 0) {
        if (swr) swr_free(&swr);
        return -1;
    }
    g_rt.fallback_swr = swr;
    return 0;
}

void dsp_host_stream_open(int src_rate, int out_rate, int rate_ratio,
                          int channels, const char *route) {
    free_fallback_swr();
    pthread_mutex_lock(&g_rt.mu);
    g_rt.stream_open = 1;
    g_rt.src_rate = src_rate > 0 ? src_rate : 44100;
    g_rt.rate_ratio = (rate_ratio == 2 || rate_ratio == 4) ? rate_ratio : 1;
    g_rt.out_rate = out_rate > 0 ? out_rate : (g_rt.src_rate * g_rt.rate_ratio);
    g_rt.channels = channels > 0 ? channels : 2;
    snprintf(g_rt.route, sizeof(g_rt.route), "%s", route ? route : "wired");
    g_rt.pending_in_count = 0u;
    g_rt.in_fallback = 0;
    g_rt.need_reset = 1;
    g_rt.was_wet = 0;
    g_rt.xfade_rem = 0;
    g_rt.xfade_total = 0;
    g_rt.last_fault_sid = 0u;
    pthread_mutex_unlock(&g_rt.mu);

    dsp_supervisor_notify_stream_open(g_rt.src_rate, g_rt.out_rate,
                                      g_rt.rate_ratio, g_rt.channels, g_rt.route);
}

void dsp_host_stream_close_route(const char *route) {
    pthread_mutex_lock(&g_rt.mu);
    if (route && route[0] && (!g_rt.stream_open || strcmp(g_rt.route, route) != 0)) {
        pthread_mutex_unlock(&g_rt.mu);
        return;
    }
    g_rt.stream_open = 0; g_rt.pending_in_count = 0u;
    g_rt.latency_frames = 0u; g_rt.in_fallback = 0;
    pthread_mutex_unlock(&g_rt.mu);
    free_fallback_swr();
    dsp_supervisor_notify_stream_close();
}

void dsp_host_stream_close(void) { dsp_host_stream_close_route(NULL); }

int dsp_host_route_active(const char *route) {
    pthread_mutex_lock(&g_rt.mu);
    int act = g_rt.stream_open && (g_rt.active != NULL || g_rt.pending_in_count > 0u) &&
              (!route || !route[0] || strcmp(g_rt.route, route) == 0);
    pthread_mutex_unlock(&g_rt.mu);
    return act;
}

void dsp_host_on_discontinuity(void) {
    free_fallback_swr();
    pthread_mutex_lock(&g_rt.mu);
    g_rt.pending_in_count = 0u;
    g_rt.need_reset = 1;
    pthread_mutex_unlock(&g_rt.mu);
}

size_t dsp_host_pending_in_frames(void) {
    pthread_mutex_lock(&g_rt.mu); size_t n = g_rt.pending_in_count; pthread_mutex_unlock(&g_rt.mu);
    return n;
}
long dsp_host_provider_latency_frames(void) {
    pthread_mutex_lock(&g_rt.mu); long lat = (g_rt.active && !g_rt.in_fallback) ? (long)g_rt.latency_frames : 0L; pthread_mutex_unlock(&g_rt.mu);
    return lat;
}
uint32_t dsp_host_active_session_id(void) {
    pthread_mutex_lock(&g_rt.mu); uint32_t sid = g_rt.active ? g_rt.active->session_id : 0u; pthread_mutex_unlock(&g_rt.mu);
    return sid;
}
unsigned dsp_host_fault_count(void) {
    pthread_mutex_lock(&g_rt.mu); unsigned c = g_rt.fault_count; pthread_mutex_unlock(&g_rt.mu);
    return c;
}
int dsp_host_in_fallback(void) {
    pthread_mutex_lock(&g_rt.mu); int fb = g_rt.in_fallback; pthread_mutex_unlock(&g_rt.mu);
    return fb;
}

static size_t fallback_process_chunk(const int32_t *in, size_t in_frames,
                                     int32_t *out, size_t out_cap) {
    if (in_frames == 0 || out_cap == 0) return 0u;
    if (g_rt.rate_ratio == 1) {
        size_t n = in_frames < out_cap ? in_frames : out_cap;
        memcpy(out, in, n * (size_t)g_rt.channels * sizeof(int32_t));
        return n;
    }
    if (ensure_fallback_swr() == 0) {
        const uint8_t *inp = (const uint8_t *)in;
        uint8_t *outp = (uint8_t *)out;
        int got = swr_convert(g_rt.fallback_swr, &outp, (int)out_cap, &inp, (int)in_frames);
        if (got > 0) return (size_t)got;
        return 0u;
    }
    /* Last-resort zero-order hold if libswresample init ever fails. */
    size_t max_in = out_cap / (size_t)g_rt.rate_ratio;
    size_t n = in_frames < max_in ? in_frames : max_in;
    for (size_t i = 0; i < n; i++) {
        for (int k = 0; k < g_rt.rate_ratio; k++) {
            size_t oi = (i * (size_t)g_rt.rate_ratio + (size_t)k) * (size_t)g_rt.channels;
            for (int c = 0; c < g_rt.channels; c++)
                out[oi + (size_t)c] = in[i * (size_t)g_rt.channels + (size_t)c];
        }
    }
    return n * (size_t)g_rt.rate_ratio;
}

static void apply_1x_xfade(const int32_t *dry, int32_t *wet, size_t frames) {
    if (g_rt.rate_ratio != 1 || g_rt.xfade_rem <= 0 || g_rt.xfade_total <= 0) return;
    size_t n = frames < (size_t)g_rt.xfade_rem ? frames : (size_t)g_rt.xfade_rem;
    for (size_t i = 0; i < n; i++) {
        float progress = (float)(g_rt.xfade_total - g_rt.xfade_rem + (int)i + 1) /
                         (float)g_rt.xfade_total;
        float w = g_rt.xfade_to_wet ? progress : (1.0f - progress);
        float d = 1.0f - w;
        for (int c = 0; c < g_rt.channels; c++) {
            size_t idx = i * (size_t)g_rt.channels + (size_t)c;
            double v = (double)dry[idx] * (double)d + (double)wet[idx] * (double)w;
            if (v > INT32_MAX) v = INT32_MAX;
            else if (v < INT32_MIN) v = INT32_MIN;
            wet[idx] = (int32_t)llround(v);
        }
    }
    g_rt.xfade_rem -= (int)n;
}

/* Dispatch ONE exact block to the active session while holding g_rt.mu.
 * Returns out_frames (>0) on success, or -1 on ANY timeout/POLLHUP/protocol
 * error (in which case the session is IMMEDIATELY retired and never reused). */
static int dispatch_block_locked(DspDataSession *s, const int32_t *in,
                                 size_t frames, uint32_t flags,
                                 int32_t *out, size_t out_cap,
                                 uint32_t *fault_sid_out,
                                 const char **fault_reason_out) {
    void *shm_in = dsp_shm_in_buf(&s->shm);
    void *shm_out = dsp_shm_out_buf(&s->shm);
    if (!shm_in || !shm_out || frames == 0 ||
        frames * (size_t)s->rate_ratio > out_cap ||
        frames * (size_t)s->rate_ratio > s->max_frames) {
        return -1;
    }

    float gain = s->host_apply_headroom ? s->headroom_linear : 1.0f;
    dsp_pcm_s32_to_wire(in, shm_in, frames, s->channels, s->format, gain);

    DspBlockReq req;
    req.session_id = s->session_id;
    req.seq = ++s->seq;
    req.frames = (uint32_t)frames;
    req.flags = flags;
    req.param_gen = s->param_gen;

    int rc = dsp_doorbell_send_req(s->data_fd, &req);
    DspBlockRsp rsp;
    memset(&rsp, 0, sizeof(rsp));
    if (rc == 0)
        rc = dsp_doorbell_recv_rsp(s->data_fd, &rsp, DSP_BLOCK_WATCHDOG_MS);

    const char *reason = NULL;
    if (rc == -ETIMEDOUT) reason = "watchdog timeout";
    else if (rc == -EPIPE) reason = "provider exited";
    else if (rc != 0) reason = "doorbell error";
    else if (dsp_rsp_validate(&req, &rsp, s->rate_ratio, s->max_frames) != 0)
        reason = (rsp.status < 0) ? "provider error" : "frozen-spec violation";

    if (reason) {
        *fault_sid_out = s->session_id;
        *fault_reason_out = reason;
        g_rt.last_fault_sid = s->session_id;
        g_rt.fault_count++;
        g_rt.active = NULL;
        g_rt.latency_frames = 0u;
        g_rt.in_fallback = 1;
        queue_retired_locked(s);
        return -1;
    }

    int clipped = 0;
    dsp_pcm_wire_to_s32(shm_out, out, rsp.out_frames, s->channels, s->format, &clipped);
    s->latency_frames = rsp.latency_frames;
    g_rt.latency_frames = rsp.latency_frames;
    return (int)rsp.out_frames;
}

static int session_matches_stream(const DspDataSession *s) {
    if (!s || s->retired) return 0;
    return (int)s->in_rate == g_rt.src_rate &&
           (int)s->out_rate == g_rt.out_rate &&
           (int)s->rate_ratio == g_rt.rate_ratio &&
           (int)s->channels == g_rt.channels;
}

int dsp_host_process(const int32_t *in, size_t in_frames,
                     int32_t *out, size_t out_cap, size_t *out_frames_out) {
    if (out_frames_out) *out_frames_out = 0u;
    if (!in || !out || in_frames == 0 || out_cap == 0) return 0;

    uint32_t fault_sid = 0u;
    const char *fault_reason = NULL;
    size_t produced = 0u;

    pthread_mutex_lock(&g_rt.mu);
    DspDataSession *s = g_rt.active;
    if (s && session_matches_stream(s) && s->session_id != g_rt.last_fault_sid) {
        if (g_rt.in_fallback) {
            /* Fresh session recovered after cold-start or fault: attach cleanly. */
            g_rt.in_fallback = 0;
            g_rt.need_reset = 1;
        }
        if (!g_rt.was_wet && g_rt.rate_ratio == 1) {
            g_rt.xfade_total = g_rt.out_rate / 100;
            if (g_rt.xfade_total < 64) g_rt.xfade_total = 64;
            g_rt.xfade_rem = g_rt.xfade_total;
            g_rt.xfade_to_wet = 1;
        }
        g_rt.was_wet = 1;

        if (s->fixed_block_frames > 0u) {
            /* Append into pending_in and dispatch exact fixed_block_frames blocks. */
            size_t in_off = 0u;
            while (in_off < in_frames) {
                size_t space = MUSICOS_DSP_MAX_FRAMES - g_rt.pending_in_count;
                size_t take = in_frames - in_off;
                if (take > space) take = space;
                memcpy(g_rt.pending_in + g_rt.pending_in_count * (size_t)g_rt.channels,
                       in + in_off * (size_t)g_rt.channels,
                       take * (size_t)g_rt.channels * sizeof(int32_t));
                g_rt.pending_in_count += take;
                in_off += take;

                while (g_rt.active && g_rt.pending_in_count >= s->fixed_block_frames) {
                    size_t need_out = (size_t)s->fixed_block_frames * (size_t)s->rate_ratio;
                    if (produced + need_out > out_cap) break;
                    uint32_t flags = g_rt.need_reset ? DSP_BLOCK_FLAG_RESET : 0u;
                    g_rt.need_reset = 0;
                    int got = dispatch_block_locked(s, g_rt.pending_in, s->fixed_block_frames,
                                                    flags, out + produced * (size_t)g_rt.channels,
                                                    out_cap - produced, &fault_sid, &fault_reason);
                    if (got < 0) {
                        /* Immediate fallback: drain pending_in + rest of in[]. */
                        size_t fb = fallback_process_chunk(g_rt.pending_in, g_rt.pending_in_count,
                                                           out + produced * (size_t)g_rt.channels,
                                                           out_cap - produced);
                        produced += fb;
                        g_rt.pending_in_count = 0u;
                        if (in_off < in_frames && produced < out_cap) {
                            produced += fallback_process_chunk(in + in_off * (size_t)g_rt.channels,
                                                               in_frames - in_off,
                                                               out + produced * (size_t)g_rt.channels,
                                                               out_cap - produced);
                            in_off = in_frames;
                        }
                        break;
                    }
                    if (g_rt.xfade_rem > 0)
                        apply_1x_xfade(g_rt.pending_in, out + produced * (size_t)g_rt.channels, (size_t)got);
                    produced += (size_t)got;
                    g_rt.pending_in_count -= s->fixed_block_frames;
                    if (g_rt.pending_in_count > 0u) {
                        memmove(g_rt.pending_in,
                                g_rt.pending_in + (size_t)s->fixed_block_frames * (size_t)g_rt.channels,
                                g_rt.pending_in_count * (size_t)g_rt.channels * sizeof(int32_t));
                    }
                }
            }
        } else {
            /* Flexible block sizing: process directly in bounded chunks. */
            size_t max_in = s->max_frames / s->rate_ratio;
            if (max_in == 0u) max_in = 1u;
            size_t off = 0u;
            while (off < in_frames && produced < out_cap) {
                size_t chunk = in_frames - off;
                if (chunk > max_in) chunk = max_in;
                size_t max_out_in = (out_cap - produced) / (size_t)s->rate_ratio;
                if (chunk > max_out_in) chunk = max_out_in;
                if (chunk == 0u) break;
                uint32_t flags = g_rt.need_reset ? DSP_BLOCK_FLAG_RESET : 0u;
                g_rt.need_reset = 0;
                int got = dispatch_block_locked(s, in + off * (size_t)g_rt.channels, chunk,
                                                flags, out + produced * (size_t)g_rt.channels,
                                                out_cap - produced, &fault_sid, &fault_reason);
                if (got < 0) {
                    produced += fallback_process_chunk(in + off * (size_t)g_rt.channels,
                                                       in_frames - off,
                                                       out + produced * (size_t)g_rt.channels,
                                                       out_cap - produced);
                    break;
                }
                if (g_rt.xfade_rem > 0)
                    apply_1x_xfade(in + off * (size_t)g_rt.channels,
                                   out + produced * (size_t)g_rt.channels, (size_t)got);
                produced += (size_t)got;
                off += chunk;
            }
        }
    } else {
        /* No live session yet (disabled, cold-starting, or fault fallback). */
        if (g_rt.pending_in_count > 0u) {
            produced += fallback_process_chunk(g_rt.pending_in, g_rt.pending_in_count,
                                               out, out_cap);
            g_rt.pending_in_count = 0u;
        }
        if (produced < out_cap) {
            produced += fallback_process_chunk(in, in_frames,
                                               out + produced * (size_t)g_rt.channels,
                                               out_cap - produced);
        }
        g_rt.was_wet = 0;
    }
    pthread_mutex_unlock(&g_rt.mu);

    if (fault_sid != 0u && fault_reason)
        dsp_supervisor_notify_fault(fault_sid, fault_reason);
    if (out_frames_out) *out_frames_out = produced;
    return 0;
}

int dsp_host_eof_flush(int32_t *out, size_t out_cap, size_t *out_frames_out) {
    if (out_frames_out) *out_frames_out = 0u;
    if (!out || out_cap == 0) return 0;

    uint32_t fault_sid = 0u;
    const char *fault_reason = NULL;
    size_t produced = 0u;

    pthread_mutex_lock(&g_rt.mu);
    DspDataSession *s = g_rt.active;
    if (g_rt.pending_in_count > 0u) {
        size_t real_in = g_rt.pending_in_count;
        size_t exact_out = real_in * (size_t)g_rt.rate_ratio;
        if (exact_out > out_cap) exact_out = out_cap;

        if (s && session_matches_stream(s) && s->fixed_block_frames > 0u &&
            s->fixed_block_frames <= MUSICOS_DSP_MAX_FRAMES &&
            (size_t)s->fixed_block_frames * (size_t)s->rate_ratio <= out_cap) {
            /* Zero-pad tail to exact fixed_block_frames, run 1 block, then trim
             * to exact_out = real_in * rate_ratio to preserve track duration. */
            if (real_in < s->fixed_block_frames) {
                memset(g_rt.pending_in + real_in * (size_t)g_rt.channels, 0,
                       ((size_t)s->fixed_block_frames - real_in) *
                       (size_t)g_rt.channels * sizeof(int32_t));
            }
            uint32_t flags = g_rt.need_reset ? DSP_BLOCK_FLAG_RESET : 0u;
            g_rt.need_reset = 0;
            int got = dispatch_block_locked(s, g_rt.pending_in, s->fixed_block_frames,
                                            flags, out, out_cap, &fault_sid, &fault_reason);
            if (got >= 0) {
                produced = exact_out;
            } else {
                produced = fallback_process_chunk(g_rt.pending_in, real_in, out, exact_out);
            }
        } else {
            produced = fallback_process_chunk(g_rt.pending_in, real_in, out, out_cap);
        }
        g_rt.pending_in_count = 0u;
    }

    /* Optional bounded EOF drain (<= 100 ms) when provider declares algorithmic latency. */
    s = g_rt.active;
    if (s && session_matches_stream(s) && s->supports_drain && s->latency_frames > 0u &&
        s->fixed_block_frames == 0u && produced < out_cap) {
        size_t drain_out = s->latency_frames;
        size_t cap100ms = (size_t)(g_rt.out_rate / 10);
        if (drain_out > cap100ms) drain_out = cap100ms;
        size_t drain_in = drain_out / (size_t)s->rate_ratio;
        if (drain_in > s->max_frames / s->rate_ratio) drain_in = s->max_frames / s->rate_ratio;
        if (drain_in * (size_t)s->rate_ratio > out_cap - produced)
            drain_in = (out_cap - produced) / (size_t)s->rate_ratio;
        if (drain_in > 0u && drain_in <= MUSICOS_DSP_MAX_FRAMES) {
            memset(g_rt.dry_scratch, 0, drain_in * (size_t)g_rt.channels * sizeof(int32_t));
            int got = dispatch_block_locked(s, g_rt.dry_scratch, drain_in, DSP_BLOCK_FLAG_DRAIN,
                                            out + produced * (size_t)g_rt.channels,
                                            out_cap - produced, &fault_sid, &fault_reason);
            if (got > 0) produced += (size_t)got;
        }
    }

    if (g_rt.fallback_swr && produced < out_cap) {
        uint8_t *outp = (uint8_t *)(out + produced * (size_t)g_rt.channels);
        int got = swr_convert(g_rt.fallback_swr, &outp, (int)(out_cap - produced), NULL, 0);
        if (got > 0) produced += (size_t)got;
    }
    pthread_mutex_unlock(&g_rt.mu);

    if (fault_sid != 0u && fault_reason)
        dsp_supervisor_notify_fault(fault_sid, fault_reason);
    if (out_frames_out) *out_frames_out = produced;
    return 0;
}
