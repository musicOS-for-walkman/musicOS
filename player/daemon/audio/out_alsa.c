/* audio_out_alsa.c - device output: ALSA PCM, DAC volume table, amixer.
 *
 * See audio_output.h for why this is a separate file.  The desktop build links
 * audio_out_sdl.c instead; both implement audio_out_ops.
 */
#include "daemon/audio/engine.h"
#include "daemon/audio/audio_settings.h"
#include "daemon/audio/channel_dsp.h"
#include "daemon/audio/jack.h"
#include "daemon/audio/volume_cal.h"
#include "shared/log.h"
#include "shared/fsutil.h"
#include "daemon/audio/sample_convert.h"

#include <alsa/asoundlib.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>



int audio_clamp_volume(int v);

#define WRITER_WAIT_MS 10

static snd_pcm_t *g_pcm;
static int g_can_pause;
static snd_pcm_format_t g_fmt;
static int g_channels;
static uint8_t *g_scratch;   /* conversion buffer for S16/S24 wire formats */

/* Output-session state (ADR-0091 stage 1).  Run flag, negotiated spec and
 * xrun stats belong to whoever holds the device - the local writer or the
 * mix thread - not to the engine, so a local stop/restart cannot stop a
 * shared output.  Device *selection* (g_eng.pcm_device / bt_output) stays a
 * global route setting. */
static struct {
    int run;
    OutputSpec spec;
    long xruns;
} g_sess;

static long out_xruns(void) {
    return g_sess.xruns;
}

static int format_bits(snd_pcm_format_t f) {
    switch (f) {
    case SND_PCM_FORMAT_S16_LE: return 16;
    case SND_PCM_FORMAT_S24_LE: return 24;
    case SND_PCM_FORMAT_S32_LE: return 32;
    default: return 0;
    }
}

/* Pick the closest container the PCM supports.  S24 falls back to S32 (still
 * lossless for 24-bit data) and then S16; a 32-bit source only degrades to S16
 * if the hardware exposes neither 32 nor 24 bit. */
static snd_pcm_format_t pick_format(snd_pcm_hw_params_t *hw, int want) {
    snd_pcm_format_t cand[3];
    int n = 0;
    if (want >= 32) {
        cand[n++] = SND_PCM_FORMAT_S32_LE;
    } else if (want >= 24) {
        cand[n++] = SND_PCM_FORMAT_S24_LE;
        cand[n++] = SND_PCM_FORMAT_S32_LE;
    }
    cand[n++] = SND_PCM_FORMAT_S16_LE;
    for (int i = 0; i < n; i++) {
        if (snd_pcm_hw_params_test_format(g_pcm, hw, cand[i]) == 0)
            return cand[i];
    }
    return SND_PCM_FORMAT_UNKNOWN;
}

static int pcm_is_bt(void) {
    return g_eng.bt_output;
}

/* Volume used to be two `amixer` processes per step, i.e. one fork+exec pair
 * every 90 ms while a volume key repeats.  The same two controls (the Master
 * percentage/mute and the 0..120 DAC table) are simple mixer elements, so the
 * hot path keeps an attached snd_mixer and writes them directly.  Only a
 * missing control - an unexpected card layout - falls back to the old shell
 * command, and it says so once. */
static pthread_mutex_t g_mix_mu = PTHREAD_MUTEX_INITIALIZER;
static snd_mixer_t *g_mixer;
static snd_mixer_elem_t *g_master;
static snd_mixer_elem_t *g_master_vol;
static int g_mix_warned;

static snd_mixer_elem_t *find_selem(const char *name) {
    for (snd_mixer_elem_t *e = snd_mixer_first_elem(g_mixer); e;
         e = snd_mixer_elem_next(e)) {
        if (snd_mixer_selem_is_active(e) &&
            !strcmp(snd_mixer_selem_get_name(e), name))
            return e;
    }
    return NULL;
}

