#ifndef MUSICOS_HOST
#include "daemon/usbdac/uac_state.h"
#include "daemon/audio/audio.h"
#include "daemon/audio/audio_settings.h"
#include "daemon/audio/channel_dsp.h"
#include "daemon/audio/mix.h"
#include "daemon/bt/backend.h"
#include "daemon/dsp/dsp.h"
#include <alsa/asoundlib.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

/* ADR-0091: while the mix session owns the device, capture feeds it directly
 * (fade stays here; the loudness trim becomes the source's mix gain) and no
 * playback device or BT-bridge route is opened. */
static int g_mix_feed;

int pcm_setup(snd_pcm_t *pcm, unsigned rate, int buffer_ms,
                     int *buf_frames, char *err, size_t errn) {
    snd_pcm_hw_params_t *hw;
    snd_pcm_hw_params_alloca(&hw);
    int rc;

    if ((rc = snd_pcm_hw_params_any(pcm, hw)) < 0) goto fail;
    if ((rc = snd_pcm_hw_params_set_access(pcm, hw,
                                           SND_PCM_ACCESS_RW_INTERLEAVED)) < 0)
        goto fail;
    if ((rc = snd_pcm_hw_params_set_format(pcm, hw, SND_PCM_FORMAT_S32_LE)) < 0)
        goto fail;
    if ((rc = snd_pcm_hw_params_set_channels(pcm, hw, 2)) < 0) goto fail;

    unsigned actual = rate;
    int dir = 0;
    if ((rc = snd_pcm_hw_params_set_rate_near(pcm, hw, &actual, &dir)) < 0)
        goto fail;
    if (actual != rate) {
        snprintf(err, errn, "@i18n:UAC_RATE_UNSUP|%u", rate);
        return -1;
    }

    unsigned buffer = (unsigned)buffer_ms * 1000u;
    unsigned period = buffer / 4u;
    /* ALSA's in_interrupt lost-interrupt guard uses
     * hw_ptr_buffer_jiffies = buffer_size * HZ / rate, and only fires when
     * hdelta > hw_ptr_buffer_jiffies / 2.  At HZ=100 a 10 ms ring is one
     * jiffy (half = 0): the Sony UAC2 gadget can report a sub-period delta,
     * ALSA then false-adds buffer_size to hw_ptr (XRUN with avail=480) even
     * though capture_append polls every ~2 ms.  A 20 ms floor gives two
     * jiffies (half = 1); worker pointer updates < 10 ms apart keep hdelta
     * at most 1, so the false-wrap branch cannot fire. */
    if (buffer_ms < 20) {
        buffer = 20000u;
        period = 5000u;
    }
    if (period > UAC_STREAM_PERIOD) period = UAC_STREAM_PERIOD;
    if ((rc = snd_pcm_hw_params_set_period_time_near(pcm, hw, &period, 0)) < 0)
        goto fail;
    if ((rc = snd_pcm_hw_params_set_buffer_time_near(pcm, hw, &buffer, 0)) < 0)
        goto fail;
    if ((rc = snd_pcm_hw_params(pcm, hw)) < 0) goto fail;

    snd_pcm_uframes_t bs = 0;
    snd_pcm_hw_params_get_buffer_size(hw, &bs);
    *buf_frames = (int)bs;
    return 0;

fail:
    snprintf(err, errn, "%s", snd_strerror(rc));
    return -1;
}

int open_capture(unsigned rate, int buffer_ms, char *err, size_t errn) {
    int rc = snd_pcm_open(&g.cap, UAC_CAPTURE_DEV, SND_PCM_STREAM_CAPTURE,
                          SND_PCM_NONBLOCK);
    if (rc < 0) {
        snprintf(err, errn, "@i18n:UAC_CAP_OPEN|%s", snd_strerror(rc));
        g.cap = NULL;
        return -1;
    }
    snd_pcm_nonblock(g.cap, 1);
    if (pcm_setup(g.cap, rate, buffer_ms, &g.cap_buf_frames, err, errn) != 0) {
        snd_pcm_close(g.cap);
        g.cap = NULL;
        return -1;
    }
    if ((rc = snd_pcm_prepare(g.cap)) < 0 ||
        (rc = snd_pcm_start(g.cap)) < 0) {
        snprintf(err, errn, "@i18n:UAC_CAP_START|%s", snd_strerror(rc));
        snd_pcm_close(g.cap);
        g.cap = NULL;
        return -1;
    }
    return 0;
}

