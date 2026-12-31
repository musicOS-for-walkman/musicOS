/* backend.c - A2DP sink transport: bluealsa capture -> jitter buffer ->
 * drift-corrected resample -> hw:0,0.
 *
 * BlueALSA (started with `-p a2dp-sink`) owns AVDTP/RTP/SBC-AAC decode and
 * exposes the decoded stream as an ALSA capture PCM named
 * `bluealsa:DEV=<addr>,PROFILE=a2dp`.  This file is only the receiving side:
 *
 *   capture thread   bluealsa PCM (S16 stereo) -> ring buffer
 *   output thread    ring -> variable-ratio resampler -> hw:0,0
 *   watch thread     waits for a sink transport, starts/stops the two above
 *
 * Clock drift: the phone's A2DP clock and the DAC clock differ.  The ring is
 * kept near SINK_TARGET_MS by slowly changing the input:output ratio
 * (linear interpolation, +/-0.5% max).  At the nominal ratio the resampler is
 * a pure 1:1 copy; interpolation is only active while the ratio is trimmed,
 * so the added distortion is negligible.  Startup prefills the ring, and a
 * starved ring outputs held/silent samples and counts an underrun.
 *
 * No host #ifdefs: the desktop links stub.c.
 */
#include "daemon/btsink/backend.h"
#include "daemon/audio/audio.h"
#include "daemon/audio/audio_settings.h"
#include "daemon/audio/channel_dsp.h"
#include "daemon/audio/mix.h"
#include "daemon/dsp/dsp.h"
#include "shared/log.h"
#include "daemon/btsink/buffer.h"
#include "daemon/bt/backend.h"

#include <alsa/asoundlib.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define SINK_RING_FRAMES   48000      /* 1 s @ 48 kHz, 192 KB */
#define SINK_SCOPE_FRAMES  8192
#define SINK_TARGET_MS     150        /* jitter-buffer target */
#define SINK_PREBUFFER_MS  30
#define SINK_BUF_US        200000     /* playback ALSA buffer */
#define SINK_PERIOD_US     20000
#define SINK_MAX_RATIO     0.005      /* +/-0.5% drift correction */
#define SINK_SILENCE_PAUSE_MS 2000    /* digital gaps between tracks stay playing */
#define SINK_STALE_LINK_MS    3000    /* retry same-address link after this */
/* ------------------------------------------------------------------ */
/* scope tap                                                           */
/* ------------------------------------------------------------------ */

static struct {
    int32_t *data;
    int cap;
    int head;
    int count;
    int rate;
    pthread_mutex_t mu;
} g_scope;

static void scope_init(void) {
    g_scope.data = calloc((size_t)SINK_SCOPE_FRAMES * 2, sizeof(int32_t));
    g_scope.cap = g_scope.data ? SINK_SCOPE_FRAMES : 0;
    pthread_mutex_init(&g_scope.mu, NULL);
}

static void scope_reset(void) {
    pthread_mutex_lock(&g_scope.mu);
    g_scope.head = 0;
    g_scope.count = 0;
    pthread_mutex_unlock(&g_scope.mu);
}

static void scope_push(const int16_t *frames, int n) {
    if (!g_scope.data) return;
    pthread_mutex_lock(&g_scope.mu);
    for (int i = 0; i < n; i++) {
        g_scope.data[g_scope.head * 2] = (int32_t)frames[i * 2] << 16;
        g_scope.data[g_scope.head * 2 + 1] = (int32_t)frames[i * 2 + 1] << 16;
        g_scope.head = (g_scope.head + 1) % g_scope.cap;
        if (g_scope.count < g_scope.cap) g_scope.count++;
    }
    pthread_mutex_unlock(&g_scope.mu);
}

int btsink_backend_read_scope(int32_t *dst, int max_frames,
                              int *rate, int *channels) {
    if (!dst || max_frames <= 0 || !g_scope.data) return 0;
    pthread_mutex_lock(&g_scope.mu);
    int n = g_scope.count < max_frames ? g_scope.count : max_frames;
    int start = (g_scope.head - n + g_scope.cap * 2) % g_scope.cap;
    for (int i = 0; i < n; i++) {
        int idx = (start + i) % g_scope.cap;
        dst[i * 2] = g_scope.data[idx * 2];
        dst[i * 2 + 1] = g_scope.data[idx * 2 + 1];
    }
    if (rate) *rate = g_scope.rate;
    if (channels) *channels = 2;
    pthread_mutex_unlock(&g_scope.mu);
    return n;
}
/* ------------------------------------------------------------------ */
/* engine state                                                        */
/* ------------------------------------------------------------------ */

static struct {
    pthread_mutex_t mu;
    int active;
    int running;            /* watch thread should stay alive */
    int streaming;
    int disconnected;
    char stale_addr[18];    /* failed link still reported connected by snapshot */
    uint64_t stale_since_ms;
    int state;              /* BtSinkState */
    char device[64];
    char address[18];
    char codec[16];
    int rate;
    int channels;
    int buffer_ms;
    int delay_ms;
    int dropped;
    int xrun;
    int data_mb;
    int level;
    double start_mono;
    char error[96];
    int endpoint_ready;
    int bluealsa_present;
    int playing;
    uint64_t endpoint_checked_ms;
} g;

