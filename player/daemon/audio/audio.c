/* audio.c - media decoder thread -> PCM FIFO -> output writer thread.
 *
 * Codec/container support lives behind media.h.  This file owns the output
 * spec, ALSA/SDL timing, pause/seek policy, the same-spec gapless switch,
 * volume and the visualizer ring.
 *
 * v2 notes (2026-10-27):
 * - ALSA parameters are set explicitly; no snd_pcm_set_params()/implicit
 *   plug resampling for the local DAC.
 * - The writer owns the PCM.  Pause/seek are handled there so the UI never
 *   blocks on a 500 ms write.
 * - Position is derived from written frames minus output delay (audible
 *   position), not from decoder output.
 * - Same-rate/format next tracks can be swapped without closing the PCM.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "daemon/audio/audio.h"
#include "shared/log.h"
#include "daemon/audio/engine.h"
#include "daemon/audio/fx.h"
#include "daemon/audio/mix.h"
#include "daemon/audio/sfx.h"
#include "daemon/media/media.h"

AudioEngine g_eng = {
    .mu = PTHREAD_MUTEX_INITIALIZER,
    .cv = PTHREAD_COND_INITIALIZER,
    .rate = 44100,
    .channels = 2,
    .src_bits = 16,
    .spec = {44100, 2, 16},
    .pcm_device = "hw:0,0",
    .seek_sec = -1.0,
    .seek_target = -1.0,
    .seek_display_sec = -1.0,
    .ring_mu = PTHREAD_MUTEX_INITIALIZER,
};

#include "daemon/audio/output.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>



/* USB DAC mode owns the output while audio.c's decoder/writer are stopped.
 * Keep the hardware volume path live for the volume keys and the bridge. */


/* Output PCM.  Default is the internal CXD3778GF; BT source mode sets this to
 * "bluealsa:DEV=...,PROFILE=a2dp" before starting playback.  hw_volume is
 * disabled for external PCMs so the local DAC mixer is not touched. */
static int pcm_is_bt(void);

/* Audible-position ledger, pause/seek state, same-spec gapless boundary,
 * ALSA xrun counter, and decoded S32 PCM FIFO live on AudioEngine g_eng
 * (see audio/engine.h, decoder.c, and writer.c). */

/* Volume state lives in audio/volume.c; the gain decision and the external
 * gate are read here through the audio-layer-private header (A9: no bare
 * extern in a .c). */
#include "daemon/audio/internal.h"

/* Selects hardware or software volume for the stream about to start. */
void audio_hw_volume_prepare(int is_bt);


static int pcm_is_bt(void) {
    return g_eng.bt_output || g_eng.airplay_output;
}

int audio_set_pcm_device(const char *device) {
    if (!device || !device[0]) return -1;
    if (g_eng.started) return -1;
    if (!audio_active_out_ops(g_eng.airplay_output)->device_settable()) return -1;
    snprintf(g_eng.pcm_device, sizeof(g_eng.pcm_device), "%s", device);
    g_eng.airplay_output = strncmp(device, "airplay:", 8) == 0;
    g_eng.bt_output = !g_eng.airplay_output && strstr(device, "bluealsa") != NULL;
    g_mixer_ready = 0;
    return 0;
}

const char *audio_pcm_device(void) {
    return g_eng.pcm_device;
}

void audio_set_bt_rate(int rate) {
    if (g_eng.started) return;
    g_eng.bt_rate = rate > 0 ? rate : 0;
}

long out_delay_frames(void) {
    if (g_eng.output_closing) return 0;
    if (g_eng.mix_output) {
        /* Shared output: this source's queued frames live in its mix ring
         * (ADR-0091 source-level accounting); the device queue behind the
         * mix belongs to the session.  stream_written counts engine-rate
         * input frames, so convert the session-rate queue back (2026-11-19
         * review P2; swr latency is small and not counted). */
        long delay = (long)mix_source_delay(MIX_SRC_LOCAL) +
                     audio_out_ops.delay_frames();
        int sr = mix_session_rate();
        /* 64-bit intermediate: delay x rate overflows 32-bit long on ARM32
         * (24000 x 96000 = 2.3e9), review round 2 P1. */
        return sr > 0 ? (long)((long long)delay * g_eng.rate / sr) : delay;
    }
    return audio_active_out_ops(g_eng.airplay_output)->delay_frames();
}