/* Pick the bridge's playback PCM: a connected A2DP peer wins, otherwise the
 * internal CXD3778GF.  The predefined "bluealsa" PCM is an ALSA plug device,
 * so it accepts the S32_LE/host rate and converts to the negotiated codec. */
static int bt_peer_addr(char *addr, size_t n) {
    BtSnapshot s;
    bt_backend_snapshot(&s);
    if (!s.source_connected || !s.source_addr[0]) return 0;
    snprintf(addr, n, "%s", s.source_addr);
    return 1;
}

static void playback_device(char *dev, size_t n, int *is_bt) {
    char addr[BT_ADDR_LEN];
    if (bt_peer_addr(addr, sizeof(addr))) {
        snprintf(dev, n, "bluealsa:DEV=%s,PROFILE=a2dp", addr);
        *is_bt = 1;
    } else {
        snprintf(dev, n, "%s", UAC_PLAYBACK_DEV);
        *is_bt = 0;
    }
}

int open_playback(const char *dev, unsigned rate, int buffer_ms,
                  char *err, size_t errn) {
    if (!dev || !dev[0]) dev = UAC_PLAYBACK_DEV;
    int rc = snd_pcm_open(&g.play, dev, SND_PCM_STREAM_PLAYBACK,
                          SND_PCM_NONBLOCK);
    if (rc < 0) {
        snprintf(err, errn, "@i18n:UAC_OUT_OPEN|%s|%s", dev, snd_strerror(rc));
        g.play = NULL;
        return -1;
    }
    snd_pcm_nonblock(g.play, 1);
    if (pcm_setup(g.play, rate, buffer_ms, &g.play_buf_frames, err, errn) != 0) {
        snd_pcm_close(g.play);
        g.play = NULL;
        return -1;
    }
    g.play_prepared = 0;
    snprintf(g.play_dev, sizeof(g.play_dev), "%s", dev);
    return 0;
}

void close_playback(void) {
    if (g.play) {
        snd_pcm_drop(g.play);
        snd_pcm_close(g.play);
        g.play = NULL;
    }
    g.play_prepared = 0;
    g.play_buf_frames = 0;
    g.pending_frames = 0;
    g.pending_off = 0;
    g.fade_pos = 0;
    g.play_dev[0] = 0;
    g.play_bt = 0;
}

void scope_reset(void);

void close_stream(void) {
    close_playback();
    if (g.cap) {
        snd_pcm_drop(g.cap);
        snd_pcm_close(g.cap);
        g.cap = NULL;
    }
    if (g_mix_feed) {
        mix_source_drift_enable(MIX_SRC_EXTERNAL, 0);
        mix_source_flush(MIX_SRC_EXTERNAL);
        g_mix_feed = 0;
    } else {
        dsp_route_usbdac_close();
    }
    g.streaming = 0;
    pthread_mutex_lock(&g.mu);
    g.scope_w = 0; g.scope_count = 0;
    if (g.st.state == USB_DAC_STREAMING) g.st.state = USB_DAC_READY;
    g.st.level = 0; g.st.bytes_per_sec = 0;
    pthread_mutex_unlock(&g.mu);
}

void stream_error(const char *msg) {
    close_stream();
    pthread_mutex_lock(&g.mu);
    g.st.state = USB_DAC_ERROR;
    snprintf(g.st.error, sizeof(g.st.error), "%s", msg);
    g.st.level = 0;
    g.st.bytes_per_sec = 0;
    pthread_mutex_unlock(&g.mu);
    uac_log("stream error: %s", msg);
}