static int mixer_ready(void) {
    if (g_mixer) return 0;
    snd_mixer_t *m = NULL;
    int rc = snd_mixer_open(&m, 0);
    if (rc == 0) rc = snd_mixer_attach(m, "hw:0");
    if (rc == 0) rc = snd_mixer_selem_register(m, NULL, NULL);
    if (rc == 0) rc = snd_mixer_load(m);
    if (rc != 0) {
        if (m) snd_mixer_close(m);
        if (!g_mix_warned) {
            g_mix_warned = 1;
            LOG_W("audio", "ALSA mixer unavailable (%s), using amixer\n",
                  snd_strerror(rc));
        }
        return -1;
    }
    g_mixer = m;
    g_master = find_selem("Master");
    g_master_vol = find_selem("master volume");
    return 0;
}

static void amixer_fallback(int pct, int raw) {
    char cmd[256];
    snprintf(cmd, sizeof(cmd),
             "amixer -c 0 sset Master %d %s >/dev/null 2>&1; "
             "amixer -c 0 sset 'master volume' %d >/dev/null 2>&1",
             pct, pct > 0 ? "unmute" : "mute", raw);
    (void)proc_system(cmd);
}

static void apply_volume(int v, int trim_steps) {
    v = audio_clamp_volume(v);
    int raw = v + trim_steps;
    if (raw < 0) raw = 0;
    if (raw > 120) raw = 120;
    /* Two different axes on purpose: `master volume` is the 0..120 DAC table
     * and takes the raw step (user volume + trims), `Master` is a 0..100
     * percentage and must not be fed the 0..120 raw number (ADR-0083). */
    int pct = volume_cal_master_pct(v);

    pthread_mutex_lock(&g_mix_mu);
    int ok = mixer_ready() == 0 && g_master;
    if (ok) {
        long lo = 0, hi = 0;
        if (snd_mixer_selem_get_playback_volume_range(g_master, &lo, &hi) == 0 &&
            hi > lo) {
            long target = lo + (hi - lo) * pct / 100;
            snd_mixer_selem_set_playback_volume_all(g_master, target);
            if (snd_mixer_selem_has_playback_switch(g_master))
                snd_mixer_selem_set_playback_switch_all(g_master, v > 0);
        } else {
            ok = 0;
        }
    }
    if (ok && g_master_vol) {
        long lo = 0, hi = 0;
        if (snd_mixer_selem_get_playback_volume_range(g_master_vol,
                                                      &lo, &hi) == 0) {
            long target = raw;
            if (target < lo) target = lo;
            if (target > hi) target = hi;
            snd_mixer_selem_set_playback_volume_all(g_master_vol, target);
        }
    }
    pthread_mutex_unlock(&g_mix_mu);
    if (!ok) amixer_fallback(pct, raw);
}

static int load_volume_table(void) {
    const char *path = "/opt3/musicOS/data/dac/ovt.bin";
    int fd_in = open(path, O_RDONLY | O_CLOEXEC);
    if (fd_in < 0) return -1;
    off_t sz = lseek(fd_in, 0, SEEK_END);
    if (sz <= 0 || lseek(fd_in, 0, SEEK_SET) < 0) { close(fd_in); return -1; }
    unsigned char *buf = (unsigned char *)malloc((size_t)sz);
    if (!buf) { close(fd_in); return -1; }
    ssize_t got = 0;
    while (got < sz) {
        ssize_t n = read(fd_in, buf + got, (size_t)(sz - got));
        if (n <= 0) break;
        got += n;
    }
    close(fd_in);
    if (got != sz) { free(buf); return -1; }
    int fd = open("/proc/icx_audio_cxd3778gf_data/ovt", O_WRONLY | O_CLOEXEC);
    if (fd < 0) { free(buf); return -1; }
    ssize_t done = 0;
    while (done < sz) {
        ssize_t n = write(fd, buf + done, (size_t)(sz - done));
        if (n <= 0) break;
        done += n;
    }
    close(fd);
    free(buf);
    return done == sz ? 0 : -1;
}