static int start_decoder(MediaDecoder *dec, const char *display_path,
                         double seconds, int paused, int cal_mode) {
    if (!dec) return -1;
    char path_copy[sizeof(g_eng.path)];
    snprintf(path_copy, sizeof(path_copy), "%s",
             display_path ? display_path : "");
    audio_stop();
    audio_sfx_idle_preempt();
    audio_ring_clear();
    if (!cal_mode) audio_cal_set_raw_step(-1);
    int fx = dsee_stage_open(dec->rate, dec->channels, !cal_mode && !pcm_is_bt() && !g_eng.mix_output);

    pthread_mutex_lock(&g_eng.mu);
    snprintf(g_eng.path, sizeof(g_eng.path), "%s", path_copy);
    g_eng.next_path[0] = 0;
    g_eng.auto_path[0] = 0;
    g_eng.changed_path[0] = 0;
    g_eng.boundary_path[0] = 0;
    g_eng.boundary_pending = 0;
    g_eng.track_changed = 0;
    g_eng.auto_request = 0;
    g_eng.auto_pending = 0;
    g_eng.eos = 0;
    g_eng.cal_active = cal_mode;
    g_eng.cal_gain_q20 = AUDIO_CAL_UNITY_Q20;
    g_eng.track_gain_q20 = AUDIO_CAL_UNITY_Q20;
    g_eng.src_rate = dec->rate > 0 ? dec->rate : 44100;
    g_eng.src_channels = dec->channels > 0 ? dec->channels : 2;
    g_eng.src_bits = dec->bits > 0 ? dec->bits : 16;
    if (g_eng.bt_output || g_eng.airplay_output) {
        /* A2DP and AirPlay Sender have one negotiated codec rate.  Keep the
         * output at that rate for the whole session and let the decoder
         * resample every source into it; changing the source rate must not
         * close/reconfigure the output. */
        int def_rate = g_eng.airplay_output ? 44100 : 48000;
        g_eng.rate = g_eng.bt_rate > 0 ? g_eng.bt_rate : def_rate;
        g_eng.channels = 2;
        g_eng.spec.rate = (unsigned)g_eng.rate;
        g_eng.spec.channels = 2;
        g_eng.spec.bits = 16;
    } else {
        g_eng.rate = g_eng.src_rate * fx;
        g_eng.spec.channels = g_eng.channels = g_eng.src_channels;
        g_eng.spec.rate = (unsigned)g_eng.rate;
        g_eng.spec.bits = fx > 1 && g_eng.src_bits < 24 ? 24 : g_eng.src_bits;
    }
    g_eng.track_start_sec = seconds < 0 ? 0 : seconds;
    g_eng.track_start_written = 0;
    g_eng.stream_written = 0;
    g_eng.writer_inflight = 0;
    g_eng.writer_ready = 0;
    g_eng.writer_ops = 0;
    g_eng.fifo_cap = (size_t)g_eng.rate * FIFO_SECONDS;
    if (g_eng.fifo_cap < 4096) g_eng.fifo_cap = 4096;
    g_eng.fifo = (int32_t *)calloc(g_eng.fifo_cap * (size_t)g_eng.channels, sizeof(int32_t));
    if (!g_eng.fifo) {
        pthread_mutex_unlock(&g_eng.mu);
        g_eng.cal_active = 0;
        g_eng.dec = NULL;
        return -1;
    }
    g_eng.fifo_rd = g_eng.fifo_wr = g_eng.fifo_count = 0;
    g_eng.seek_seq = g_eng.seek_done = 0;
    g_eng.dec_seek_seq = 0;
    g_eng.seek_req = 0;
    g_eng.dec_seek_req = 0;
    g_eng.seek_in_progress = 0;
    g_eng.seek_while_paused = 0;
    g_eng.seek_display_sec = -1.0;
    g_eng.pause_req = paused ? 1 : 0;
    g_eng.pause_applied = 0;
    g_eng.pause_dropped = 0;
    g_eng.pause_pos = g_eng.track_start_sec;
    g_eng.need_start = 0;
    g_eng.output_closing = 0;
    g_eng.output_error = 0;
    g_eng.started = 1;
    g_eng.finished = 0;
    g_eng.run = 1;
    g_eng.decode_done = 0;
    g_eng.dec = dec;
    pthread_mutex_unlock(&g_eng.mu);

    audio_hw_volume_prepare(pcm_is_bt());

    if (pthread_create(&g_eng.dec_thread, NULL, decoder_thread, NULL) != 0) {
        pthread_mutex_lock(&g_eng.mu); g_eng.started = 0; g_eng.finished = 1;
        g_eng.cal_active = 0; g_eng.dec = NULL; pthread_mutex_unlock(&g_eng.mu);
        return -1;
    }
    g_eng.dec_started = 1;
    if (pthread_create(&g_eng.wr_thread, NULL, writer_thread, NULL) != 0) {
        pthread_mutex_lock(&g_eng.mu); g_eng.run = 0;
        pthread_cond_broadcast(&g_eng.cv); pthread_mutex_unlock(&g_eng.mu);
        pthread_join(g_eng.dec_thread, NULL); g_eng.dec_started = 0;
        pthread_mutex_lock(&g_eng.mu); g_eng.started = 0; g_eng.finished = 1;
        g_eng.cal_active = 0; g_eng.dec = NULL; pthread_mutex_unlock(&g_eng.mu);
        return -1;
    }
    g_eng.wr_started = 1;
    return 0;
}