static snd_pcm_t *g_cap;
static snd_pcm_t *g_play;
static int g_cap_rate;
static int g_period_frames;
static int g_target_frames;
static volatile int g_stream_run;
static pthread_t g_watch_thread;
static pthread_t g_cap_thread;
static pthread_t g_out_thread;
static int g_cap_started;
static int g_out_started;
static volatile int g_cap_ok;
static volatile int g_out_ok;
static uint64_t g_data_bytes;
static uint64_t g_last_data_ms;
static FrameRing g_ring;
static Resampler g_rs;

static uint64_t mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}
static void status_lock(void) { pthread_mutex_lock(&g.mu); }
static void status_unlock(void) { pthread_mutex_unlock(&g.mu); }
static void sink_playing_set(int on, int clear) {
    if (__atomic_load_n(&g.playing, __ATOMIC_RELAXED) == on) return;
    status_lock();
    if (g.playing != on) {
        __atomic_store_n(&g.playing, on, __ATOMIC_RELAXED);
        if (!on) { g.level = 0; if (clear) g.buffer_ms = g.delay_ms = 0; }
    }
    status_unlock();
}
static void stale_clear(void) { g.stale_addr[0] = 0; g.stale_since_ms = 0; }
/* Caller holds status_lock. */
static int stale_link_wait(const char *sink_addr, uint64_t now) {
    if (!g.stale_addr[0]) return 0;
    if (strcmp(g.stale_addr, sink_addr)) { stale_clear(); return 0; }
    return now - g.stale_since_ms < SINK_STALE_LINK_MS;
}
static void set_error(const char *msg) {
    status_lock();
    snprintf(g.error, sizeof(g.error), "%.*s",
             (int)sizeof(g.error) - 1, msg ? msg : "");
    status_unlock();
}
/* ------------------------------------------------------------------ */
/* ALSA setup                                                          */
/* ------------------------------------------------------------------ */

static int open_capture(const char *addr, int rate_hint, snd_pcm_t **out, int *rate_out) {
    char name[96];
    snprintf(name, sizeof(name), "bluealsa:DEV=%s,PROFILE=a2dp", addr);

    static const int fallback[] = { 0, 48000, 44100, 96000, 32000 };
    for (size_t i = 0; i < sizeof(fallback) / sizeof(fallback[0]); i++) {
        int rate = i == 0 ? rate_hint : fallback[i];
        snd_pcm_t *pcm = NULL;
        if (snd_pcm_open(&pcm, name, SND_PCM_STREAM_CAPTURE,
                         SND_PCM_NONBLOCK) < 0)
            continue;

        snd_pcm_hw_params_t *hp = NULL;
        snd_pcm_hw_params_alloca(&hp);
        snd_pcm_hw_params_any(pcm, hp);
        int ok = 0;
        do {
            if (snd_pcm_hw_params_set_access(pcm, hp,
                                             SND_PCM_ACCESS_RW_INTERLEAVED) < 0) break;
            if (snd_pcm_hw_params_set_format(pcm, hp, SND_PCM_FORMAT_S16_LE) < 0) break;
            if (snd_pcm_hw_params_set_channels(pcm, hp, 2) < 0) break;
            unsigned int r = (unsigned int)(rate > 0 ? rate : 48000);
            if (snd_pcm_hw_params_set_rate(pcm, hp, r, 0) < 0) break;
            unsigned int buf = SINK_BUF_US, per = SINK_PERIOD_US;
            snd_pcm_hw_params_set_buffer_time_near(pcm, hp, &buf, NULL);
            snd_pcm_hw_params_set_period_time_near(pcm, hp, &per, NULL);
            if (snd_pcm_hw_params(pcm, hp) < 0) break;
            ok = 1;
        } while (0);

        if (!ok) {
            snd_pcm_close(pcm);
            continue;
        }
        unsigned int actual = 0;
        snd_pcm_hw_params_get_rate(hp, &actual, NULL);
        *out = pcm;
        *rate_out = (int)actual;
        return 0;
    }
    return -1;
}

