/* audio_writer.c - the writer thread: PCM ownership, pause/seek, gapless.
 *
 * See audio_engine.h for the state.  The writer owns the output and the
 * audible-position ledger; pause and seek are applied here so the UI never
 * blocks on a 500 ms write.
 */
#include "daemon/audio/engine.h"
#include "daemon/audio/mix.h"
#include "daemon/audio/sfx.h"
#include "daemon/dsp/dsp.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

void audio_sfx_wake_paused(void) {
    pthread_mutex_lock(&g_eng.mu);
    if (g_eng.started && g_eng.pause_req && g_eng.pause_applied &&
        !g_eng.mix_output && !g_eng.handover) {
        pthread_cond_broadcast(&g_eng.cv);
    }
    pthread_mutex_unlock(&g_eng.mu);
}

static AudioSfxRoute active_sfx_route_locked(void) {
    return g_eng.airplay_output ? AUDIO_SFX_ROUTE_AIRPLAY
         : g_eng.bt_output      ? AUDIO_SFX_ROUTE_BT
                                : AUDIO_SFX_ROUTE_WIRED;
}

/* Pump queued UI SFX frames through the already-open paused PCM for up to
 * 2.5 s of silence, yielding within <= 10 ms to resume/seek/stop/handover.
 * Caller holds g_eng.mu; returns with g_eng.mu unlocked. */
static void pump_paused_sfx_locked(const AudioOutputOps *ops, int32_t *out,
                                   size_t out_frames, int rate, int channels,
                                   AudioSfxRoute route) {
    int need_drop = !g_eng.pause_dropped;
    g_eng.pause_dropped = 1;
    g_eng.writer_ops = 1;
    pthread_mutex_unlock(&g_eng.mu);

    if (need_drop) (void)ops->drop();
    (void)ops->prepare();
    (void)ops->start();

    int silent_ms = 0;
    int err = 0;
    while (silent_ms < 2500) {
        pthread_mutex_lock(&g_eng.mu);
        int keep = g_eng.run && g_eng.pause_req && !g_eng.seek_req &&
                   !g_eng.handover;
        pthread_mutex_unlock(&g_eng.mu);
        if (!keep) break;

        int had = audio_sfx_pending(route);
        memset(out, 0, out_frames * (size_t)channels * sizeof(int32_t));
        audio_sfx_mix_route(out, out_frames, rate, channels, route);
        if (had || audio_sfx_pending(route)) silent_ms = 0;
        else silent_ms += 10;

        size_t done = 0;
        while (done < out_frames) {
            ssize_t w = ops->write(out + done * (size_t)channels,
                                   out_frames - done);
            if (w <= 0) { err = 1; break; }
            done += (size_t)w;
        }
        if (err) break;
    }

    (void)ops->drop();
    pthread_mutex_lock(&g_eng.mu);
    g_eng.writer_ops = 0;
    pthread_cond_broadcast(&g_eng.cv);
    pthread_mutex_unlock(&g_eng.mu);
}