static int start_at(const char *path, double seconds, int paused) {
    if (!path || !*path) return -1;
    char path_copy[sizeof(g_eng.path)];
    snprintf(path_copy, sizeof(path_copy), "%s", path);

    MediaDecoder *dec = media_decode_open(path_copy, seconds < 0 ? 0 : seconds);
    if (!dec) {
        LOG_I("audio", "cannot open %s\n", path_copy);
        return -1;
    }
    if (start_decoder(dec, path_copy, seconds, paused, 0) != 0) {
        dec->close(dec);
        return -1;
    }
    audio_track_begin(path_copy);
    return 0;
}

int audio_start(const char *path) { return start_at(path, 0.0, 0); }

int audio_start_at(const char *path, double seconds) {
    return start_at(path, seconds, 0);
}

int audio_start_at_paused(const char *path, double seconds) {
    return start_at(path, seconds, 1);
}

/* ---- in-device volume-step calibration -------------------------------- */

int audio_cal_start(void) {
    pthread_mutex_lock(&g_eng.mu);
    int active = g_eng.cal_active;
    pthread_mutex_unlock(&g_eng.mu);
    if (active) return 0;

    MediaDecoder *dec = media_decode_open_tone(48000, 1000.0, -18.0);
    if (!dec) return -1;
    if (start_decoder(dec, "cal:tone", 0.0, 0, 1) != 0) {
        dec->close(dec);
        audio_cal_set_raw_step(-1);
        return -1;
    }
    LOG_I("audio", "calibration tone started\n");
    return 0;
}

void audio_cal_stop(void) {
    pthread_mutex_lock(&g_eng.mu);
    int active = g_eng.cal_active;
    pthread_mutex_unlock(&g_eng.mu);
    if (!active) return;

    audio_stop();
    pthread_mutex_lock(&g_eng.mu);
    g_eng.cal_active = 0;
    g_eng.cal_gain_q20 = AUDIO_CAL_UNITY_Q20;
    pthread_mutex_unlock(&g_eng.mu);
    audio_cal_set_raw_step(-1);
    LOG_I("audio", "calibration tone stopped\n");
}

int audio_cal_active(void) {
    pthread_mutex_lock(&g_eng.mu);
    int active = g_eng.cal_active;
    pthread_mutex_unlock(&g_eng.mu);
    return active;
}

int audio_cal_hw_available(void) {
    return audio_hw_volume_active();
}

void audio_refresh_output(void) {
    /* refresh_mixer() re-selects the amp/gain route only; it must not touch
     * the level controls, or a jack/gain transition would jump to maximum.
     * Re-apply the user raw anyway so the table and `Master` follow the
     * current route, trims included. */
    if (audio_out_ops.refresh_mixer) audio_out_ops.refresh_mixer();
    audio_reapply_volume();
}

int audio_cal_set_step(int raw_step) {
    return audio_cal_set_raw_step(raw_step);
}

int audio_cal_step(void) {
    return audio_cal_raw_step();
}