/* Route selection only: output device, amp and the two gain-mode fields.
 *
 * `Master` is deliberately left alone here.  apply_volume() owns that control
 * (raw 0..120 -> 0..100 %, ADR-0083), and forcing it to 100 % on a jack/gain
 * refresh would open a full-scale window while audio is already flowing -
 * the same class of bug UI-79 fixed for `master volume`. */
static void apply_route(void) {
    /* The codec switch class only reports the last plug event, so use the
     * per-jack statuses: 4.4 mm (BTL) has priority while seated and a pulled
     * BTL plug falls back to a still-seated 3.5 mm jack (SE). */
    int route = jack_route_read();
    int btl = route == JACK_ROUTE_BTL;
    int high = audio_high_gain();
    char cmd[768];
    snprintf(cmd, sizeof(cmd),
             "amixer -c 0 sset 'analog playback mute' off >/dev/null 2>&1; "
             "amixer -c 0 sset 'output device' headphone >/dev/null 2>&1; "
             "amixer -c 0 sset 'headphone amp' %s >/dev/null 2>&1; "
             "amixer -c 0 sset 'headphone smaster se gain mode' %s >/dev/null 2>&1; "
             "amixer -c 0 sset 'headphone smaster btl gain mode' %s >/dev/null 2>&1",
             btl ? "smaster-btl" : "smaster-se",
             high ? "high" : "normal",
             high ? "high" : "normal");
    (void)proc_system(cmd);
    LOG_I("audio", "output amp=%s gain=%s (route=%d h2w=%d)\n",
          btl ? "btl" : "se", high ? "high" : "normal", route, jack_raw_read());
}

/* Full prepare, used once when the mixer is (re)initialised before a stream
 * starts: the codec has no state yet, so `Master` is forced to unity.  While
 * hardware volume is unavailable the software gain in the writer is the only
 * control, and leaving `Master` at a stale percentage would attenuate twice. */
static void apply_mixer(void) {
    (void)proc_system("amixer -c 0 sset Master 100 unmute >/dev/null 2>&1");
    apply_route();
}

/* One attempt at configuring the PCM.  force16 is the retry used after
 * hw_params() rejected the rate+format combination. */