void enter_stream(int rate, int bits) {
    char err[96] = "";
    if (g.streaming) close_stream();

    if (bits != 16 && bits != 24 && bits != 32) bits = 32;
    g.rate = rate;
    g.host_bits = bits;
    g.channels = 2;
    g.xrun = 0;
    g.stream_frames = 0;
    g.last_frames = 0;
    scope_reset();
    g.last_stats = now_s();
    g.last_data = g.last_stats;
    g.last_log = g.last_stats;
    g.fade_total = rate / (1000 / UAC_FADE_MS);
    if (g.fade_total < 1) g.fade_total = 1;

    int buffer_ms;
    pthread_mutex_lock(&g.mu);
    buffer_ms = g.buffer_ms;
    pthread_mutex_unlock(&g.mu);

    int buffer_frames = rate * buffer_ms / 1000;
    g.prefill_frames = rate / 50; /* 20 ms */
    if (g.prefill_frames > buffer_frames / 2)
        g.prefill_frames = buffer_frames / 2;
    if (g.prefill_frames < 1) g.prefill_frames = 1;
    if (g.prefill_frames > UAC_PENDING_FRAMES / 2)
        g.prefill_frames = UAC_PENDING_FRAMES / 2;
    g.fade_pos = 0;
    g.level = 0;

    char dev[128];
    int bt = 0;
    playback_device(dev, sizeof(dev), &bt);

    if (open_capture((unsigned)rate, buffer_ms, err, sizeof(err)) != 0) {
        stream_error(err);
        return;
    }
    int mix = mix_is_open();
    if (mix) {
        /* ADR-0091: feed the mix session; no playback device.  The BT bridge
         * route is not supported in mix mode (D6), so the feed always goes to
         * the session regardless of a connected A2DP peer. */
        g_mix_feed = 1;
        if (mix_source_config(MIX_SRC_EXTERNAL, rate, 2) != 0) {
            close_stream();
            stream_error("@i18n:BTSINK_MIX_ERR");
            return;
        }
        mix_source_drift_enable(MIX_SRC_EXTERNAL, 100);
        audio_mix_external_gain_apply(AUDIO_LOUDNESS_ROUTE_USBDAC);
    } else if (open_playback(dev, (unsigned)rate, buffer_ms, err, sizeof(err)) != 0) {
        if (bt) {
            uac_log("BT playback open failed (%s), fallback %s", err,
                    UAC_PLAYBACK_DEV);
            snprintf(dev, sizeof(dev), "%s", UAC_PLAYBACK_DEV);
            bt = 0;
            if (open_playback(dev, (unsigned)rate, buffer_ms, err,
                              sizeof(err)) != 0) {
                close_stream();
                stream_error(err);
                return;
            }
        } else {
            close_stream();
            stream_error(err);
            return;
        }
    }

    g.play_bt = mix ? 0 : bt;
    g.next_route_check = now_s() + 1.0;
    g.bt_retry_until = 0;
    audio_external_output_set_bt(mix ? 0 : bt);
    if (!mix && bt) bt_backend_set_volume(audio_external_output_volume());

    g.latency_ms = (g.cap_buf_frames + g.play_buf_frames) * 1000 / rate;
    if (!mix) dsp_route_usbdac_open(rate);
    g.streaming = 1;

    pthread_mutex_lock(&g.mu);
    g.st.state = USB_DAC_STREAMING;
    g.st.rate = rate;
    g.st.bits = bits;
    g.st.channels = 2;
    snprintf(g.st.format, sizeof(g.st.format), "PCM");
    g.st.latency_ms = g.latency_ms;
    g.st.buffer_ms = buffer_ms;
    g.st.bytes_per_sec = 0;
    g.st.level = 0;
    g.st.error[0] = 0;
    snprintf(g.st.alt, sizeof(g.st.alt),
             bt ? "UAC2 · PCM / BT" : "UAC2 · PCM");
    snprintf(g.st.endpoint, sizeof(g.st.endpoint), "ISO OUT / ISO IN");
    pthread_mutex_unlock(&g.mu);

    uac_log("stream start rate=%d bits=%d dev=%s bt=%d cap_buf=%d play_buf=%d latency=%dms",
            rate, bits, g.play_dev, bt, g.cap_buf_frames, g.play_buf_frames,
            g.latency_ms);
}

/* Follow the BT peer while a USB DAC stream is live.  Opening BlueALSA can
 * fail while the A2DP transport is still coming up; keep the local route then
 * and retry at most every 5 s.  Capture stays open across the switch, so only
 * the playback side (and its pending frames) is rebuilt. */