static int open_playback(int rate, snd_pcm_t **out, int *period_out) {
    snd_pcm_t *pcm = NULL;
    if (snd_pcm_open(&pcm, "hw:0,0", SND_PCM_STREAM_PLAYBACK, 0) < 0)
        return -1;

    snd_pcm_hw_params_t *hp = NULL;
    snd_pcm_hw_params_alloca(&hp);
    snd_pcm_hw_params_any(pcm, hp);
    int ok = 0;
    do {
        if (snd_pcm_hw_params_set_access(pcm, hp, SND_PCM_ACCESS_RW_INTERLEAVED) < 0) break;
        if (snd_pcm_hw_params_set_format(pcm, hp, SND_PCM_FORMAT_S16_LE) < 0) break;
        if (snd_pcm_hw_params_set_channels(pcm, hp, 2) < 0) break;
        if (snd_pcm_hw_params_set_rate(pcm, hp, (unsigned int)rate, 0) < 0) break;
        unsigned int buf = SINK_BUF_US, per = SINK_PERIOD_US;
        snd_pcm_hw_params_set_buffer_time_near(pcm, hp, &buf, NULL);
        snd_pcm_hw_params_set_period_time_near(pcm, hp, &per, NULL);
        if (snd_pcm_hw_params(pcm, hp) < 0) break;
        ok = 1;
    } while (0);
    if (!ok) {
        snd_pcm_close(pcm);
        return -1;
    }
    snd_pcm_uframes_t pf = 0;
    snd_pcm_hw_params_get_period_size(hp, &pf, NULL);
    if (pf < 64) pf = (snd_pcm_uframes_t)(rate / 100);
    if (snd_pcm_prepare(pcm) < 0) {
        snd_pcm_close(pcm);
        return -1;
    }
    *out = pcm;
    *period_out = (int)pf;
    return 0;
}
/* ------------------------------------------------------------------ */
/* capture / output threads                                            */
/* ------------------------------------------------------------------ */

/* ADR-0091: while the mix session owns the device, capture feeds it directly
 * (one buffer layer; rate/drift handled inside mix.c) and the output thread
 * does not run at all. */
static int g_mix_feed;

static void *capture_thread(void *arg) {
    (void)arg;
    int frames = g_period_frames > 0 ? g_period_frames : g_cap_rate / 100;
    if (frames > 2048) frames = 2048;
    int16_t *buf = malloc((size_t)frames * 2 * sizeof(int16_t));
    int32_t *s32 = g_mix_feed ? malloc((size_t)frames * 2 * sizeof(int32_t)) : NULL;
    if (!buf || (g_mix_feed && !s32)) {
        free(buf);
        free(s32);
        g_cap_ok = 0;
        return NULL;
    }

    while (g_stream_run) {
        snd_pcm_sframes_t n = snd_pcm_readi(g_cap, buf, frames);
        if (n == -EAGAIN) {
            if (g_mix_feed) {
                /* Phone paused without closing the transport: reflect it. */
                uint64_t now = mono_ms();
                uint64_t last = __atomic_load_n(&g_last_data_ms, __ATOMIC_RELAXED);
                if (last > 0 && now - last >= SINK_SILENCE_PAUSE_MS)
                    sink_playing_set(0, 0);
            }
            if (snd_pcm_wait(g_cap, 100) < 0) usleep(10000);
            continue;
        }
        if (n < 0) {
            if (n == -EPIPE) {
                snd_pcm_prepare(g_cap);
                continue;
            }
            if (n == -ESTRPIPE) {
                if (snd_pcm_resume(g_cap) != 0) snd_pcm_prepare(g_cap);
                continue;
            }
            if (!g_stream_run) break;
            char msg[128];
            if (n == -ENODEV)
                snprintf(msg, sizeof(msg), "@i18n:BTSINK_STREAM_DISC");
            else
                snprintf(msg, sizeof(msg), "@i18n:BTSINK_STREAM_ERR|%s",
                         snd_strerror((int)n));
            set_error(msg);
            break;
        }
        if (n > 0) {
            int sig = 0;
            for (int i = 0; i < (int)n * 2; i++) sig |= buf[i] != 0;
            uint64_t now = mono_ms();
            uint64_t last = __atomic_load_n(&g_last_data_ms, __ATOMIC_RELAXED);
            if (sig) { last = now; __atomic_store_n(&g_last_data_ms, now, __ATOMIC_RELAXED); }
            if (!sig && (!last || now - last >= SINK_SILENCE_PAUSE_MS)) {
                sink_playing_set(0, 1);
                continue;
            }
            if (g_mix_feed) {
                /* Capture straight into the mix session (ADR-0091). */
                for (int i = 0; i < (int)n * 2; i++)
                    s32[i] = (int32_t)buf[i] << 16;
                if (mix_feed(MIX_SRC_EXTERNAL, s32, (size_t)n) < 0) break;
                double sum = 0.0;
                for (int i = 0; i < (int)n; i++) {
                    double m = ((double)buf[i * 2] + (double)buf[i * 2 + 1]) *
                               0.5 / 32768.0;
                    sum += m * m;
                }
                double rms = sqrt(sum / (double)n);
                int level = 0;
                if (rms > 1e-6) {
                    double db = 20.0 * log10(rms);
                    if (db < -60.0) db = -60.0;
                    if (db > 0.0) db = 0.0;
                    level = (int)((db + 60.0) / 60.0 * 100.0);
                }
                scope_push(buf, (int)n);
                int rate = mix_session_rate();
                status_lock();
                __atomic_store_n(&g.playing, 1, __ATOMIC_RELAXED);
                g.level = level;
                g.buffer_ms = rate > 0 ?
                    (int)(mix_source_delay(MIX_SRC_EXTERNAL) * 1000 / rate) : 0;
                g.delay_ms = g.buffer_ms;
                g.data_mb = (int)(__atomic_load_n(&g_data_bytes, __ATOMIC_RELAXED)
                                  / 1000000u);
                status_unlock();
            } else {
                frame_ring_push(&g_ring, buf, (int)n);
            }
            __atomic_add_fetch(&g_data_bytes, (uint64_t)n * 2 * sizeof(int16_t),
                               __ATOMIC_RELAXED);
        }
    }
    free(buf);
    free(s32);
    g_cap_ok = 0;
    LOG_I("btsink", "capture thread exit\n");
    return NULL;
}

