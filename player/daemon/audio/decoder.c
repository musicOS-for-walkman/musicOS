/* audio_decoder.c - the decoder thread and the FIFO it fills.
 *
 * See audio_engine.h for the state.  The decoder owns the FIFO; it never
 * touches the PCM.  The visualizer tap lives on the writer side (audio/tap.c)
 * so it follows the audible stream instead of the decoder's read-ahead.
 */
#include "daemon/audio/audio.h"
#include "daemon/audio/engine.h"
#include "daemon/audio/fx.h"
#include "shared/log.h"

#include <libavutil/channel_layout.h>
#include <libavutil/mathematics.h>
#include <libswresample/swresample.h>

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int fifo_push(const int32_t *pcm, size_t frames, int channels, int hw) {
    size_t off = 0;
    int volume = audio_volume_snapshot();
    while (off < frames) {
        pthread_mutex_lock(&g_eng.mu);
        while (g_eng.run && g_eng.fifo_count == g_eng.fifo_cap &&
               !g_eng.seek_req && !g_eng.dec_seek_req)
            pthread_cond_wait(&g_eng.cv, &g_eng.mu);
        if (!g_eng.run) { pthread_mutex_unlock(&g_eng.mu); return -1; }
        if (g_eng.seek_req || g_eng.dec_seek_req) {
            pthread_mutex_unlock(&g_eng.mu);
            return 0;
        }
        size_t take = frames - off;
        if (take > g_eng.fifo_cap - g_eng.fifo_count) take = g_eng.fifo_cap - g_eng.fifo_count;
        for (size_t i = 0; i < take; i++) {
            for (int c = 0; c < channels; c++) {
                int64_t v = pcm[(off + i) * (size_t)channels + c];
                if (!hw) v = v * volume / 120;
                if (v > INT32_MAX) v = INT32_MAX;
                if (v < INT32_MIN) v = INT32_MIN;
                g_eng.fifo[g_eng.fifo_wr * (size_t)channels + c] = (int32_t)v;
            }
            g_eng.fifo_wr = (g_eng.fifo_wr + 1) % g_eng.fifo_cap;
        }
        g_eng.fifo_count += take;
        pthread_cond_broadcast(&g_eng.cv);
        pthread_mutex_unlock(&g_eng.mu);
        off += take;
    }
    return 0;
}

/* Commit a same-spec track boundary once the writer has played everything
 * that belonged to the previous track.  Called with g_eng.mu held. */
void commit_boundary_locked(void) {
    if (!g_eng.boundary_pending) return;
    /* Commit when the boundary is audible, not merely written: the output
     * delay still contains the tail of the previous track. */
    long delay = out_delay_frames();
    if (delay < 0) delay = 0;
    size_t audible = g_eng.stream_written > (size_t)delay
                         ? g_eng.stream_written - (size_t)delay : 0;
    if (audible < g_eng.boundary_target) return;
    g_eng.track_start_written = g_eng.boundary_target;
    g_eng.track_start_sec = 0.0;
    snprintf(g_eng.path, sizeof(g_eng.path), "%s", g_eng.boundary_path);
    snprintf(g_eng.changed_path, sizeof(g_eng.changed_path), "%s", g_eng.boundary_path);
    g_eng.track_changed = 1;
    g_eng.boundary_pending = 0;
}

/* Return 1 when the decoder switched to a same-spec next track and should
 * continue; 0 when the stream should end/auto-start later. */