void route_check(void) {
    if (!g.streaming) return;
    /* Mix mode feeds the session; the BT bridge route is unsupported (D6)
     * and there is no playback device to switch. */
    if (g_mix_feed) return;
    double now = now_s();
    if (now < g.next_route_check) return;
    g.next_route_check = now + 1.0;

    char dev[128];
    int bt = 0;
    playback_device(dev, sizeof(dev), &bt);
    if (!strcmp(dev, g.play_dev)) return;
    if (bt && now < g.bt_retry_until) return;

    int rate;
    int buffer_ms;
    pthread_mutex_lock(&g.mu);
    rate = g.rate;
    buffer_ms = g.buffer_ms;
    pthread_mutex_unlock(&g.mu);
    if (rate <= 0) return;

    char old[128];
    snprintf(old, sizeof(old), "%s", g.play_dev);
    uac_log("route %s -> %s", old[0] ? old : "?",
            bt ? "bluetooth" : UAC_PLAYBACK_DEV);
    close_playback();

    char err[96] = "";
    if (open_playback(dev, (unsigned)rate, buffer_ms, err, sizeof(err)) != 0) {
        if (bt) {
            g.bt_retry_until = now + 5.0;
            uac_log("BT playback open failed (%s), fallback %s", err,
                    UAC_PLAYBACK_DEV);
            snprintf(dev, sizeof(dev), "%s", UAC_PLAYBACK_DEV);
            bt = 0;
            if (open_playback(dev, (unsigned)rate, buffer_ms, err,
                              sizeof(err)) != 0) {
                stream_error("@i18n:UAC_NO_OUTPUT");
                return;
            }
        } else {
            stream_error("@i18n:UAC_LOCAL_SWITCH");
            return;
        }
    }

    g.play_bt = bt;
    g.fade_pos = 0;
    audio_external_output_set_bt(bt);
    if (bt) bt_backend_set_volume(audio_external_output_volume());
    g.latency_ms = (g.cap_buf_frames + g.play_buf_frames) * 1000 / rate;
    pthread_mutex_lock(&g.mu);
    g.st.latency_ms = g.latency_ms;
    g.st.buffer_ms = buffer_ms;
    snprintf(g.st.alt, sizeof(g.st.alt),
             bt ? "UAC2 · PCM / BT" : "UAC2 · PCM");
    pthread_mutex_unlock(&g.mu);
    uac_log("route now %s bt=%d cap_buf=%d play_buf=%d",
            g.play_dev, bt, g.cap_buf_frames, g.play_buf_frames);
}

void scope_reset(void) {
    pthread_mutex_lock(&g.mu);
    g.scope_w = 0;
    g.scope_count = 0;
    g.scope_rate = g.rate;
    pthread_mutex_unlock(&g.mu);
}

void scope_push(const int32_t *frames, int count) {
    if (count <= 0) return;
    pthread_mutex_lock(&g.mu);
    for (int i = 0; i < count; i++) {
        g.scope[g.scope_w * 2] = frames[i * 2];
        g.scope[g.scope_w * 2 + 1] = frames[i * 2 + 1];
        g.scope_w = (g.scope_w + 1) % UAC_SCOPE_FRAMES;
        if (g.scope_count < UAC_SCOPE_FRAMES) g.scope_count++;
    }
    g.scope_rate = g.rate;
    pthread_mutex_unlock(&g.mu);
}