static int write_block(snd_pcm_t *pcm, const int16_t *buf, int frames) {
    int done = 0;
    while (done < frames && g_stream_run) {
        snd_pcm_sframes_t n = snd_pcm_writei(pcm, buf + (size_t)done * 2,
                                             (snd_pcm_uframes_t)(frames - done));
        if (n < 0) {
            if (n == -EPIPE) {
                status_lock(); g.xrun++; status_unlock();
                dsp_route_btsink_discontinuity();
                snd_pcm_prepare(pcm);
                continue;
            }
            if (n == -ESTRPIPE) {
                if (snd_pcm_resume(pcm) != 0) snd_pcm_prepare(pcm);
                continue;
            }
            return -1;
        }
        done += (int)n;
    }
    return 0;
}

static void *output_thread(void *arg) {
    (void)arg;
    int period = g_period_frames;
    size_t out_cap = (size_t)period + 2048u;
    int16_t *out = malloc(out_cap * 2u * sizeof(int16_t));
    if (!out) { g_out_ok = 0; return NULL; }
    int was_playing = 0;

    /* Prefill before the first DAC period so the start is not an underrun.
     * The phone may connect without playing; stay idle (no silence written,
     * no underruns counted) until the first audio arrives. */
    int target_pre = g_cap_rate * SINK_PREBUFFER_MS / 1000;
    while (g_stream_run) {
        if (frame_ring_count(&g_ring) >= target_pre) break;
        usleep(10000);
    }

    while (g_stream_run) {
        /* The phone may pause without closing the transport: stop feeding the
         * DAC (and stop counting underruns) instead of writing silence. */
        int fill = frame_ring_count(&g_ring);
        uint64_t now = mono_ms();
        uint64_t last = __atomic_load_n(&g_last_data_ms, __ATOMIC_RELAXED);
        int playing = last > 0 && now - last < SINK_SILENCE_PAUSE_MS;
        sink_playing_set(playing, 1);
        if (!playing && fill < target_pre) {
            if (was_playing) { dsp_route_btsink_discontinuity(); was_playing = 0; }
            usleep(20000); continue;
        }
        was_playing = 1;

        double err_s = (double)(g_target_frames - fill) / (double)g_cap_rate;
        double trim = err_s * 0.25;
        if (trim > SINK_MAX_RATIO) trim = SINK_MAX_RATIO;
        if (trim < -SINK_MAX_RATIO) trim = -SINK_MAX_RATIO;
        g_rs.step = 1.0 - trim;

        int starved = 0;
        resampler_fill(&g_rs, &g_ring, out, period, &starved);

        /* Receiver-route loudness trim (ADR-0087) + stereo balance/mono. */
        int trim_q20 = audio_external_trim_q20(AUDIO_LOUDNESS_ROUTE_SINK);
        if (trim_q20 != AUDIO_GAIN_UNITY_Q20) {
            for (int i = 0; i < period * 2; i++) {
                int64_t v = ((int64_t)out[i] * trim_q20 + (1LL << 19)) >> 20;
                if (v > 32767) v = 32767;
                if (v < -32768) v = -32768;
                out[i] = (int16_t)v;
            }
        }
        int out_n = (int)dsp_route_btsink_process_s16(out, (size_t)period, out_cap);
        if (out_n <= 0) continue;
        audio_channel_process_s16(out, (size_t)out_n, 2,
                                  audio_settings_mono(), audio_settings_balance());
        double sum = 0.0; int peak = 0;
        for (int i = 0; i < out_n; i++) {
            int l = out[i * 2], r = out[i * 2 + 1];
            double m = ((double)l + (double)r) * 0.5 / 32768.0;
            sum += m * m;
            int a = abs(l); if (a > peak) peak = a;
            a = abs(r); if (a > peak) peak = a;
        }
        double rms = sqrt(sum / (double)out_n);
        int level = 0;
        if (rms > 1e-6) {
            double db = 20.0 * log10(rms);
            if (db < -60.0) db = -60.0; if (db > 0.0) db = 0.0;
            level = (int)((db + 60.0) / 60.0 * 100.0);
        }
        if (write_block(g_play, out, out_n) < 0) { set_error("@i18n:BTSINK_WRITE_ERR"); break; }
        scope_push(out, out_n);

        snd_pcm_sframes_t delay = 0;
        if (snd_pcm_delay(g_play, &delay) < 0) delay = 0;
        int fill_now = frame_ring_count(&g_ring);

        status_lock();
        g.level = level;
        g.buffer_ms = fill_now * 1000 / (g_cap_rate > 0 ? g_cap_rate : 48000);
        g.delay_ms = g.buffer_ms + (int)(delay * 1000 / g_cap_rate);
        g.dropped = frame_ring_dropped(&g_ring);
        g.data_mb = (int)(__atomic_load_n(&g_data_bytes, __ATOMIC_RELAXED)
                          / 1000000u);
        if (starved) g.xrun++;
        status_unlock();
    }

    free(out);
    g_out_ok = 0;
    LOG_I("btsink", "output thread exit\n");
    return NULL;
}
/* ------------------------------------------------------------------ */
/* stream lifecycle                                                    */
/* ------------------------------------------------------------------ */