int decoder_next_track(void) {
    char next[sizeof(g_eng.next_path)];
    pthread_mutex_lock(&g_eng.mu);
    snprintf(next, sizeof(next), "%s", g_eng.next_path);
    g_eng.next_path[0] = 0;
    pthread_mutex_unlock(&g_eng.mu);
    if (!next[0]) return 0;

    MediaDecoder *nd = media_decode_open(next, 0);
    if (!nd) {
        LOG_I("audio", "next open failed: %s\n", next);
        pthread_mutex_lock(&g_eng.mu);
        snprintf(g_eng.auto_path, sizeof(g_eng.auto_path), "%s", next);
        g_eng.auto_request = 1;
        pthread_mutex_unlock(&g_eng.mu);
        return 0;
    }

    pthread_mutex_lock(&g_eng.mu);
    /* Local output needs an identical source spec to keep the PCM open.
     * BT output is always resampled to the negotiated codec rate, so a
     * different source rate/channel count is still a gapless switch.
     * With DSEE HX the output runs at a multiple of the source rate, so the
     * sources are compared with each other. */
    int same = (g_eng.bt_output || g_eng.airplay_output) ? 1
               : (nd->rate == g_eng.src_rate && nd->channels == g_eng.channels &&
                  nd->bits == g_eng.src_bits);
    if (!g_eng.run || !same) {
        pthread_mutex_unlock(&g_eng.mu);
        nd->close(nd);
        if (!same) {
            pthread_mutex_lock(&g_eng.mu);
            snprintf(g_eng.auto_path, sizeof(g_eng.auto_path), "%s", next);
            g_eng.auto_request = 1;
            pthread_mutex_unlock(&g_eng.mu);
        }
        return 0;
    }

    size_t target = g_eng.stream_written + g_eng.fifo_count + g_eng.writer_inflight +
                    dsee_stage_pending();
    g_eng.boundary_pending = 1;
    g_eng.boundary_target = target;
    snprintf(g_eng.boundary_path, sizeof(g_eng.boundary_path), "%s", next);
    g_eng.src_rate = nd->rate > 0 ? nd->rate : g_eng.src_rate;
    g_eng.src_channels = nd->channels > 0 ? nd->channels : g_eng.src_channels;
    g_eng.src_bits = nd->bits > 0 ? nd->bits : g_eng.src_bits;
    MediaDecoder *old = g_eng.dec;
    g_eng.dec = nd;
    pthread_mutex_unlock(&g_eng.mu);

    if (old) old->close(old);
    return 1;
}

#define RS_MAX_FRAMES 65536

