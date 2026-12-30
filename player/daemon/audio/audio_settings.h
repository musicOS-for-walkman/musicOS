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

/* Generic frontend UI SFX channel (RFC-0001): opt-in switch (default 0),
 * per-route gates (wired default 1, Bluetooth A2DP & AirPlay 2 default 0),
 * and relative gain in dB (-24..0, default -12 dB), persisted in audio.conf.
 * `audio_settings_ui_sfx_gain_q15()` and `audio_settings_ui_sfx_route()` are
 * single atomic loads for audio hot paths. */
typedef enum {
    AUDIO_SFX_ROUTE_WIRED = 0,
    AUDIO_SFX_ROUTE_BT = 1,
    AUDIO_SFX_ROUTE_AIRPLAY = 2,
    AUDIO_SFX_ROUTE_COUNT
} AudioSfxRoute;

int audio_settings_ui_sfx(void);
int audio_settings_ui_sfx_write(int on);
int audio_settings_ui_sfx_route(AudioSfxRoute route);
int audio_settings_ui_sfx_route_write(AudioSfxRoute route, int on);
int audio_settings_ui_sfx_gain_db(void);
int audio_settings_ui_sfx_gain_db_write(int db);
int audio_settings_ui_sfx_gain_q15(void);

/* Sound Effects (fx.h).  Types and modes keep their value while the effect is
 * off.  Writes persist audio.conf; out-of-range values return -1. */
typedef enum {
    AUDIO_FX_BYPASS = 0,    /* 0/1: all effects off without losing choices */
    AUDIO_FX_VINYL,         /* 0/1 */
    AUDIO_FX_VINYL_TYPE,    /* 1 standard, 2 arm, 3 turntable, 4 surface */
    AUDIO_FX_DSEE,          /* 0/1 */
    AUDIO_FX_DSEE_MODE,     /* 0 standard, 1 female, 2 male, 3 percussion,
                             * 4 strings */
    AUDIO_FX_KEYS
} AudioFxKey;
int audio_settings_fx(AudioFxKey key);
int audio_settings_fx_write(AudioFxKey key, int value);

#endif /* PLAYER_AUDIO_AUDIO_SETTINGS_H */