int capture_append(void) {
    int bms;
    pthread_mutex_lock(&g.mu);
    bms = g.buffer_ms;
    pthread_mutex_unlock(&g.mu);
    int budget_ms = bms < 20 ? bms : 20;
    int max_read = g.rate * budget_ms / 1000;
    if (max_read < 1) max_read = 1;
    if (max_read > UAC_READ_FRAMES) max_read = UAC_READ_FRAMES;
    snd_pcm_sframes_t n = snd_pcm_readi(g.cap, g.capbuf, max_read);
    if (n == -EAGAIN) return 0;
    if (n < 0) {
        if (n == -EPIPE || n == -ESTRPIPE) {
            int startup = (!g.play_prepared && g.stream_frames == 0);
            if (snd_pcm_recover(g.cap, (int)n, 1) < 0) {
                stream_error("@i18n:UAC_CAP_XRUN");
                return -1;
            }
            if (!startup) g.xrun++;
            uac_log("capture %s (%s)", startup ? "startup recover" : "recover",
                    snd_strerror((int)n));
            return 0;
        }
        stream_error("@i18n:UAC_CAP_READ");
        return -1;
    }
    if (n == 0) return 0;

    /* The scope gets every captured frame; the playback pending buffer may
     * accept fewer, but the trace should not have holes. */
    scope_push(g.capbuf, (int)n);

    int frames = (int)n;
    int room = g_mix_feed ? UAC_READ_FRAMES : UAC_PENDING_FRAMES - g.pending_frames;
    if (frames > room) frames = room;
    if (frames <= 0) return 0;

    int hw_volume = audio_external_output_hw_volume();
    int volume = audio_external_output_volume();
    /* Per-route loudness target (ADR-0087): the host's stream loudness is
     * unknown, so the target is a fixed headroom trim.  Applied on top of the
     * volume policy, so it also works while the DAC table owns the level.
     * In mix mode the trim moves to the source's mix gain (ADR-0091). */
    int trim_q20 = g_mix_feed ? AUDIO_GAIN_UNITY_Q20
                              : audio_external_trim_q20(AUDIO_LOUDNESS_ROUTE_USBDAC);
    int fade_total = g.fade_total > 0 ? g.fade_total : 1;
    int32_t *dst = g.pending + (g_mix_feed ? 0 : g.pending_frames) * 2;
    int32_t peak = 0;

    for (int i = 0; i < frames; i++) {
        int gain = 10000;
        if (g.fade_pos < fade_total)
            gain = (int)((int64_t)g.fade_pos * 10000 / fade_total);
        if (!hw_volume) gain = gain * volume / 120;
        for (int c = 0; c < 2; c++) {
            int32_t sv = g.capbuf[i * 2 + c];
            int64_t v = (int64_t)sv * gain / 10000;
            if (trim_q20 != AUDIO_GAIN_UNITY_Q20)
                v = (v * (int64_t)trim_q20 + (1LL << 19)) >> 20;
            if (v > 2147483647LL) v = 2147483647LL;
            if (v < -2147483648LL) v = -2147483648LL;
            dst[i * 2 + c] = (int32_t)v;
            int64_t a = v < 0 ? -v : v;
            if (a > peak) peak = (int32_t)(a > 2147483647LL ? 2147483647LL : a);
        }
        if (g.fade_pos < fade_total) g.fade_pos++;
    }

    if (!g_mix_feed) {
        frames = (int)dsp_route_usbdac_process(dst, (size_t)frames, (size_t)room);
        audio_channel_process_s32(dst, (size_t)frames, 2,
                                  audio_settings_mono(), audio_settings_balance());
    }
    g.level = (int)(sqrt((double)peak / 2147483648.0) * 100.0);
    if (g.level < 0) g.level = 0;
    if (g.level > 100) g.level = 100;
    if (g_mix_feed) {
        /* Drop-oldest on the external source bounds latency and keeps this
         * worker free for STOP/rate-change/heartbeat handling. */
        if (mix_feed(MIX_SRC_EXTERNAL, dst, (size_t)frames) < 0) return -1;
        /* Review P2: account the frames here too - the early return used to
         * bypass the only frame counter, breaking session stats and making
         * every capture recovery look like a startup one (no xrun counted). */
        g.stream_frames += (uint64_t)frames;
        /* Review round 2 P2: the session byte counter too. */
        g.session_bytes += (uint64_t)frames * (uint64_t)g.channels *
                           (uint64_t)(g.host_bits / 8);
        g.last_data = now_s();
        return frames;
    }
    g.pending_frames += frames;
    g.last_data = now_s();
    return frames;
}

/* A live BlueALSA route can vanish before the next route_check() (the peer
 * disconnects; writes then fail with ENODEV/EIO).  Rebuild the playback side
 * on the internal DAC and keep the capture stream alive, matching the
 * startup/open-failure fallback in route_check().  Returns -1 after publishing
 * stream_error when the local fallback cannot be opened either. */