static void stream_stop(void) {
    if (!g.streaming) return;
    g_stream_run = 0;
    if (g_cap_started) pthread_join(g_cap_thread, NULL);
    if (g_out_started) pthread_join(g_out_thread, NULL);
    g_cap_started = g_out_started = 0;
    if (g_cap) { snd_pcm_close(g_cap); g_cap = NULL; }
    if (g_play) { snd_pcm_close(g_play); g_play = NULL; }
    if (g_mix_feed) {
        mix_source_drift_enable(MIX_SRC_EXTERNAL, 0);
        mix_source_flush(MIX_SRC_EXTERNAL);
        g_mix_feed = 0;
    } else {
        dsp_route_btsink_close();
    }
    frame_ring_reset(&g_ring);
    status_lock();
    g.streaming = 0;
    __atomic_store_n(&g.playing, 0, __ATOMIC_RELAXED);
    g.level = 0;
    g.buffer_ms = 0;
    g.delay_ms = 0;
    status_unlock();
}

static int stream_start(const char *addr, const char *codec_hint, int rate_hint) {
    snd_pcm_t *cap = NULL, *play = NULL;
    int rate = 0, period = 0;

    if (open_capture(addr, rate_hint, &cap, &rate) < 0) {
        set_error("@i18n:BTSINK_BLUEALSA_ERR");
        return -1;
    }
    int mix = mix_is_open();
    if (!mix && open_playback(rate, &play, &period) < 0) {
        snd_pcm_close(cap);
        set_error("@i18n:BTSINK_LOCAL_OPEN_ERR");
        return -1;
    }

    g_cap = cap;
    g_play = play;
    g_cap_rate = rate;
    g_period_frames = mix ? rate / 100 : period;
    if (g_period_frames <= 0) g_period_frames = 480;
    g_target_frames = rate * SINK_TARGET_MS / 1000;
    g_data_bytes = 0;
    __atomic_store_n(&g_last_data_ms, 0, __ATOMIC_RELAXED);
    g_cap_ok = 1;
    g_out_ok = 1;
    g_mix_feed = mix;
    frame_ring_reset(&g_ring);
    resampler_reset(&g_rs);
    scope_reset();
    g_scope.rate = rate;
    g_stream_run = 1;

    if (mix) {
        /* ADR-0091: feed the mix session at the capture rate; drift and the
         * rate conversion live in mix.c.  Loudness trim becomes this source's
         * gain (ADR-0090/0091 ownership) instead of a PCM multiplier here. */
        if (mix_source_config(MIX_SRC_EXTERNAL, rate, 2) != 0) {
            snd_pcm_close(cap);
            g_cap = NULL;
            g_mix_feed = 0;
            set_error("@i18n:BTSINK_MIX_ERR");
            return -1;
        }
        mix_source_drift_enable(MIX_SRC_EXTERNAL, 150);
        audio_mix_external_gain_apply(AUDIO_LOUDNESS_ROUTE_SINK);
    }

    status_lock();
    snprintf(g.address, sizeof(g.address), "%s", addr);
    snprintf(g.codec, sizeof(g.codec), "%s", codec_hint && codec_hint[0] ? codec_hint : "SBC");
    g.rate = rate;
    g.channels = 2;
    g.dropped = 0;
    g.xrun = 0;
    g.error[0] = 0;
    g.start_mono = (double)mono_ms();
    g.streaming = 1;
    __atomic_store_n(&g.playing, 0, __ATOMIC_RELAXED);
    g.state = BT_SINK_STREAMING;
    status_unlock();

    if (!mix) dsp_route_btsink_open(rate);
    if (pthread_create(&g_cap_thread, NULL, capture_thread, NULL) != 0) {
        g_cap_started = 0;
        stream_stop();
        set_error("@i18n:BTSINK_RX_THREAD_ERR");
        return -1;
    }
    g_cap_started = 1;
    if (!mix && pthread_create(&g_out_thread, NULL, output_thread, NULL) != 0) {
        g_out_started = 0;
        stream_stop();
        set_error("@i18n:BTSINK_TX_THREAD_ERR");
        return -1;
    }
    g_out_started = !mix;
    LOG_I("btsink", "stream start addr=%s rate=%d period=%d mix=%d\n",
            addr, rate, g_period_frames, mix);
    return 0;
}
/* ------------------------------------------------------------------ */
/* bluealsa sink endpoint probe                                        */
/* ------------------------------------------------------------------ */