static int open_attempt(OutputSpec *spec, int force16) {
    int err = snd_pcm_open(&g_pcm, g_eng.pcm_device, SND_PCM_STREAM_PLAYBACK,
                           SND_PCM_NONBLOCK);
    if (err < 0) {
        LOG_I("audio", "open %s: %s\n", g_eng.pcm_device, snd_strerror(err));
        return -1;
    }

    snd_pcm_hw_params_t *hw;
    snd_pcm_sw_params_t *sw;
    snd_pcm_hw_params_alloca(&hw);
    snd_pcm_sw_params_alloca(&sw);
    if ((err = snd_pcm_hw_params_any(g_pcm, hw)) < 0) goto fail;
    if ((err = snd_pcm_hw_params_set_access(g_pcm, hw,
                                            SND_PCM_ACCESS_RW_INTERLEAVED)) < 0) goto fail;
    if ((err = snd_pcm_hw_params_set_channels(g_pcm, hw, (unsigned)spec->channels)) < 0) goto fail;

    /* Set the rate before probing formats: some PCMs expose a rate-dependent
     * format mask, and a 24-bit request at an exotic rate must fail here
     * rather than halfway through hw_params(). */
    unsigned req_rate = spec->rate;
    err = snd_pcm_hw_params_set_rate(g_pcm, hw, req_rate, 0);
    if (err < 0 && pcm_is_bt()) {
        /* The engine resamples to the negotiated codec rate.  Accept a
         * near rate only when it is exactly that rate; silently opening at a
         * different clock would play the resampled stream at the wrong
         * pitch. */
        unsigned near = req_rate;
        if (snd_pcm_hw_params_set_rate_near(g_pcm, hw, &near, 0) >= 0 &&
            near == req_rate) {
            spec->rate = near;
            err = 0;
        } else {
            LOG_I("audio", "BT rate %u not available on %s (near %u)\n",
                    req_rate, g_eng.pcm_device, near);
        }
    }
    if (err < 0) {
        LOG_I("audio", "rate %u not exact on %s: %s\n",
                req_rate, g_eng.pcm_device, snd_strerror(err));
        goto fail;
    }

    /* A2DP/BlueALSA only carries S16; everything else follows the source. */
    int want = force16 ? 16 : (pcm_is_bt() ? 16 : spec->bits);
    g_fmt = pick_format(hw, want);
    if (g_fmt == SND_PCM_FORMAT_UNKNOWN) {
        err = -EINVAL;
        LOG_I("audio", "no S16/S24/S32 format on %s\n", g_eng.pcm_device);
        goto fail;
    }
    if ((err = snd_pcm_hw_params_set_format(g_pcm, hw, g_fmt)) < 0) goto fail;
    spec->bits = format_bits(g_fmt);
    if (spec->bits < want)
        LOG_I("audio", "%s: %d-bit request fell back to %d-bit (%s)\n",
                g_eng.pcm_device, want, spec->bits, snd_pcm_format_name(g_fmt));

    unsigned buffer_us = 100000; /* 100 ms */
    unsigned period_us = 20000;  /* 20 ms */
    (void)snd_pcm_hw_params_set_buffer_time_near(g_pcm, hw, &buffer_us, 0);
    (void)snd_pcm_hw_params_set_period_time_near(g_pcm, hw, &period_us, 0);
    if ((err = snd_pcm_hw_params(g_pcm, hw)) < 0) goto fail;

    unsigned actual_rate = 0;
    (void)snd_pcm_hw_params_get_rate(hw, &actual_rate, 0);
    if (actual_rate > 0) spec->rate = actual_rate;
    g_can_pause = snd_pcm_hw_params_can_pause(hw);

    snd_pcm_uframes_t buffer_size = 0, period_size = 0;
    (void)snd_pcm_hw_params_get_buffer_size(hw, &buffer_size);
    (void)snd_pcm_hw_params_get_period_size(hw, &period_size, 0);
    if ((err = snd_pcm_sw_params_current(g_pcm, sw)) < 0) goto fail;
    if (period_size > 0)
        (void)snd_pcm_sw_params_set_start_threshold(g_pcm, sw, period_size);
    if (buffer_size > 1)
        (void)snd_pcm_sw_params_set_stop_threshold(g_pcm, sw, buffer_size - 1);
    (void)snd_pcm_sw_params_set_silence_threshold(g_pcm, sw, buffer_size / 2);
    if ((err = snd_pcm_sw_params(g_pcm, sw)) < 0) goto fail;
    if ((err = snd_pcm_prepare(g_pcm)) < 0) goto fail;
    (void)snd_pcm_nonblock(g_pcm, 1);

    g_channels = spec->channels;
    g_scratch = (uint8_t *)malloc((size_t)OUT_MAX_FRAMES * (size_t)g_channels * 4);
    if (!g_scratch) { err = -ENOMEM; goto fail; }

    LOG_I("audio", "%s %u Hz %d ch %s buffer=%lu period=%lu pause=%d\n",
            g_eng.pcm_device, spec->rate, spec->channels, snd_pcm_format_name(g_fmt),
            (unsigned long)buffer_size, (unsigned long)period_size, g_can_pause);
    return 0;

fail:
    LOG_I("audio", "params %s: %s\n", g_eng.pcm_device, snd_strerror(err));
    free(g_scratch);
    g_scratch = NULL;
    if (g_pcm) {
        snd_pcm_close(g_pcm);
        g_pcm = NULL;
    }
    return -1;
}