void *writer_thread(void *arg) {
    (void)arg;

    pthread_mutex_lock(&g_eng.mu);
    OutputSpec spec = g_eng.spec;
    int channels = g_eng.channels;
    int mix_output = g_eng.mix_output;
    int cal_active = g_eng.cal_active;
    int src_rate = (g_eng.bt_output || g_eng.airplay_output) ? g_eng.rate : g_eng.src_rate;
    int dsp_ratio = g_eng.dsp_ratio > 0 ? g_eng.dsp_ratio : 1;
    const char *dsp_route = g_eng.airplay_output ? "airplay"
                          : g_eng.bt_output      ? "bt"
#ifdef MUSICOS_HOST
                                                 : "sim";
#else
                                                 : "wired";
#endif
    const AudioOutputOps *ops = audio_active_out_ops(g_eng.airplay_output);
    pthread_mutex_unlock(&g_eng.mu);
    /* ADR-0091: when the mix session owns the device the writer is just a
     * source producer - no open/prepare/start/close. */
    if (mix_output) {
        /* Declare the feed rate so the session resamples this source to the
         * fixed output spec (D3); a track-rate change re-runs the writer and
         * reconfigures here. */
        if (mix_source_config(MIX_SRC_LOCAL, (int)spec.rate, channels) != 0) {
            pthread_mutex_lock(&g_eng.mu);
            g_eng.finished = 1;
            g_eng.output_error = 1;
            g_eng.eos = 0;
            pthread_cond_broadcast(&g_eng.cv);
            pthread_mutex_unlock(&g_eng.mu);
            return NULL;
        }
    } else if (ops->open(&spec) != 0) {
        pthread_mutex_lock(&g_eng.mu);
        g_eng.finished = 1;
        g_eng.output_error = 1;
        g_eng.eos = 0;
        pthread_cond_broadcast(&g_eng.cv);
        pthread_mutex_unlock(&g_eng.mu);
        return NULL;
    }
    if (!mix_output) {
        pthread_mutex_lock(&g_eng.mu);
        g_eng.spec = spec;
        g_eng.rate = (int)spec.rate;
        g_eng.channels = spec.channels;
        pthread_mutex_unlock(&g_eng.mu);
        /* The local PCM now runs at this rate: let the hardware EQ follow the
         * 44.1/48 kHz clock family. */
        audio_notify_output_rate((int)spec.rate);
        if (!cal_active) {
            dsp_host_stream_open(src_rate, (int)spec.rate, dsp_ratio,
                                 spec.channels, dsp_route);
        }
    }

    size_t in_frames_max = (size_t)(src_rate / 100); /* 10 ms @ src_rate */
    if (in_frames_max < 256) in_frames_max = 256;
    if (in_frames_max > MUSICOS_DSP_MAX_FRAMES / (size_t)dsp_ratio)
        in_frames_max = MUSICOS_DSP_MAX_FRAMES / (size_t)dsp_ratio;
    size_t out_frames = (size_t)(g_eng.rate / 100); /* 10 ms @ out_rate */
    if (out_frames < 256) out_frames = 256;
    if (out_frames > OUT_MAX_FRAMES) out_frames = OUT_MAX_FRAMES;
    size_t out_cap = out_frames > MUSICOS_DSP_MAX_FRAMES ? out_frames : MUSICOS_DSP_MAX_FRAMES;
    int32_t *in_buf = (int32_t *)malloc(in_frames_max * (size_t)channels * sizeof(int32_t));
    int32_t *out = (int32_t *)malloc(out_cap * (size_t)channels * sizeof(int32_t));
    if (!in_buf || !out) {
        free(in_buf);
        free(out);
        if (!mix_output) {
            if (!cal_active) dsp_host_stream_close();
            ops->close(0);
        }
        pthread_mutex_lock(&g_eng.mu);
        g_eng.finished = 1;
        g_eng.output_error = 1;
        g_eng.eos = 0;
        pthread_cond_broadcast(&g_eng.cv);
        pthread_mutex_unlock(&g_eng.mu);
        return NULL;
    }

    /* Startup open/config is done: handover may now safely close the PCM
     * (it waits for writer_ready).  Every output op below runs under the
     * loop's top handover gate. */
    pthread_mutex_lock(&g_eng.mu);
    g_eng.writer_ready = 1;
    pthread_cond_broadcast(&g_eng.cv);
    pthread_mutex_unlock(&g_eng.mu);

    int drain = 0;
    while (1) {
        pthread_mutex_lock(&g_eng.mu);
        if (!g_eng.run) { pthread_mutex_unlock(&g_eng.mu); break; }
        /* ADR-0091 D1 handover gate: park at the loop boundary before any
         * seek/pause/start/output operation, so enter/exit owns the backend
         * exclusively. */
        while (g_eng.handover && g_eng.run)
            pthread_cond_wait(&g_eng.cv, &g_eng.mu);
        if (!g_eng.run) { pthread_mutex_unlock(&g_eng.mu); break; }

        /* A seek posted by the UI: drop immediately, then wait for the
         * decoder to reach the target before refilling. */
        if (g_eng.seek_req) {
            g_eng.seek_req = 0;
            g_eng.seek_in_progress = 1;
            g_eng.seek_target = g_eng.seek_sec;
            g_eng.seek_display_sec = g_eng.seek_sec;
            g_eng.dec_seek_sec = g_eng.seek_target;
            g_eng.dec_seek_seq = g_eng.seek_seq;
            g_eng.dec_seek_req = 1;
            pthread_cond_broadcast(&g_eng.cv);
            g_eng.fifo_count = 0;
            g_eng.fifo_rd = g_eng.fifo_wr = 0;
            g_eng.stream_written = 0;
            g_eng.track_start_written = 0;
            g_eng.writer_inflight = 0;
            g_eng.boundary_pending = 0;
            g_eng.track_changed = 0;
            g_eng.pause_dropped = 0;
            int seek_mix = g_eng.mix_output;
            g_eng.writer_ops = 1;
            pthread_mutex_unlock(&g_eng.mu);
            /* Seek drops queued output; on a shared device that is this
             * source's ring only (ADR-0091 source-level flush). */
            if (seek_mix) mix_source_flush(MIX_SRC_LOCAL);
            else {
                dsp_host_on_discontinuity();
                (void)ops->drop();
            }
            pthread_mutex_lock(&g_eng.mu);
            g_eng.writer_ops = 0;
            pthread_cond_broadcast(&g_eng.cv);
            pthread_mutex_unlock(&g_eng.mu);
            continue;
        }

        if (g_eng.seek_in_progress) {
            if (!g_eng.run) { pthread_mutex_unlock(&g_eng.mu); break; }
            if (g_eng.seek_done != g_eng.seek_seq) {
                pthread_cond_wait(&g_eng.cv, &g_eng.mu);
                pthread_mutex_unlock(&g_eng.mu);
                continue;
            }
            g_eng.seek_in_progress = 0;
            g_eng.track_start_sec = g_eng.seek_target;
            g_eng.track_start_written = 0;
            g_eng.stream_written = 0;
            g_eng.seek_display_sec = -1.0;
            g_eng.need_start = 1;
            int seek_resume_mix = g_eng.mix_output;
            if (g_eng.pause_req) {
                g_eng.pause_applied = 1;
                g_eng.pause_pos = g_eng.seek_target;
            } else {
                g_eng.pause_applied = 0;
                g_eng.pause_dropped = 0;
            }
            int do_prepare = !g_eng.pause_req && !seek_resume_mix;
            if (do_prepare) g_eng.writer_ops = 1;
            pthread_mutex_unlock(&g_eng.mu);
            /* 2026-11-19 review P1-5: prepare() resets the *shared* output
             * (SDL drops the whole queue) - in mix mode only this source was
             * flushed and the device must not be touched. */
            if (do_prepare) {
                (void)ops->prepare();
                pthread_mutex_lock(&g_eng.mu);
                g_eng.writer_ops = 0;
                pthread_cond_broadcast(&g_eng.cv);
                pthread_mutex_unlock(&g_eng.mu);
            }
            continue;
        }

        if (g_eng.pause_req) {
            if (!g_eng.pause_applied) {
                long delay = out_delay_frames();
                long long audible = (long long)g_eng.stream_written +
                    (long long)g_eng.writer_inflight - delay;
                if (audible < (long long)g_eng.track_start_written)
                    audible = (long long)g_eng.track_start_written;
                g_eng.pause_pos = g_eng.track_start_sec +
                    (double)(audible - (long long)g_eng.track_start_written) / (double)g_eng.rate;
                if (g_eng.pause_pos < 0.0) g_eng.pause_pos = 0.0;
                g_eng.pause_applied = 1;
                g_eng.pause_dropped = 0;
                int pause_mix = g_eng.mix_output;
                g_eng.writer_ops = 1;
                pthread_mutex_unlock(&g_eng.mu);
                /* ADR-0091: a paused local source stops feeding; it cannot
                 * pause the shared device.  Queued frames are flushed and the
                 * resume path re-seeks to pause_pos, exactly like a device
                 * that cannot hardware-pause. */
                int prc = pause_mix ? -1 : ops->pause(1);
                if (prc < 0) {
                    if (pause_mix) mix_source_flush(MIX_SRC_LOCAL);
                    else (void)ops->drop();
                }
                pthread_mutex_lock(&g_eng.mu);
                if (prc < 0) g_eng.pause_dropped = 1;
                g_eng.writer_ops = 0;
                pthread_cond_broadcast(&g_eng.cv);
                pthread_mutex_unlock(&g_eng.mu);
                continue;
            }
            if (!g_eng.run) { pthread_mutex_unlock(&g_eng.mu); break; }
            AudioSfxRoute p_route = active_sfx_route_locked();
            if (!g_eng.mix_output && !g_eng.handover &&
                audio_sfx_pending(p_route)) {
                pump_paused_sfx_locked(ops, out, out_frames, (int)spec.rate,
                                       channels, p_route);
                continue;
            }
            if (!g_eng.mix_output && !audio_sfx_pending(p_route))
                audio_sfx_discard();
            pthread_cond_wait(&g_eng.cv, &g_eng.mu);
            pthread_mutex_unlock(&g_eng.mu);
            continue;
        }

        if (g_eng.pause_applied) {
            int dropped = g_eng.pause_dropped;
            g_eng.pause_applied = 0;
            g_eng.pause_dropped = 0;
            if (dropped) {
                dsp_host_on_discontinuity();
                g_eng.seek_sec = g_eng.pause_pos;
                g_eng.seek_seq++;
                g_eng.seek_req = 1;
                pthread_mutex_unlock(&g_eng.mu);
                continue;
            }
            int resume_mix = g_eng.mix_output;
            if (!resume_mix) g_eng.writer_ops = 1;
            pthread_mutex_unlock(&g_eng.mu);
            if (!resume_mix) {
                (void)ops->pause(0);
                pthread_mutex_lock(&g_eng.mu);
                g_eng.writer_ops = 0;
                pthread_cond_broadcast(&g_eng.cv);
                pthread_mutex_unlock(&g_eng.mu);
            }
            continue;
        }

        while (g_eng.run && g_eng.fifo_count == 0 && !g_eng.decode_done &&
               !g_eng.seek_req && !g_eng.seek_in_progress)
            pthread_cond_wait(&g_eng.cv, &g_eng.mu);
        if (!g_eng.run) { pthread_mutex_unlock(&g_eng.mu); break; }
        /* A handover may be posted while this wait is asleep (or while a
         * pause wait wakes for the same broadcast).  Re-enter the top gate
         * before touching any backend device. */
        if (g_eng.handover) { pthread_mutex_unlock(&g_eng.mu); continue; }
        if (g_eng.fifo_count == 0 && g_eng.decode_done) {
            drain = 1;
            pthread_mutex_unlock(&g_eng.mu);
            break;
        }

        size_t take = g_eng.fifo_count;
        if (take > in_frames_max) take = in_frames_max;
        int cal = g_eng.cal_gain_q20;
        int trk = g_eng.track_gain_q20;
        for (size_t i = 0; i < take; i++) {
            for (int c = 0; c < channels; c++) {
                int64_t v = g_eng.fifo[g_eng.fifo_rd * (size_t)channels + c];
                if (cal != AUDIO_CAL_UNITY_Q20)
                    v = ((v * (int64_t)cal) + (1LL << 19)) >> 20;
                if (trk != AUDIO_CAL_UNITY_Q20)
                    v = ((v * (int64_t)trk) + (1LL << 19)) >> 20;
                if (v > INT32_MAX) v = INT32_MAX;
                if (v < INT32_MIN) v = INT32_MIN;
                in_buf[i * (size_t)channels + c] = (int32_t)v;
            }
            g_eng.fifo_rd = (g_eng.fifo_rd + 1) % g_eng.fifo_cap;
        }
        g_eng.fifo_count -= take;
        g_eng.writer_inflight = take * (size_t)dsp_ratio;
        pthread_cond_broadcast(&g_eng.cv);
        int need_start = g_eng.need_start;
        if (need_start) g_eng.need_start = 0;
        int mix = g_eng.mix_output;
        g_eng.writer_ops = 1;
        pthread_mutex_unlock(&g_eng.mu);

        if (need_start && !mix) (void)ops->start();

        size_t produced = 0;
        if (take > 0) {
            if (!mix && !cal_active) {
                (void)dsp_host_process(in_buf, take, out, out_cap, &produced);
            } else {
                memcpy(out, in_buf, take * (size_t)channels * sizeof(int32_t));
                produced = take;
            }
        }

        if (produced > 0 && !mix) {
            push_ring(out, produced, channels);
            AudioSfxRoute sfx_route = g_eng.airplay_output ? AUDIO_SFX_ROUTE_AIRPLAY
                                    : g_eng.bt_output      ? AUDIO_SFX_ROUTE_BT
                                                           : AUDIO_SFX_ROUTE_WIRED;
            audio_sfx_mix_route(out, produced, (int)spec.rate, channels, sfx_route);
        }

        size_t done = 0;
        int write_error = 0;
        while (done < produced) {
            ssize_t written;
            if (mix) {
                int rc = mix_feed(MIX_SRC_LOCAL,
                                  out + done * (size_t)channels, produced - done);
                if (rc == -2) break;   /* source flushed (seek/switch) */
                if (rc < 0) { write_error = 1; break; }
                written = rc;
            } else {
                written = ops->write(out + done * (size_t)channels,
                                     produced - done);
                if (written < 0) { write_error = 1; break; }
                if (written == 0) break; /* stopping; the rest is dropped on purpose */
            }
            done += (size_t)written;
        }

        pthread_mutex_lock(&g_eng.mu);
        g_eng.writer_inflight = 0;
        g_eng.writer_ops = 0;
        if (done > 0) g_eng.stream_written += done;
        commit_boundary_locked();
        if (write_error) {
            /* A dead A2DP link is not end-of-stream: report an output error so
             * the UI pauses on the current track instead of advancing. */
            g_eng.output_error = 1;
            g_eng.eos = 0;
            g_eng.auto_pending = 0;
            g_eng.run = 0;
            pthread_cond_broadcast(&g_eng.cv);
            pthread_mutex_unlock(&g_eng.mu);
            break;
        }
        pthread_mutex_unlock(&g_eng.mu);
    }

    if (drain && !mix_output && !cal_active) {
        size_t flushed = 0;
        (void)dsp_host_eof_flush(out, out_cap, &flushed);
        if (flushed > 0) {
            push_ring(out, flushed, channels);
            AudioSfxRoute sfx_route = g_eng.airplay_output ? AUDIO_SFX_ROUTE_AIRPLAY
                                    : g_eng.bt_output      ? AUDIO_SFX_ROUTE_BT
                                                           : AUDIO_SFX_ROUTE_WIRED;
            audio_sfx_mix_route(out, flushed, (int)spec.rate, channels, sfx_route);
            size_t done = 0;
            while (done < flushed) {
                ssize_t w = ops->write(out + done * (size_t)channels, flushed - done);
                if (w <= 0) break;
                done += (size_t)w;
            }
            pthread_mutex_lock(&g_eng.mu);
            if (done > 0) g_eng.stream_written += done;
            commit_boundary_locked();
            pthread_mutex_unlock(&g_eng.mu);
        }
    }
    if (!mix_output && !cal_active) dsp_host_stream_close();
    free(in_buf);
    free(out);
    /* Do not let position queries touch a PCM that is being drained/closed;
     * keep the stream "active" until the drain completes so UI waits for EOS. */
    pthread_mutex_lock(&g_eng.mu);
    int exit_mix = g_eng.mix_output;
    g_eng.output_closing = 1;
    g_eng.writer_ops = 1;
    pthread_mutex_unlock(&g_eng.mu);
    /* ADR-0091: in mix mode the session owns the device and the local ring
     * tail drains through the mixer - nothing to close here. */
    if (!exit_mix) {
        ops->close(drain);
    } else if (drain) {
        /* Review P2: EOF keeps its tail (drain) so the next track's source
         * reconfiguration cannot truncate it; an explicit stop drops it. */
        mix_source_drain(MIX_SRC_LOCAL, 2000);
    } else {
        mix_source_flush(MIX_SRC_LOCAL);
    }
    pthread_mutex_lock(&g_eng.mu);
    g_eng.output_closing = 0;
    g_eng.writer_ops = 0;
    g_eng.finished = 1;
    g_eng.decode_done = 1;
    g_eng.pause_applied = 0;
    if (g_eng.output_error) {
        /* Do not report EOS/auto-next for a failed output; the UI pauses and
         * keeps the current track (and its position) for the next attempt. */
        g_eng.auto_request = 0;
        g_eng.auto_pending = 0;
        g_eng.eos = 0;
    } else if (g_eng.auto_request) {
        g_eng.auto_pending = 1;
    } else {
        g_eng.eos = 1;
    }
    pthread_cond_broadcast(&g_eng.cv);
    pthread_mutex_unlock(&g_eng.mu);
    return NULL;
}