/* `bluealsa -p a2dp-sink ...` must be running, otherwise no phone can ever
 * connect A2DP.  Read the daemon's argv once in a while so the waiting page
 * can say so instead of waiting forever.
 *
 * Returns 1 when the sink profile is enabled, 0 when bluealsa runs without it.
 * `*present` reports whether a bluealsa process was found at all, so the page
 * can distinguish "not running" from "running without -p a2dp-sink".
 *
 * NOTE: /proc/<pid>/cmdline is NUL-separated; a strstr() over the buffer only
 * sees argv[0].  Walk the tokens instead (the first version got this wrong and
 * reported a false warning on a correctly started daemon). */
static int bluealsa_sink_endpoint(int *present) {
    if (present) *present = 0;
    DIR *d = opendir("/proc");
    if (!d) {
        /* Cannot inspect processes (permissions?): never alarm the user. */
        if (present) *present = 1;
        return 1;
    }

    int found = 0;
    int unreadable = 0;
    struct dirent *de;
    while ((de = readdir(d))) {
        if (de->d_name[0] < '0' || de->d_name[0] > '9') continue;
        char path[64], comm[32];
        snprintf(path, sizeof(path), "/proc/%.20s/comm", de->d_name);
        int fd = open(path, O_RDONLY | O_CLOEXEC);
        if (fd < 0) continue;
        ssize_t n = read(fd, comm, sizeof(comm) - 1);
        close(fd);
        if (n <= 0) continue;
        comm[n] = 0;
        char *nl = strchr(comm, '\n');
        if (nl) *nl = 0;
        if (strcmp(comm, "bluealsa") != 0) continue;
        if (present) *present = 1;

        snprintf(path, sizeof(path), "/proc/%.20s/cmdline", de->d_name);
        fd = open(path, O_RDONLY | O_CLOEXEC);
        if (fd < 0) {
            unreadable = 1;
            continue;
        }
        char cmd[512];
        n = read(fd, cmd, sizeof(cmd) - 1);
        close(fd);
        if (n <= 0) {
            unreadable = 1;
            continue;
        }
        cmd[n] = 0;

        for (size_t off = 0; off < (size_t)n; ) {
            const char *arg = cmd + off;
            size_t len = strlen(arg);
            if (!strcmp(arg, "a2dp-sink") ||
                (!strncmp(arg, "--profile=", 10) &&
                 !strcasecmp(arg + 10, "a2dp-sink")))
                found = 1;
            off += len + 1;
        }
        if (found) break;
    }
    closedir(d);

    /* Unreadable argv (permissions) must not produce a false alarm. */
    return found || unreadable;
}
/* ------------------------------------------------------------------ */
/* watch thread                                                        */
/* ------------------------------------------------------------------ */

static const char *device_name_for(BtSnapshot *s, const char *addr) {
    for (int i = 0; i < s->device_count; i++) {
        if (!strcmp(s->devices[i].address, addr))
            return s->devices[i].name[0] ? s->devices[i].name : addr;
    }
    return addr;
}