static int out_open(OutputSpec *spec) {
    if (g_pcm) return 0;
    int want = spec->bits;
    int rc = open_attempt(spec, 0);
    if (rc != 0 && !pcm_is_bt() && want > 16) {
        LOG_I("audio", "%s: retrying at S16_LE after format/rate failure\n",
                g_eng.pcm_device);
        spec->bits = 16;
        rc = open_attempt(spec, 1);
    }
    if (rc == 0) {
        g_sess.spec = *spec;
        g_sess.run = 1;
        g_sess.xruns = 0;
    }
    return rc;
}

static void out_close(int drain) {
    g_sess.run = 0;   /* wake a writer blocked in out_write() */
    if (!g_pcm) return;
    if (drain && !pcm_is_bt()) {
        /* The PCM is opened SND_PCM_NONBLOCK, so snd_pcm_drain() returns
         * -EAGAIN until the ring has actually emptied.  Calling it once and
         * closing immediately truncated the tail of the last chunk.  Wait in
         * bounded slices; drop only as a last resort after ~2 s. */
        int rc;
        int waited_ms = 0;
        do {
            rc = snd_pcm_drain(g_pcm);
            if (rc != -EAGAIN) break;
            if (snd_pcm_wait(g_pcm, 20) < 0 && errno != EINTR) break;
            waited_ms += 20;
        } while (waited_ms < 2000);
        if (rc == -EAGAIN) {
            LOG_I("audio", "%s: drain timeout, dropping tail\n", g_eng.pcm_device);
            snd_pcm_drop(g_pcm);
        }
    } else {
        snd_pcm_drop(g_pcm);
    }
    snd_pcm_close(g_pcm);
    g_pcm = NULL;
    free(g_scratch);
    g_scratch = NULL;
    g_channels = 0;
}

static int out_prepare(void) {
    if (!g_pcm) return -1;
    return snd_pcm_prepare(g_pcm);
}

static int out_start(void) {
    if (!g_pcm) return -1;
    snd_pcm_state_t st = snd_pcm_state(g_pcm);
    if (st == SND_PCM_STATE_PREPARED)
        return snd_pcm_start(g_pcm);
    return 0;
}

static int out_drop(void) {
    if (!g_pcm) return -1;
    return snd_pcm_drop(g_pcm);
}

static int out_pause(int enable) {
    if (!g_pcm || !g_can_pause) return -1;
    return snd_pcm_pause(g_pcm, enable ? 1 : 0);
}

static ssize_t out_write(const int32_t *buf, size_t frames) {
    if (!g_pcm) return -1;
    const int32_t *src = buf;
    size_t samples = frames * (size_t)g_channels;
    int mono = audio_settings_mono();
    int balance = audio_settings_balance();
    if ((mono || balance != 0) && g_scratch && frames <= OUT_MAX_FRAMES) {
        int32_t *tmp = (int32_t *)g_scratch;
        memcpy(tmp, buf, samples * sizeof(int32_t));
        audio_channel_process_s32(tmp, frames, g_channels, mono, balance);
        src = tmp;
    }
    const void *data = src;
    if (g_fmt == SND_PCM_FORMAT_S16_LE) {
        int16_t *d = (int16_t *)g_scratch;
        for (size_t i = 0; i < samples; i++) d[i] = audio_s32_to_s16(src[i]);
        data = d;
    } else if (g_fmt == SND_PCM_FORMAT_S24_LE) {
        int32_t *d = (int32_t *)g_scratch;
        for (size_t i = 0; i < samples; i++) d[i] = audio_s32_to_s24(src[i]);
        data = d;
    }
    for (;;) {
        if (!g_sess.run) return 0;
        /* Wait for ring space before writing.  The PCM is non-blocking, so a
         * write into a full ring returns -EAGAIN and the vendor driver logs
         * every occurrence ("[USB]snd_pcm_playback_ioctl1 ... error:-11"):
         * one chunk every 10 ms meant ~100 lines/s, which overwrote dmesg
         * within seconds and hid boot-time messages. */
        snd_pcm_sframes_t avail = snd_pcm_avail_update(g_pcm);
        if (avail == -EPIPE || avail == -ESTRPIPE) {
            g_sess.xruns++;
            if (snd_pcm_recover(g_pcm, (int)avail, 1) < 0) return -1;
            continue;
        }
        if (avail >= 0 && (size_t)avail < frames) {
            (void)snd_pcm_wait(g_pcm, WRITER_WAIT_MS);
            continue;
        }
        snd_pcm_sframes_t w = snd_pcm_writei(g_pcm, data, frames);
        if (w == -EAGAIN) {
            (void)snd_pcm_wait(g_pcm, WRITER_WAIT_MS);
            continue;
        }
        if (w == -EPIPE || w == -ESTRPIPE || w == -EINTR) {
            g_sess.xruns++;
            if (snd_pcm_recover(g_pcm, (int)w, 1) < 0) return -1;
            continue;
        }
        if (w < 0) return -1;
        return (ssize_t)w;
    }
}