int audio_cal_set_trim_db(double db) {
    if (!isfinite(db)) return -1;
    if (db < -36.0) db = -36.0;
    if (db > 12.0) db = 12.0;
    int q = (int)llround(pow(10.0, db / 20.0) * (double)AUDIO_CAL_UNITY_Q20);
    if (q < 1) q = 1;
    pthread_mutex_lock(&g_eng.mu);
    g_eng.cal_gain_q20 = q;
    pthread_mutex_unlock(&g_eng.mu);
    LOG_I("audio", "cal trim %.2f dB (q20=%d)\n", db, q);
    return 0;
}

int audio_set_next(const char *path) {
    pthread_mutex_lock(&g_eng.mu);
    if (path && *path) snprintf(g_eng.next_path, sizeof(g_eng.next_path), "%s", path);
    else g_eng.next_path[0] = 0;
    pthread_cond_broadcast(&g_eng.cv);
    pthread_mutex_unlock(&g_eng.mu);
    return 0;
}

int audio_take_track_change(char *path, int cap) {
    if (!path || cap <= 0) return 0;
    pthread_mutex_lock(&g_eng.mu);
    int got = g_eng.track_changed;
    if (got) {
        snprintf(path, (size_t)cap, "%s", g_eng.changed_path);
        g_eng.track_changed = 0;
    }
    pthread_mutex_unlock(&g_eng.mu);
    /* Refresh the loudness trim for the track that just started.  Without
     * this the same-spec gapless path and every Bluetooth fixed-bitrate
     * track change kept the previous track's attenuation for the rest of the
     * queue (2026-11-24 review AUD-01).  audio_track_begin() takes g_vol_mu
     * itself, so it must run after the unlock above. */
    if (got) audio_track_begin(path);
    return got;
}

int audio_take_auto_next(char *path, int cap) {
    if (!path || cap <= 0) return 0;
    pthread_mutex_lock(&g_eng.mu);
    int got = g_eng.auto_pending;
    if (got) {
        snprintf(path, (size_t)cap, "%s", g_eng.auto_path);
        g_eng.auto_path[0] = 0;
        g_eng.auto_pending = 0;
        g_eng.auto_request = 0;
    }
    pthread_mutex_unlock(&g_eng.mu);
    if (got) audio_track_begin(path);
    return got;
}

int audio_take_eos(void) {
    pthread_mutex_lock(&g_eng.mu);
    int got = g_eng.eos;
    g_eng.eos = 0;
    pthread_mutex_unlock(&g_eng.mu);
    return got;
}

int audio_current_path(char *path, int cap) {
    if (!path || cap <= 0) return 0;
    pthread_mutex_lock(&g_eng.mu);
    snprintf(path, (size_t)cap, "%s", g_eng.path);
    pthread_mutex_unlock(&g_eng.mu);
    return path[0] ? 0 : -1;
}

int audio_seek(double seconds) {
    if (!g_eng.path[0]) return -1;
    if (seconds < 0) seconds = 0;
    pthread_mutex_lock(&g_eng.mu);
    if (!g_eng.started || g_eng.finished) {
        char path_copy[sizeof(g_eng.path)];
        snprintf(path_copy, sizeof(path_copy), "%s", g_eng.path);
        int paused = g_eng.pause_req;
        pthread_mutex_unlock(&g_eng.mu);
        return start_at(path_copy, seconds, paused);
    }
    if (g_eng.decode_done) {
        /* The decoder hit EOF and exited while the writer is still draining
         * the last ~1 s of FIFO.  Posting a seek to the (gone) decoder would
         * leave the writer waiting forever for seek_done.  Restart the decode
         * session at the requested position instead; the writer is stopped by
         * start_at()/audio_stop() and the FIFO tail is dropped on purpose. */
        char path_copy[sizeof(g_eng.path)];
        snprintf(path_copy, sizeof(path_copy), "%s", g_eng.path);
        int paused = g_eng.pause_req;
        pthread_mutex_unlock(&g_eng.mu);
        return start_at(path_copy, seconds, paused);
    }
    if (g_eng.boundary_pending) {
        /* The decoder already prefetched the next track, but the writer is
         * still playing the tail of the *current* one.  Seeking now must
         * restart the current (audible) track at the target; the old code
         * rewrote g_eng.path to boundary_path and seeked the next decoder,
         * so a seek near the end jumped into the wrong track.  Drop the
         * prefetch and reopen the current path. */
        char path_copy[sizeof(g_eng.path)];
        snprintf(path_copy, sizeof(path_copy), "%s", g_eng.path);
        int paused = g_eng.pause_req;
        pthread_mutex_unlock(&g_eng.mu);
        return start_at(path_copy, seconds, paused);
    }
    if (g_eng.pause_req) {
        /* Defer the decoder seek until resume; the UI can already show the
         * target position. */
        g_eng.pause_pos = seconds;
        g_eng.seek_sec = seconds;
        g_eng.seek_while_paused = 1;
        g_eng.seek_display_sec = seconds;
        pthread_mutex_unlock(&g_eng.mu);
        audio_ring_clear();
        return 0;
    }
    g_eng.seek_sec = seconds;
    g_eng.seek_seq++;
    g_eng.seek_req = 1;
    g_eng.seek_display_sec = seconds;
    g_eng.auto_request = 0;
    g_eng.auto_pending = 0;
    g_eng.fifo_count = 0;
    g_eng.fifo_rd = g_eng.fifo_wr = 0;
    pthread_cond_broadcast(&g_eng.cv);
    pthread_mutex_unlock(&g_eng.mu);
    audio_ring_clear();
    return 0;
}

