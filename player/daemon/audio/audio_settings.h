/* audio_settings.h - persistent audio hardware preferences.
 *
 * The headphone gain mode and the loudness normalizer live in
 * /opt3/musicOS/data/audio.conf, separate from the UI volume and the playback
 * session.  Since ADR-0087 the loudness target is stored per output route.
 */
#ifndef PLAYER_AUDIO_AUDIO_SETTINGS_H
#define PLAYER_AUDIO_AUDIO_SETTINGS_H

#include "daemon/audio/audio.h"

/* 0 = normal, 1 = high.  Loads lazily; a missing/invalid file means normal. */
int audio_high_gain(void);

/* Persist and apply.  Returns 0 on success, -1 if the file cannot be written. */
int audio_high_gain_set(int on);

/* Loudness normalizer switch, default on. */
int audio_settings_loudness(void);
int audio_settings_loudness_write(int on);

/* Per-route target: -16 / -14 / -12 LUFS, or AUDIO_LOUDNESS_TARGET_OFF (0).
 * Defaults: PLAYBACK -16 (the ADR-0085 behaviour), USBDAC and SINK off, so an
 * upgraded device keeps attenuating only what it attenuated before. */
int audio_settings_loudness_target(AudioLoudnessRoute route);

/* Persist a target.  Rejects values outside {-16, -14, -12, 0} and out-of-range
 * routes with -1, leaving the file untouched. */
int audio_settings_loudness_target_write(AudioLoudnessRoute route, int lufs);

/* 1 when lufs is a target the device accepts (0 or -16 / -14 / -12). */
int audio_settings_target_valid(int lufs);

/* ADR-0091 mix mode (D2/D3).  The switch defaults to 0 (exclusive output,
 * current behaviour).  The fixed output parameters pick the spec the mix
 * session opens the device with: 48/96/192 kHz (default 96000) and a
 * 16/24/32 container (default 32).  Writes persist audio.conf and reject
 * out-of-whitelist values with -1. */
int audio_settings_mix(void);
int audio_settings_mix_write(int on);
int audio_settings_mix_rate(void);
int audio_settings_mix_rate_write(int rate);
int audio_settings_mix_rate_valid(int rate);
int audio_settings_mix_bits(void);
int audio_settings_mix_bits_write(int bits);
int audio_settings_mix_bits_valid(int bits);
/* D4 source faders as Q20 multipliers (0/1 = local/external), persisted to
 * audio.conf and clamped to [1, unity]; default unity/2. */
int audio_settings_mix_fader(int source);
int audio_settings_mix_fader_write(int source, int q20);
/* Slider drags coalesce: the write above publishes the value in memory
 * immediately and marks audio.conf dirty; tick() persists at most once per
 * second and flush() forces it (shutdown / leaving the page). */
void audio_settings_tick(void);
void audio_settings_flush(void);

/* Stereo channel balance (-10..+10, 0 = center) and mono downmix (0/1).
 * Applied lock-free in the PCM output paths and persisted in audio.conf. */
int audio_settings_balance(void);
int audio_settings_balance_write(int balance);
int audio_settings_mono(void);
int audio_settings_mono_write(int on);

#endif /* PLAYER_AUDIO_AUDIO_SETTINGS_H */