static long out_delay_frames_local(void) {
    if (!g_pcm) return 0;
    snd_pcm_sframes_t delay = 0;
    if (snd_pcm_delay(g_pcm, &delay) < 0 || delay < 0) return 0;
    return (long)delay;
}

static int out_device_settable(void) {
    return g_pcm == 0;
}

static int out_volume_table_ready(void) {
    return load_volume_table();
}

static void out_hw_volume_set(int volume, int trim_steps) {
    apply_volume(volume, trim_steps);
}

/* Calibration writes the DAC table index directly.  This bypasses both the
 * user-volume mapping and the EQ compensation offset on purpose: the tool is
 * measuring the table's own dB curve. */
static void out_hw_volume_raw_set(int raw) {
    if (raw < 0) raw = 0;
    if (raw > 120) raw = 120;
    pthread_mutex_lock(&g_mix_mu);
    int ok = mixer_ready() == 0 && g_master_vol;
    if (ok) {
        long lo = 0, hi = 0;
        if (snd_mixer_selem_get_playback_volume_range(g_master_vol, &lo, &hi) == 0) {
            long target = raw;
            if (target < lo) target = lo;
            if (target > hi) target = hi;
            snd_mixer_selem_set_playback_volume_all(g_master_vol, target);
        } else {
            ok = 0;
        }
    }
    pthread_mutex_unlock(&g_mix_mu);
    if (!ok) {
        char cmd[128];
        snprintf(cmd, sizeof(cmd),
                 "amixer -c 0 sset 'master volume' %d >/dev/null 2>&1", raw);
        (void)proc_system(cmd);
    }
    LOG_I("volume", "cal raw step %d\n", raw);
}

static void out_mixer_prepare(int is_bt) {
    if (is_bt) return;
    apply_mixer();
    (void)proc_system(
        "amixer -c 0 sset 'l balance volume' 0 >/dev/null 2>&1; "
        "amixer -c 0 sset 'r balance volume' 0 >/dev/null 2>&1");
}

const AudioOutputOps audio_out_ops = {
    .open = out_open,
    .close = out_close,
    .prepare = out_prepare,
    .start = out_start,
    .drop = out_drop,
    .pause = out_pause,
    .write = out_write,
    .delay_frames = out_delay_frames_local,
    .device_settable = out_device_settable,
    .volume_table_ready = out_volume_table_ready,
    .hw_volume_set = out_hw_volume_set,
    .hw_volume_raw_set = out_hw_volume_raw_set,
    .mixer_prepare = out_mixer_prepare,
    .refresh_mixer = apply_route,
    .xruns = out_xruns,
};