int audio_restart(void) {
    if (!g_eng.path[0]) return -1;
    return start_at(g_eng.path, 0.0, 0);
}

int audio_active(void) {
    pthread_mutex_lock(&g_eng.mu);
    int a = g_eng.started && !g_eng.finished;
    pthread_mutex_unlock(&g_eng.mu);
    return a;
}

int audio_playing(void) {
    pthread_mutex_lock(&g_eng.mu);
    int a = g_eng.started && !g_eng.finished && !g_eng.pause_req;
    pthread_mutex_unlock(&g_eng.mu);
    return a;
}

int audio_paused(void) {
    pthread_mutex_lock(&g_eng.mu);
    int a = g_eng.started && !g_eng.finished && g_eng.pause_req;
    pthread_mutex_unlock(&g_eng.mu);
    return a;
}

int audio_output_error(void) {
    pthread_mutex_lock(&g_eng.mu);
    int e = g_eng.output_error;
    pthread_mutex_unlock(&g_eng.mu);
    return e;
}

void audio_clear_output_error(void) {
    pthread_mutex_lock(&g_eng.mu);
    g_eng.output_error = 0;
    pthread_mutex_unlock(&g_eng.mu);
}

/* ADR-0091 D1 handover transactions.  Entering: hold the writer at a chunk
 * boundary, release the local PCM, open the mix session at the fixed spec;
 * on failure the writer keeps the device (rollback).  Exiting mirrors it.
 * One controlled short gap at mode switch is expected; what must NOT happen
 * is the local engine's lifecycle closing a shared output. */
static int handover_wait_writer(void) {
    /* Caller holds g_eng.mu.  Wait for the writer's one-time startup
     * (open/config) to finish, then for the chunk boundary.  The writer also
     * parks at the top of its loop while handover is set, before any output
     * op (seek/pause/start), so no backend call can overlap the transaction.
     * Checking only writer_inflight let a freshly started writer open/close
     * the same g_pcm concurrently with mix enter (ALSA snd_pcm_close NULL
     * assertion, 2026-12-23). */
    for (int i = 0; i < 50; i++) {
        if ((g_eng.writer_ready && g_eng.writer_inflight == 0 &&
             g_eng.writer_ops == 0) ||
            g_eng.finished || !g_eng.run)
            return 0;
        pthread_mutex_unlock(&g_eng.mu);
        usleep(10000);
        pthread_mutex_lock(&g_eng.mu);
    }
    /* The writer did not reach a chunk boundary.  Callers must NOT tear the
     * output down on this: closing the PCM under a write in flight is a
     * use-after-free in the ALSA/SDL backend (2026-11-24 review AUD-07). */
    return -1;
}