static void *watch_thread(void *arg) {
    (void)arg;
    uint64_t last_refresh = 0;
    uint64_t last_discoverable = 0;

    while (1) {
        status_lock();
        int running = g.running;
        int streaming = g.streaming;
        status_unlock();
        if (!running) break;

        if (streaming) {
            if (!g_cap_ok || !g_out_ok) {
                int capture_died = !g_cap_ok;
                stream_stop();
                status_lock();
                if (capture_died) {
                    /* Hold DISCONNECTED until the snapshot drops the old
                     * link, a different peer appears, or the stale entry
                     * expires and the stream can be retried. */
                    g.disconnected = 1;
                    snprintf(g.stale_addr, sizeof(g.stale_addr), "%s", g.address);
                    g.stale_since_ms = mono_ms();
                    g.state = BT_SINK_DISCONNECTED;
                } else {
                    g.state = BT_SINK_ERROR;
                }
                status_unlock();
            }
            usleep(100000);
            continue;
        }

        uint64_t now = mono_ms();
        if (now - last_refresh > 800) {
            bt_backend_request_refresh();
            last_refresh = now;
        }
        status_lock();
        uint64_t checked = g.endpoint_checked_ms;
        status_unlock();
        if (now - checked > 10000) {
            int present = 0;
            int ep = bluealsa_sink_endpoint(&present);
            status_lock();
            if (g.endpoint_ready != ep || g.bluealsa_present != present)
                LOG_I("btsink", "bluealsa present=%d a2dp-sink=%d\n",
                        present, ep);
            g.endpoint_ready = ep;
            g.bluealsa_present = present;
            g.endpoint_checked_ms = now;
            status_unlock();
        }

        BtSnapshot s;
        bt_backend_snapshot(&s);

        /* While the page waits, keep the adapter discoverable.  Covers BlueZ
         * dropping the flag, the adapter being powered down behind our back,
         * and the activation request losing a race at startup.  Only retry
         * when the snapshot says it is actually off, at most every 5 s. */
        if (now - last_discoverable > 5000 &&
            (!s.powered || !s.discoverable)) {
            status_lock();
            int active = g.active;
            status_unlock();
            if (active) {
                LOG_I("btsink", "discoverable lost (powered=%d discoverable=%d); re-asserting\n",
                        s.powered, s.discoverable);
                bt_backend_set_discoverable(1);
                last_discoverable = now;
            }
        }

        if (s.sink_connected && s.sink_addr[0]) {
            status_lock();
            int stale_same = stale_link_wait(s.sink_addr, now);
            status_unlock();
            if (stale_same) { usleep(200000); continue; }
            status_lock();
            g.state = BT_SINK_CONNECTING;
            snprintf(g.device, sizeof(g.device), "%s",
                     device_name_for(&s, s.sink_addr));
            snprintf(g.address, sizeof(g.address), "%s", s.sink_addr);
            snprintf(g.codec, sizeof(g.codec), "%s",
                     s.sink_codec[0] ? s.sink_codec : "SBC");
            g.rate = s.sink_rate;
            status_unlock();

            if (stream_start(s.sink_addr, s.sink_codec, s.sink_rate) == 0) {
                status_lock();
                g.state = BT_SINK_STREAMING;
                g.disconnected = 0;
                stale_clear();
                status_unlock();
            } else {
                status_lock();
                g.state = BT_SINK_ERROR;
                g.disconnected = 0;
                stale_clear();
                status_unlock();
                usleep(1000000);
            }
        } else {
            status_lock();
            stale_clear();      /* old link is gone; a new connect may start */
            if (!g.disconnected) g.state = BT_SINK_WAITING;
            status_unlock();
        }
        usleep(200000);
    }

    stream_stop();
    LOG_I("btsink", "watch thread exit\n");
    return NULL;
}
/* ------------------------------------------------------------------ */
/* public API                                                          */
/* ------------------------------------------------------------------ */

int btsink_backend_available(void) {
    return 1;
}

static int g_created;

int btsink_backend_activate(void) {
    if (bt_backend_start() < 0) {
        LOG_I("btsink", "BT backend unavailable\n");
        return -1;
    }

    if (!g_created) {
        memset(&g, 0, sizeof(g));
        pthread_mutex_init(&g.mu, NULL);
        frame_ring_init(&g_ring, SINK_RING_FRAMES);
        scope_init();
        g.state = BT_SINK_WAITING;
        g_created = 1;
    }

    status_lock();
    int already = g.active;
    int streaming = g.streaming;
    g.active = 1;
    g.disconnected = 0;
    stale_clear();
    if (!streaming) g.state = BT_SINK_WAITING;
    g.error[0] = 0;
    status_unlock();

    /* Re-assert discoverability on every entry, including "重新等待".  This
     * powers the adapter on when needed (the command does both), and it is
     * queued rather than dropped if a refresh is in flight.  The watch thread
     * below keeps retrying while the page waits, so a transient failure can
     * no longer leave the phone with nothing to find. */
    if (bt_backend_set_discoverable(1) != 0)
        LOG_I("btsink", "discoverable request rejected\n");

    if (already) return 0;

    status_lock();
    g.running = 1;
    g.endpoint_checked_ms = 0;
    status_unlock();
    if (pthread_create(&g_watch_thread, NULL, watch_thread, NULL) != 0) {
        status_lock();
        g.running = 0;
        g.active = 0;
        g.state = BT_SINK_ERROR;
        snprintf(g.error, sizeof(g.error), "@i18n:BTSINK_MON_THREAD_ERR");
        status_unlock();
        return -1;
    }

    int present = 0;
    int ep = bluealsa_sink_endpoint(&present);
    status_lock();
    g.endpoint_ready = ep;
    g.bluealsa_present = present;
    g.endpoint_checked_ms = mono_ms();
    status_unlock();
    LOG_I("btsink", "bluealsa present=%d a2dp-sink=%d\n", present, ep);

    LOG_I("btsink", "mode activate (a2dp-sink)\n");
    return 1;
}

