#ifndef PLAYER_AUDIO_H
#define PLAYER_AUDIO_H

#include "daemon/audio/output.h"
#include <stdint.h>

/* Select the ALSA PCM used by the next stream.  Call while stopped; the
 * default is "hw:0,0".  BT source uses e.g.
 * "bluealsa:DEV=xx:xx:xx:xx:xx:xx,PROFILE=a2dp". */
int  audio_set_pcm_device(const char *device);
const char *audio_pcm_device(void);
/* Select the negotiated A2DP codec rate for the next BT stream.  The decoder
 * resamples every source to this rate so track changes do not reconfigure the
 * BlueALSA PCM.  0/negative clears it (default 48000 when BT). */
void audio_set_bt_rate(int rate);

int  audio_start(const char *path);
/* Start (or restart) at an absolute position; used to restore a paused track
 * after a suspend/shutdown dialog without jumping back to 0. */
int  audio_start_at(const char *path, double seconds);
/* Same, but leave the new stream paused.  Output routing uses this so a
 * paused track does not briefly play through the new device. */
int  audio_start_at_paused(const char *path, double seconds);

/* In-device volume-step calibration.  A synthetic 1 kHz tone plays through the
 * normal engine (and the current output route); the exact software trim is
 * used as the ruler while the page matches DAC steps by ear.  The calibration
 * page owns the state machine; these calls only touch the audio engine. */
/* 1 when the DAC volume table is loaded and calibration can start safely. */
int  audio_cal_ready(void);
/* Re-apply output mixer/amp state after a jack or gain preference change. */
void audio_refresh_output(void);

/* 1 when toggling the high-gain switch really changes the hardware gain for
 * the route in use right now.  Every supported route has two gain tables
 * (4.4 mm btl_50/btl_100, 3.5 mm se_lg/se_hg) and a missing jack resolves to
 * 3.5 mm, so this currently answers 1 for all of them; it stays a predicate
 * so a future fixed-gain output cannot silently skip the safety step. */
int  audio_high_gain_changes_level(void);

/* Re-apply the current volume after a mixer refresh. */
void audio_reapply_volume(void);

/* Loudness normalization (attenuation only, per output route since ADR-0087).
 *
 * The three routes are the local engine (3.5 mm, 4.4 mm and the A2DP source
 * share one decode path), USB DAC mode (an external host streams into usbdac/)
 * and receiver mode (an external phone streams into btsink/).  In solo mode
 * they are mutually exclusive owners of the DAC; in mix mode (ADR-0091) the
 * local engine and one external stream share `audio/mix.c` with independent
 * per-source Q20 loudness trims.  The external two have no per-track
 * measurement to normalize against, so their target is applied as a fixed
 * headroom trim relative to AUDIO_EXTERNAL_REF_LUFS.
 *
 * The target is -16 / -14 / -12 LUFS, or 0 for "off" (no attenuation). */
typedef enum {
    AUDIO_LOUDNESS_ROUTE_PLAYBACK = 0, /* local engine: 3.5 / 4.4 / BT source */
    AUDIO_LOUDNESS_ROUTE_USBDAC = 1,   /* this device is the USB sound card */
    AUDIO_LOUDNESS_ROUTE_SINK = 2,     /* A2DP receiver */
    AUDIO_LOUDNESS_ROUTE_COUNT = 3
} AudioLoudnessRoute;

#define AUDIO_LOUDNESS_TARGET_OFF 0
/* Externally sourced PCM has no measurement; trim = target - this reference,
 * clamped to attenuation only.  -9 LUFS is both the library median (measured
 * 2026-11-12: 1709 tracks, median -9.4) and the usual streaming level. */
#define AUDIO_EXTERNAL_REF_LUFS (-9.0)
/* Identity for the Q20 PCM multipliers (same scale as AUDIO_CAL_UNITY_Q20). */
#define AUDIO_GAIN_UNITY_Q20 (1 << 20)

/* Target for one route, 0 when the route is off. */
int  audio_loudness_target(AudioLoudnessRoute route);
/* Persist and apply the target.  Values other than -16/-14/-12/0 are rejected.
 * The local route re-applies the current track immediately; the external two
 * are read by their PCM loops on the next buffer. */