int audio_mix_enter(const OutputSpec *spec) {
    if (!spec) return -1;
    audio_sfx_idle_preempt();
    pthread_mutex_lock(&g_eng.mu);
    if (g_eng.mix_output) { pthread_mutex_unlock(&g_eng.mu); return 0; }
    /* 2026-11-19 review P1-2: v1 refuses to mix while the local route is
     * BlueALSA (BT transmit).  The session would write to the headset while
     * the volume policy treats the route as local, so the master volume
     * would not reach it (0 volume, sound still playing).  Returns -2 for
     * this unsupported combination vs -1 for a transaction failure that has
     * already rolled back (review round 2 P2: callers must not treat the
     * two alike). */
    if (g_eng.bt_output || g_eng.airplay_output) {
        pthread_mutex_unlock(&g_eng.mu);
        LOG_I("audio", "mix enter refused: local output routed to remote (%s)\n",
              g_eng.airplay_output ? "airplay" : "bt");
        return -2;
    }
    int local_alive = g_eng.started && !g_eng.finished && g_eng.run;
    int engine_rate = g_eng.rate;
    int engine_ch = g_eng.channels;
    g_eng.handover = 1;
    pthread_cond_broadcast(&g_eng.cv);
    if (handover_wait_writer() != 0) {
        /* Roll the transaction back and keep the local output: the writer is
         * still inside a write, and audio_out_ops.close() would free the
         * device it is writing to.  A wedged writer means the machine has a
         * bigger problem than a missing mix session. */
        g_eng.handover = 0;
        pthread_cond_broadcast(&g_eng.cv);
        pthread_mutex_unlock(&g_eng.mu);
        LOG_I("audio", "mix enter aborted: writer did not reach a boundary\n");
        return -1;
    }
    pthread_mutex_unlock(&g_eng.mu);

    if (local_alive) audio_out_ops.close(0);

    if (mix_open(spec) != 0) {
        if (local_alive) {
            OutputSpec back = g_eng.spec;
            if (audio_out_ops.open(&back) != 0) {
                pthread_mutex_lock(&g_eng.mu);
                g_eng.output_error = 1;
                g_eng.handover = 0;
                pthread_cond_broadcast(&g_eng.cv);
                pthread_mutex_unlock(&g_eng.mu);
                LOG_I("audio", "mix enter rollback: reopen failed\n");
                return -1;
            }
            (void)audio_out_ops.prepare();
        }
        pthread_mutex_lock(&g_eng.mu);
        g_eng.handover = 0;
        pthread_cond_broadcast(&g_eng.cv);
        pthread_mutex_unlock(&g_eng.mu);
        LOG_I("audio", "mix enter failed; previous output restored\n");
        return -1;
    }

    /* 2026-11-19 review P1-4: a writer that survived the handover never
     * re-runs its start-up config, so its feed would be played at the wrong
     * speed (44.1k samples read as 96k).  Declare its format before the gate
     * opens. */
    if (local_alive &&
        mix_source_config(MIX_SRC_LOCAL, engine_rate, engine_ch) != 0) {
        mix_close();
        if (local_alive) {
            OutputSpec back = g_eng.spec;
            if (audio_out_ops.open(&back) == 0) (void)audio_out_ops.prepare();
        }
        pthread_mutex_lock(&g_eng.mu);
        g_eng.output_error = 1;
        g_eng.handover = 0;
        pthread_cond_broadcast(&g_eng.cv);
        pthread_mutex_unlock(&g_eng.mu);
        LOG_I("audio", "mix enter failed: local source config; rolled back\n");
        return -1;
    }

    /* Review P1-7: the shared DAC table cannot carry the track trim any
     * more - re-derive gains (trim x fader into the local source) while the
     * writer is still gated. */
    audio_volume_gain_recompute();

    /* Review round 2 P1: first-time mixer init runs `Master 100 unmute` and
     * must never happen while audio flows.  The writer is gated and the
     * external backend has not started yet - initialise (or reuse) now, so
     * a later local start cannot flash the shared output. */
    audio_hw_volume_prepare(0);
    /* The session's fixed rate owns the output from here on. */
    audio_notify_output_rate((int)spec->rate);

    pthread_mutex_lock(&g_eng.mu);
    g_eng.mix_output = 1;
    g_eng.handover = 0;
    pthread_cond_broadcast(&g_eng.cv);
    pthread_mutex_unlock(&g_eng.mu);
    return 0;
}

/* Output rate seam for the hardware EQ clock family (AUD-02).  Called after
 * the device is open, so a failure here cannot leave a half-configured
 * stream. */
static AudioRateCb g_rate_cb;

void audio_set_rate_cb(AudioRateCb cb) {
    g_rate_cb = cb;
}

void audio_notify_output_rate(int rate) {
    AudioRateCb cb = g_rate_cb;
    if (cb && rate > 0) cb(rate);
}