static struct SwrContext *rs_open(int in_rate, int in_channels,
                                  int out_rate, int out_channels) {
    struct SwrContext *swr = NULL;
    AVChannelLayout in_ch = {0}, out_ch = {0};
    av_channel_layout_default(&in_ch, in_channels);
    av_channel_layout_default(&out_ch, out_channels);
    int rc = swr_alloc_set_opts2(&swr, &out_ch, AV_SAMPLE_FMT_S32, out_rate,
                                 &in_ch, AV_SAMPLE_FMT_S32, in_rate, 0, NULL);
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

static int rs_flush(struct SwrContext *swr, int in_rate, int out_rate,
                    int out_channels, int32_t *out, size_t cap, int hw) {
    if (!swr) return 0;
    int out_max = (int)av_rescale_rnd(swr_get_delay(swr, in_rate),
                                      out_rate, in_rate, AV_ROUND_UP);
    if (out_max <= 0) return 0;
    if ((size_t)out_max > cap) out_max = (int)cap;
    uint8_t *outp = (uint8_t *)out;
    int got = swr_convert(swr, &outp, out_max, NULL, 0);
    if (got > 0) (void)fifo_push(out, (size_t)got, out_channels, hw);
    return got;
}

void *decoder_thread(void *arg) {
    (void)arg;
    /* Source may be mono/stereo/multichannel; the resampler output is the
     * engine's fixed BT stereo layout. */
    int32_t *buf = (int32_t *)malloc((size_t)READ_FRAMES * 8 * sizeof(int32_t));
    int32_t *rs = (int32_t *)malloc((size_t)RS_MAX_FRAMES * 2 * sizeof(int32_t));
    struct SwrContext *swr = NULL;
    int swr_in_rate = 0, swr_in_channels = 0;
    int swr_out_rate = 0, swr_out_channels = 0;
    if (!buf || !rs) {
        free(buf);
        free(rs);
        goto done;
    }

    while (1) {
        pthread_mutex_lock(&g_eng.mu);
        int run = g_eng.run;
        int do_seek = g_eng.dec_seek_req;
        unsigned seq = g_eng.dec_seek_seq;
        double sec = g_eng.dec_seek_sec;
        if (do_seek) {
            g_eng.dec_seek_req = 0;
        } else if (g_eng.seek_req) {
            /* Writer has taken the request but has not handed it to the
             * decoder yet; do not read ahead into a FIFO that will be
             * dropped.  `run` must be part of the predicate: stop() clears
             * it and broadcasts once, and a bare wait would sleep forever
             * because the writer has already exited and will never hand
             * over the pending seek. */
            while (g_eng.run && g_eng.seek_req)
                pthread_cond_wait(&g_eng.cv, &g_eng.mu);
            int stopped = !g_eng.run;
            pthread_mutex_unlock(&g_eng.mu);
            if (stopped) break;
            continue;
        }
        int bt = g_eng.bt_output || g_eng.airplay_output;
        int out_rate = g_eng.rate;
        int out_channels = g_eng.channels;
        int src_rate = g_eng.src_rate;
        int src_channels = g_eng.src_channels;
        pthread_mutex_unlock(&g_eng.mu);
        if (!run) break;

        if (bt && (!swr || src_rate != swr_in_rate ||
                   src_channels != swr_in_channels ||
                   out_rate != swr_out_rate || out_channels != swr_out_channels)) {
            /* A source-rate/channel change (BT track switch) must not touch
             * the PCM: flush the old resampler tail, then configure a new
             * one.  The output rate/channels stay the negotiated A2DP spec. */
            if (swr) {
                rs_flush(swr, swr_in_rate, swr_out_rate, swr_out_channels,
                         rs, RS_MAX_FRAMES,
                         audio_hw_volume_active() || bt);
                swr_free(&swr);
            }
            swr = rs_open(src_rate, src_channels, out_rate, out_channels);
            if (!swr) {
                LOG_I("audio", "resampler %d/%d -> %d/%d failed\n",
                        src_rate, src_channels, out_rate, out_channels);
                pthread_mutex_lock(&g_eng.mu);
                g_eng.output_error = 1;
                g_eng.eos = 0;
                pthread_mutex_unlock(&g_eng.mu);
                break;
            }
            swr_in_rate = src_rate;
            swr_in_channels = src_channels;
            swr_out_rate = out_rate;
            swr_out_channels = out_channels;
            LOG_I("audio", "BT resample %d Hz/%d ch -> %d Hz/%d ch\n",
                    src_rate, src_channels, out_rate, out_channels);
        }

        if (do_seek && g_eng.dec) {
            int ok = g_eng.dec->seek(g_eng.dec, sec);
            if (ok < 0) LOG_I("audio", "seek failed %.3fs\n", sec);
            dsee_stage_seek();
            pthread_mutex_lock(&g_eng.mu);
            g_eng.fifo_count = 0;
            g_eng.fifo_rd = g_eng.fifo_wr = 0;
            g_eng.seek_done = seq;
            pthread_cond_broadcast(&g_eng.cv);
            pthread_mutex_unlock(&g_eng.mu);
            continue;
        }

        int n = g_eng.dec ? g_eng.dec->read(g_eng.dec, buf, READ_FRAMES) : 0;
        if (n <= 0) {
            /* Flush the resampler tail into the FIFO before switching tracks;
             * the boundary target then includes the old track's tail. */
            if (bt && swr)
                rs_flush(swr, swr_in_rate, swr_out_rate, swr_out_channels,
                         rs, RS_MAX_FRAMES, audio_hw_volume_active() || bt);
            if (!decoder_next_track()) {
                dsee_stage_finish(audio_hw_volume_active());
                break;
            }
            continue;
        }
        int hw = audio_hw_volume_active() || bt;
        if (bt && swr) {
            int out_max = (int)av_rescale_rnd(
                swr_get_delay(swr, src_rate) + n, out_rate, src_rate,
                AV_ROUND_UP);
            if (out_max > RS_MAX_FRAMES) out_max = RS_MAX_FRAMES;
            uint8_t *outp = (uint8_t *)rs;
            const uint8_t *inp = (const uint8_t *)buf;
            int got = swr_convert(swr, &outp, out_max, &inp, n);
            if (got < 0) {
                LOG_I("audio", "resample failed: %d\n", got);
                pthread_mutex_lock(&g_eng.mu);
                g_eng.output_error = 1;
                g_eng.eos = 0;
                pthread_mutex_unlock(&g_eng.mu);
                break;
            }
            if (fifo_push(rs, (size_t)got, out_channels, hw) < 0) break;
        } else {
            /* BT source volume lives in BlueALSA/AVRCP; scaling here as well
             * would attenuate twice (and would not touch the headset volume). */
            if (dsee_stage_push(buf, (size_t)n, hw) < 0) break;
        }
    }
    if (swr) swr_free(&swr);
done:
    free(buf);
    free(rs);
    pthread_mutex_lock(&g_eng.mu);
    g_eng.decode_done = 1;
    pthread_cond_broadcast(&g_eng.cv);
    pthread_mutex_unlock(&g_eng.mu);
    return NULL;
}