int  audio_set_loudness_target(AudioLoudnessRoute route, int lufs);
/* Fixed Q20 multiplier for externally sourced PCM, unity when the route is
 * off, the global loudness switch is off, or route is PLAYBACK. */
int  audio_external_trim_q20(AudioLoudnessRoute route);

/* The audio start reads the cached LUFS and requests a background
 * measurement; the worker calls audio_loudness_ready() when a track
 * completes. */
void audio_track_begin(const char *path);
/* Current loudness trim in 0.01 dB (<= 0; 0 = none).  The volume popup shows
 * it next to the master fader (ADR-0091 D7: nothing silent). */
int  audio_track_trim_db_x100(void);
/* 1 while the trim sits in the DAC table (tap-invisible, meters must
 * estimate it); 0 when the PCM gain already carries it. */
int  audio_track_trim_in_dac(void);
void audio_loudness_ready(const char *path, double lufs);
int  audio_set_loudness_enabled(int on);
int  audio_loudness_enabled(void);
void audio_request_next_loudness(void);
int  audio_cal_start(void);
void audio_cal_stop(void);
int  audio_cal_active(void);
int  audio_cal_hw_available(void);
/* Write the DAC volume-table index directly (0..120); -1 restores the saved
 * user volume.  The override is remembered before the stream starts. */
int  audio_cal_set_step(int raw_step);
int  audio_cal_step(void);
/* Software PCM trim in dB, applied on top of the normal volume policy.  Used
 * only while calibrating; 0 dB is unity. */
int  audio_cal_set_trim_db(double db);
int  audio_active(void);
/* 1 only while a stream exists and is not paused: the power state machine uses
 * this (not audio_active) to decide whether playback is audible. */
int  audio_playing(void);
int  audio_paused(void);
/* 1 when the current stream stopped because the output device/link failed
 * (A2DP disconnect, PCM write error).  The UI must pause and stay on the
 * current track; it must not treat this as EOS and advance the queue. */
int  audio_output_error(void);
void audio_clear_output_error(void);
/* ALSA xrun/recover count in the current stream; drives the screen-off CPU
 * escalation policy.  Stays 0 on the desktop build. */
unsigned audio_xrun_count(void);
int  audio_pause(void);
/* Wait until the writer has actually applied a pending pause.  Returns 0 when
 * the PCM is paused, -1 on timeout/stop.  EQ tone-table writes use this
 * instead of assuming a fixed 20 ms is enough. */
int  audio_pause_wait(int timeout_ms);
int  audio_resume(void);
int  audio_restart(void);
int  audio_seek(double seconds);
void audio_stop(void);

/* ADR-0091 D1 handover transactions: hand the output device to the mix
 * session (fixed spec) or take it back.  Entering keeps the local writer
 * running as a mix source instead of stopping it; on failure the previous
 * owner keeps the device (rollback).  One controlled short gap at the switch
 * is expected. */
int  audio_mix_enter(const OutputSpec *spec);
int  audio_mix_exit(void);

/* Output rate notification.  Fired after the device is (re)opened at `rate`
 * - the local engine at the track rate, a mix session at its fixed rate.
 * Used by the hardware-EQ service to follow the 44.1/48 kHz clock family. */
typedef void (*AudioRateCb)(int rate);
void audio_set_rate_cb(AudioRateCb cb);
/* 1 while the mix session owns the output (external mode with mixing on). */
int  audio_mix_active(void);

/* ADR-0091 D4/D5: per-source gain = user fader x loudness trim, applied at
 * the mix session exactly once per source.  Faders are Q20 multipliers
 * (unity = 1<<20, default unity/2 per D4); external backends call
 * audio_mix_external_gain_apply() with their route instead of multiplying
 * the PCM in their own loops. */
int  audio_mix_fader(int source);                 /* MixSource */
void audio_mix_fader_set(int source, int gain_q20);
void audio_mix_external_gain_apply(AudioLoudnessRoute route);
/* Re-derive every source gain from the loudness state and faders; called by
 * the mix handover transactions and by runtime settings changes. */
void audio_volume_gain_recompute(void);

/* Same-spec gapless: give the engine the next track path.  It is consumed at
 * EOF; if the next track has the same rate/channels the PCM stays open and
 * the switch is sample-continuous.  Call audio_set_next(NULL) to clear. */