int btsink_backend_deactivate(void) {
    if (!g_created) return 0;
    status_lock();
    int had = g.active;
    g.active = 0;
    g.running = 0;
    status_unlock();

    /* Stop the watch thread before turning discoverable off, otherwise its
     * retry could be queued after the off request and leave the adapter
     * advertising after the page closed. */
    if (had) pthread_join(g_watch_thread, NULL);

    /* Read the peer after the join: the watch thread may have adopted the
     * phone's address in its last iteration.  If it never saw the transport
     * (the page still said "connecting"), fall back to the snapshot. */
    char peer[sizeof(g.address)] = {0};
    if (had) {
        status_lock();
        snprintf(peer, sizeof(peer), "%s", g.address);
        status_unlock();
        if (!peer[0]) {
            BtSnapshot s;
            bt_backend_snapshot(&s);
            if (s.sink_connected && s.sink_addr[0])
                snprintf(peer, sizeof(peer), "%s", s.sink_addr);
        }
    }

    /* Leaving receiver mode must drop the incoming link as well.  Stopping the
     * capture/output threads only closes our BlueALSA stream; the ACL/A2DP
     * transport stays up, so the phone keeps showing "connected" and can
     * resume sending audio to a page that is no longer receiving.  Use the
     * peer address rather than the snapshot's "current": a source headphone
     * may be connected at the same time and must not be dropped. */
    if (had && peer[0]) {
        LOG_I("btsink", "disconnecting peer %s\n", peer);
        if (bt_backend_request_disconnect_addr(peer) != 0)
            LOG_I("btsink", "disconnect request not queued\n");
    }

    bt_backend_set_discoverable(0);
    stream_stop();
    status_lock();
    g.state = BT_SINK_IDLE;
    stale_clear();
    g.level = 0;
    g.buffer_ms = 0;
    g.delay_ms = 0;
    g.device[0] = 0;
    g.address[0] = 0;
    status_unlock();
    LOG_I("btsink", "mode deactivate\n");
    return had ? 1 : 0;
}

void btsink_backend_get_status(BtSinkStatus *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));

    BtSnapshot s;
    bt_backend_snapshot(&s);
    snprintf(out->adapter_name, sizeof(out->adapter_name), "%s",
             s.adapter_name[0] ? s.adapter_name : "musicOS");
    out->discoverable = s.discoverable;
    out->transport_ready = 1;

    /* paired peers, as on the waiting page (exclude A2DP-sink-only headphones) */
    for (int i = 0; i < s.device_count && out->peer_count < BT_SINK_MAX_PEERS; i++) {
        if (!s.devices[i].paired || (s.devices[i].a2dp_sink && !s.devices[i].a2dp_source)) continue;
        BtSinkPeer *p = &out->peers[out->peer_count++];
        snprintf(p->name, sizeof(p->name), "%s",
                 s.devices[i].name[0] ? s.devices[i].name : "@i18n:BTSINK_DEFAULT_DEV");
        snprintf(p->address, sizeof(p->address), "%s", s.devices[i].address);
        p->connected = s.sink_connected && !strcmp(s.devices[i].address, s.sink_addr);
    }

    if (!g_created) {
        out->state = BT_SINK_IDLE;
        return;
    }

    status_lock();
    out->state = (BtSinkState)g.state;
    out->endpoint_ready = g.endpoint_ready;
    out->bluealsa_present = g.bluealsa_present;
    snprintf(out->device, sizeof(out->device), "%s", g.device);
    snprintf(out->address, sizeof(out->address), "%s", g.address);
    snprintf(out->codec, sizeof(out->codec), "%s", g.codec);
    out->sample_rate = g.rate;
    out->channels = g.channels;
    out->buffer_ms = g.buffer_ms;
    out->delay_ms = g.delay_ms;
    out->dropped = g.dropped;
    out->xrun = g.xrun;
    out->data_mb = g.data_mb;
    out->level = g.level;
    out->playing = __atomic_load_n(&g.playing, __ATOMIC_RELAXED);
    out->uptime_s = g.streaming && g.start_mono > 0
                        ? (int)((mono_ms() - (uint64_t)g.start_mono) / 1000u)
                        : 0;
    snprintf(out->error, sizeof(out->error), "%s", g.error);
    int active = g.active;
    status_unlock();

    if (!active) out->state = BT_SINK_IDLE;

    /* Prefer the transport's own delay (includes bluealsa's buffering). */
    if (out->state == BT_SINK_STREAMING && s.sink_delay_ms > 0)
        out->delay_ms += s.sink_delay_ms;
    if (out->codec[0] == 0 && s.sink_codec[0])
        snprintf(out->codec, sizeof(out->codec), "%s", s.sink_codec);
    if (out->sample_rate == 0 && s.sink_rate > 0)
        out->sample_rate = s.sink_rate;
    snprintf(out->title, sizeof(out->title), "%s", s.sink_title);
    snprintf(out->artist, sizeof(out->artist), "%s", s.sink_artist);
    snprintf(out->album, sizeof(out->album), "%s", s.sink_album);
    snprintf(out->play_status, sizeof(out->play_status), "%s",
             s.sink_player_status);
    out->position_ms = s.sink_position_ms;
    out->duration_ms = s.sink_duration_ms;
}

int btsink_backend_forget(const char *address) {
    if (!address || !address[0]) return -1;
    return bt_backend_forget(address);
}
