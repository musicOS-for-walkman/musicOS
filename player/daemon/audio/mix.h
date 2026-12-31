/* audio/mix.h - the mix session (ADR-0091 D1, stage 1: output session
 * decoupling).
 *
 * While a mix session is open the mix thread - not the local writer and not
 * the external backends - owns the output device.  Sources hand PCM to the
 * session with mix_feed(); the thread applies per-source Q20 gains, sums with
 * saturation and writes the result.  The module deliberately does not include
 * engine.h: its run state, output format and stats are its own, so "no local
 * track at all" is a normal state and a local stop/restart cannot close the
 * shared output.
 */
#ifndef PLAYER_AUDIO_MIX_H
#define PLAYER_AUDIO_MIX_H

#include "output.h"

#include <stddef.h>
#include <stdint.h>

typedef enum {
    MIX_SRC_LOCAL = 0,      /* the playback engine's writer */
    MIX_SRC_EXTERNAL = 1,   /* BT receiver / USB DAC bridge */
    MIX_SRC_COUNT = 2
} MixSource;

/* Start the mix thread and open the output at the fixed session spec.  The
 * session owns the device until mix_close().  Returns 0 / -1. */
int mix_open(const OutputSpec *spec);

/* Stop the thread and close the output.  Wakes and cancels blocked feeds.
 * Idempotent. */
void mix_close(void);

/* 1 while the session owns the output. */
int mix_is_open(void);

/* Hand one source's PCM to the session (interleaved int32, full scale,
 * spec.channels per frame).  Blocks while that source's ring is full;
 * mix_source_flush() or mix_close() cancel the wait and the call returns -2
 * (flush) / -1 (closed) with nothing more written.  Returns the number of
 * frames accepted otherwise. */
int mix_feed(MixSource src, const int32_t *pcm, size_t frames);

/* Drop a source's queued frames and cancel its blocked feed: called on seek,
 * track switch, format change and source teardown (D1 source-level control).
 * The output keeps running for the other sources. */
void mix_source_flush(MixSource src);

/* Wait until a source's queued frames have played out (bounded).  Used at
 * EOF so a track's tail drains before the next track reconfigures the source
 * (2026-11-19 review P2).  Returns 0 when drained, -1 on timeout. */
int mix_source_drain(MixSource src, int timeout_ms);

/* Per-source Q20 gain applied before summing (D4; unity by default). */
void mix_source_gain_set(MixSource src, int gain_q20);

/* Declare a source's feed format (interleaved int32, `channels` per frame).
 * The session resamples every source to its fixed output rate (ADR-0091 D3);
 * equal rates run a straight copy.  Changing the format on a live source
 * flushes it and rebuilds the resampler (track/host rate change).  Without a
 * call the source is assumed to run at the session rate. */
int mix_source_config(MixSource src, int rate, int channels);

/* Watermark-based drift correction for external-clock sources (BT/USB): the
 * session nudges that source's resampler (clamped to the +-0.5% btsink
 * budget) to hold `target_ms` of audio in its ring.  Local playback must NOT
 * enable this - it is already paced by the output through blocking feeds. */
void mix_source_drift_enable(MixSource src, int target_ms);

/* Frames queued for a source but not yet written (source position
 * accounting; swr/device delay is added by the caller). */
long mix_source_delay(MixSource src);

/* Session output rate: the frame unit of mix_source_delay(). */
int mix_session_rate(void);

/* Output-side underrun/recovery count for this session plus the backend's. */
long mix_xruns(void);

/* D7 metering points.  Levels are 0..100 on the (dBFS+60)/60 scale used by
 * every existing meter: mix_level_out() is the post-clamp output, the source
 * levels are post-gain/pre-sum.  mix_clip_take() reports - once - that a
 * saturation clamp happened since the previous call (the overload lamp). */
int mix_level_out(void);
int mix_level_src(MixSource src);
int mix_clip_take(void);

/* Optional post-sum PCM tap callback (called from the mix thread at ~100 Hz
 * so the daemon can publish the real mixed output and overload events to SHM
 * without coupling mix.c to engine.h or tap_shm.h). */
typedef void (*MixTapSink)(void *ctx, const int32_t *pcm, size_t frames,
                           int channels, int rate, int clipped);
void mix_set_tap_sink(MixTapSink fn, void *ctx);

/* Optional pre-write UI SFX overlay callback (RFC-0001): decouples mix.c
 * from daemon/audio/sfx.c so mix-test links standalone without SFX SHM. */
typedef void (*MixSfxSink)(void *ctx, int32_t *pcm, size_t frames,
                           int rate, int channels);
void mix_set_sfx_sink(MixSfxSink fn, void *ctx);

/* Optional post-sum / pre-tap DSP provider hook (RFC-0004 Phase 3b): decouples
 * mix.c from daemon/dsp/ so mix-test links standalone without DSP objects. */
typedef struct {
    void   (*on_open)(void *ctx, int rate, int channels);
    size_t (*process)(void *ctx, const int32_t *in, size_t in_frames,
                      int32_t *out, size_t out_cap);
    void   (*on_close)(void *ctx);
} MixDspOps;
void mix_set_dsp_ops(const MixDspOps *ops, void *ctx);

#endif /* PLAYER_AUDIO_MIX_H */