static int bt_fallback_local(void) {
    int rate = g.rate;
    if (!g.play_bt || rate <= 0) return -1;
    int buffer_ms;
    pthread_mutex_lock(&g.mu);
    buffer_ms = g.buffer_ms;
    pthread_mutex_unlock(&g.mu);
    char err[96] = "";
    uac_log("BT playback lost, fallback %s", UAC_PLAYBACK_DEV);
    close_playback();
    g.bt_retry_until = now_s() + 5.0;
    if (open_playback(UAC_PLAYBACK_DEV, (unsigned)rate, buffer_ms,
                      err, sizeof(err)) != 0) {
        stream_error("@i18n:UAC_NO_OUTPUT");
        return -1;
    }
    g.play_bt = 0;
    g.fade_pos = 0;
    audio_external_output_set_bt(0);
    g.latency_ms = (g.cap_buf_frames + g.play_buf_frames) * 1000 / rate;
    pthread_mutex_lock(&g.mu);
    g.st.latency_ms = g.latency_ms;
    g.st.buffer_ms = buffer_ms;
    snprintf(g.st.alt, sizeof(g.st.alt), "UAC2 · PCM");
    g.st.error[0] = 0;
    pthread_mutex_unlock(&g.mu);
    return 0;
}

int playback_write_pending(void) {
    if (g_mix_feed) return 0;
    while (g.pending_off < g.pending_frames) {
        if (!g.play_prepared) {
            int rc = snd_pcm_prepare(g.play);
            if (rc < 0) {
                if (g.play_bt) {
                    if (bt_fallback_local() == 0) return 0;
                    return -1;
                }
                stream_error("@i18n:UAC_OUT_PREP");
                return -1;
            }
            g.play_prepared = 1;
        }
        snd_pcm_sframes_t w = snd_pcm_writei(
            g.play, g.pending + g.pending_off * 2,
            (snd_pcm_uframes_t)(g.pending_frames - g.pending_off));
        if (w == -EAGAIN) return 0;
        if (w < 0) {
            if (w == -EPIPE || w == -ESTRPIPE) {
                if (snd_pcm_recover(g.play, (int)w, 1) < 0) {
                    if (g.play_bt) {
                        if (bt_fallback_local() == 0) return 0;
                        return -1;
                    }
                    stream_error("@i18n:UAC_OUT_XRUN");
                    return -1;
                }
                g.play_prepared = 0; g.xrun++;
                g.pending_frames = 0; g.pending_off = 0;
                dsp_route_usbdac_discontinuity();
                uac_log("playback recover (%s)", snd_strerror((int)w));
                return 0;
            }
            if (g.play_bt) {
                if (bt_fallback_local() == 0) return 0;
                return -1;
            }
            stream_error("@i18n:BTSINK_WRITE_ERR");
            return -1;
        }
        if (w == 0) return 0;
        g.pending_off += (int)w;
        g.stream_frames += (uint64_t)w;
        g.session_bytes += (uint64_t)w * (uint64_t)g.channels *
                           (uint64_t)(g.host_bits / 8);
    }
    g.pending_frames = 0;
    g.pending_off = 0;
    return 0;
}

int pump_stream(void) {
    if (!g.streaming) return 0;

    if (!g.play_prepared) {
        /* Accumulate at least one quarter of the playback buffer before the
         * first write.  A tiny first write starts the DAC with an almost empty
         * ring and produces the "Broken pipe" pop we saw during bring-up. */
        while (g.pending_frames < g.prefill_frames) {
            int got = capture_append();
            if (got < 0) return -1;
            if (got == 0) break;
        }
        if (g.pending_frames < g.prefill_frames) return 0;
    }
    /* Poll capture every wake even when playback still holds pending frames;
     * a partial/backpressured playback write must not leave the capture ALSA
     * hw_ptr_jiffies stale for more than one HZ=100 jiffy. */
    if (capture_append() < 0) return -1;

    return playback_write_pending();
}

#endif /* !MUSICOS_HOST */