int audio_mix_exit(void) {
    pthread_mutex_lock(&g_eng.mu);
    if (!g_eng.mix_output) { pthread_mutex_unlock(&g_eng.mu); return 0; }
    int local_alive = g_eng.started && !g_eng.finished && g_eng.run;
    g_eng.handover = 1;
    pthread_cond_broadcast(&g_eng.cv);
    if (handover_wait_writer() != 0) {
        /* Safe to continue here, unlike entering: the local writer feeds the
         * mix ring through mix_feed(), which never touches the output device,
         * and mix_close() waits every in-flight feed out (feed_mu) before it
         * closes the PCM. */
        LOG_I("audio", "mix exit: writer still busy, closing via feed gate\n");
    }
    pthread_mutex_unlock(&g_eng.mu);

    mix_close();

    /* 2026-11-19 review P1-6: keep the writer gated until the local PCM is
     * reopened - releasing it first let the writer race the reopen and
     * report a spurious output error, silently stopping local playback. */
    int rc = 0;
    if (local_alive) {
        OutputSpec back = g_eng.spec;
        if (audio_out_ops.open(&back) != 0) {
            pthread_mutex_lock(&g_eng.mu);
            g_eng.output_error = 1;
            pthread_mutex_unlock(&g_eng.mu);
            LOG_I("audio", "mix exit: reopen failed\n");
            rc = -1;
        } else {
            (void)audio_out_ops.prepare();
            /* Back on the local rate (e.g. 96k mix -> 44.1k local): the EQ
             * clock family has to follow, otherwise the hardware keeps the
             * session's table (2026-11-26 review P1-01). */
            audio_notify_output_rate((int)back.rate);
            pthread_mutex_lock(&g_eng.mu);
            g_eng.need_start = 1;
            pthread_mutex_unlock(&g_eng.mu);
        }
    }
    /* Review P1-7 (exit half): the track trim goes back into the DAC table
     * and the source composition drops out of the PCM gain. */
    audio_volume_gain_recompute();

    pthread_mutex_lock(&g_eng.mu);
    g_eng.mix_output = 0;
    g_eng.handover = 0;
    pthread_cond_broadcast(&g_eng.cv);
    pthread_mutex_unlock(&g_eng.mu);
    return rc;
}

unsigned audio_xrun_count(void) {
    /* Stats live with the output backend since the session decoupling
     * (ADR-0091 stage 1): whoever holds the device owns the counter. */
    const AudioOutputOps *ops = audio_active_out_ops(g_eng.airplay_output);
    if (!ops->xruns) return 0;
    return (unsigned)ops->xruns();
}

int audio_mix_active(void) {
    return mix_is_open();
}

int audio_pause(void) {
    pthread_mutex_lock(&g_eng.mu);
    if (!g_eng.started || g_eng.finished) { pthread_mutex_unlock(&g_eng.mu); return -1; }
    g_eng.pause_req = 1;
    pthread_cond_broadcast(&g_eng.cv);
    pthread_mutex_unlock(&g_eng.mu);
    return 0;
}

int audio_pause_wait(int timeout_ms) {
    if (timeout_ms <= 0) timeout_ms = 100;
    for (int waited = 0; waited < timeout_ms; waited += 2) {
        pthread_mutex_lock(&g_eng.mu);
        int ok = g_eng.started && !g_eng.finished &&
                 g_eng.pause_req && g_eng.pause_applied;
        pthread_mutex_unlock(&g_eng.mu);
        if (ok) return 0;
        usleep(2000);
    }
    return -1;
}

int audio_resume(void) {
    pthread_mutex_lock(&g_eng.mu);
    if (!g_eng.started || g_eng.finished) { pthread_mutex_unlock(&g_eng.mu); return -1; }
    if (g_eng.seek_while_paused) {
        g_eng.seek_while_paused = 0;
        g_eng.seek_sec = g_eng.pause_pos;
        g_eng.seek_seq++;
        g_eng.seek_req = 1;
    }
    g_eng.pause_req = 0;
    pthread_cond_broadcast(&g_eng.cv);
    pthread_mutex_unlock(&g_eng.mu);
    return 0;
}