int  audio_set_next(const char *path);
/* 1 once after an in-stream gapless switch; path is the newly audible track. */
int  audio_take_track_change(char *path, int cap);
/* 1 when the engine stopped at EOF but has a next path that needs a new PCM
 * configuration (different rate/format).  Caller should audio_start(path). */
int  audio_take_auto_next(char *path, int cap);
/* 1 once when the stream reached EOF and drained with no next track. */
int  audio_take_eos(void);
/* Copy the currently audible path; 0 on success, -1 if there is none. */
int  audio_current_path(char *path, int cap);

/* 0..120, the CXD3778GF master-volume table index (and UI volume). */
int  audio_set_volume(int volume);
/* Locked snapshot for the decoder/worker: do not read g_volume/g_hw_volume
 * directly across threads. */
int  audio_volume_snapshot(void);
int  audio_hw_volume_active(void);
/* EQ loudness compensation, in dB, applied on top of the saved volume through
 * the DAC volume table.  Returns the actually applied value after the
 * hardware range is clamped.  Does not change the saved volume. */
double audio_set_eq_trim_db(double db);
double audio_eq_trim_db(void);
/* Solo A2DP sink (receiver) mode owns the DAC: the incoming PCM is already at
 * full scale and is not per-track loudness-normalised on the DAC table, so DAC
 * trims are bypassed in solo sink mode (while mix mode keeps shared EQ trim on
 * the DAC table per ADR-0091 D5).  on=1 bypasses the solo DAC trims without
 * forgetting them; on=0 restores the normal mapping on the next volume write. */
void audio_sink_mode_set(int on);
int  audio_sink_mode(void);
double audio_position_seconds(void);

/* External-output mode (USB DAC or Bluetooth receiver).  In solo mode local
 * playback is stopped first; in mix mode (ADR-0091) `audio_mix_enter()` hands
 * `hw:0,0` to `audio/mix.c` while keeping local playback running.  Configures
 * the shared CXD3778GF route/mixer and keeps volume keys live.
 *
 * Returns 1 when the hardware volume table was applied, 0 when the caller
 * must scale PCM in software.  Call end() when leaving the external mode. */
int  audio_external_output_begin(int volume);
void audio_external_output_end(void);
/* Select the bridge's live route while USB DAC mode is active: 1 = BlueALSA,
 * 0 = the internal CXD3778GF.  The backend calls this when it opens the
 * stream and when a peer connects/disconnects mid-stream. */
void audio_external_output_set_bt(int is_bt);
int  audio_external_output_is_bt(void);
int  audio_external_output_volume(void);
/* 1 when the bridge must not scale samples (local hardware table or BT/AVRCP
 * volume owns the level). */
int  audio_external_output_hw_volume(void);
/* 1 while an external mode (USB DAC or BT receiver) is active.  Power policy
 * treats this as an external mode: no CPU downclock and no idle auto-shutdown. */
int  audio_external_output_active(void);

/* Visualizer tap: the last PCM window the writer queued for output.
 * Interleaved 16-bit stereo frames (mono sources are duplicated); returns the
 * frame count, or 0 when no stream is active.  `rate` is the stream rate and
 * `channels` is always 2 for this tap.  It may lead the audible output by the
 * backend buffer. */
int  audio_read_pcm_stereo(int16_t *dst, int max_frames, int *rate,
                           int *channels);
/* Continuous tap sink: called from the output writer with every chunk it is
 * about to hand to the backend, stereo interleaved S16, so a second process can
 * follow the stream without sampling gaps.  `rate` is the engine rate (0 when
 * unknown).  Set once by the daemon; the sink must not block the audio path. */
typedef void (*AudioTapSink)(void *ctx, const int16_t *pcm, int frames,
                             int rate);
void audio_tap_set_sink(AudioTapSink fn, void *ctx);

/* Legacy mono-downmixed view of the same window. */
int  audio_read_pcm(int16_t *dst, int max_samples);

/* Current source depth (16/24/32) and the output container the backend
 * actually opened (S16/S24/S32).  The two differ when a 24-bit source falls
 * back on hardware that cannot do S24/S32, or when A2DP forces S16. */
int  audio_source_bit_depth(void);
int  audio_output_bit_depth(void);

#endif