void audio_stop(void) {
    pthread_mutex_lock(&g_eng.mu);
    int started = g_eng.started;
    if (started) {
        g_eng.run = 0;
        g_eng.pause_req = 0;
        /* Cancel pending seek commands before waking the threads: a stop must
         * be able to complete even if a seek was posted between the last
         * writer iteration and shutdown. */
        g_eng.seek_req = 0;
        g_eng.dec_seek_req = 0;
        pthread_cond_broadcast(&g_eng.cv);
    }
    pthread_mutex_unlock(&g_eng.mu);
    if (!started) { audio_ring_clear(); return; }

    /* The writer owns the output handle.  Do not call audio_out_ops.drop()
     * from this thread: the writer may already be inside out_close() and
     * snd_pcm_close()/SDL_DestroyAudioStream() would race with a stale
     * g_pcm/g_stream.  Setting run=0 makes both backends leave their write
     * loops within one 10 ms wait, and the writer performs the final
     * drop/close itself. */
    if (g_eng.wr_started) pthread_join(g_eng.wr_thread, NULL);
    if (g_eng.dec_started) pthread_join(g_eng.dec_thread, NULL);
    g_eng.wr_started = g_eng.dec_started = 0;

    pthread_mutex_lock(&g_eng.mu);
    if (g_eng.dec) { g_eng.dec->close(g_eng.dec); g_eng.dec = NULL; }
    free(g_eng.fifo);
    g_eng.fifo = NULL;
    g_eng.fifo_cap = 0;
    g_eng.writer_ready = 0;
    g_eng.writer_ops = 0;
    g_eng.fifo_rd = g_eng.fifo_wr = g_eng.fifo_count = 0;
    g_eng.started = 0;
    g_eng.finished = 1;
    g_eng.seek_req = 0;
    g_eng.dec_seek_req = 0;
    g_eng.seek_in_progress = 0;
    g_eng.seek_while_paused = 0;
    g_eng.seek_display_sec = -1.0;
    g_eng.pause_req = 0;
    g_eng.pause_applied = 0;
    g_eng.pause_dropped = 0;
    g_eng.output_closing = 0;
    g_eng.output_error = 0;
    g_eng.boundary_pending = 0;
    g_eng.track_changed = 0;
    g_eng.auto_request = 0;
    g_eng.auto_pending = 0;
    g_eng.eos = 0;
    g_eng.next_path[0] = 0;
    g_eng.auto_path[0] = 0;
    g_eng.changed_path[0] = 0;
    g_eng.boundary_path[0] = 0;
    pthread_cond_broadcast(&g_eng.cv);
    pthread_mutex_unlock(&g_eng.mu);
    audio_ring_clear();
}

double audio_position_seconds(void) {
    pthread_mutex_lock(&g_eng.mu);
    double pos;
    if (g_eng.seek_display_sec >= 0.0) {
        pos = g_eng.seek_display_sec;
    } else if (g_eng.pause_req && g_eng.pause_applied) {
        pos = g_eng.pause_pos;
    } else {
        long delay = out_delay_frames();
        long long audible = (long long)g_eng.stream_written +
                    (long long)g_eng.writer_inflight - delay;
        if (audible < (long long)g_eng.track_start_written)
            audible = (long long)g_eng.track_start_written;
        pos = g_eng.track_start_sec +
              (double)(audible - (long long)g_eng.track_start_written) / (double)g_eng.rate;
    }
    if (pos < 0.0) pos = 0.0;
    pthread_mutex_unlock(&g_eng.mu);
    return pos;
}

/* Source depth of the current stream, independent of the container the output
 * backend could actually open (a 24-bit source may fall back to S16). */
int audio_source_bit_depth(void) {
    pthread_mutex_lock(&g_eng.mu);
    int b = g_eng.src_bits;
    pthread_mutex_unlock(&g_eng.mu);
    return b;
}

/* Wire container of the current stream after the backend's format ladder.
 * 0 when no stream has been opened yet. */
int audio_output_bit_depth(void) {
    pthread_mutex_lock(&g_eng.mu);
    int b = g_eng.started ? g_eng.spec.bits : 0;
    pthread_mutex_unlock(&g_eng.mu);
    return b;
}

int audio_output_device_busy(void) {
    pthread_mutex_lock(&g_eng.mu); int b = g_eng.started || g_eng.output_closing || g_eng.mix_output; pthread_mutex_unlock(&g_eng.mu);
    return b || mix_is_open() || audio_external_output_active();
}
int audio_output_is_remote(void) {
    pthread_mutex_lock(&g_eng.mu); int r = pcm_is_bt(); pthread_mutex_unlock(&g_eng.mu);
    return r;
}
