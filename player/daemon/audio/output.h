/* audio_output.h - the output backend seam of the audio engine.
 *
 * audio.c used to carry two complete output implementations behind
 * #ifdef MUSICOS_HOST: SDL2 on the desktop, ALSA on the device.  They are now
 * two files that implement one function table, and audio.c has no host
 * conditional at all.
 *
 * Only one backend is linked per target (see the Makefile): audio_out_alsa.c
 * for the device, audio_out_sdl.c for the desktop.  Private to the module.
 */
#ifndef PLAYER_AUDIO_OUTPUT_H
#define PLAYER_AUDIO_OUTPUT_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

typedef struct {
    unsigned rate;
    int channels;
    /* Wire container the backend should open: 16 = S16_LE, 24 = S24_LE
     * (24 significant bits in a 32-bit word), 32 = S32_LE.  The engine sets
     * this from the source bit depth; open() may downgrade it when the device
     * cannot honour the request and must report the value it actually opened. */
    int bits;
} OutputSpec;

typedef struct {
    int (*open)(OutputSpec *spec);
    void (*close)(int drain);
    int (*prepare)(void);
    int (*start)(void);
    int (*drop)(void);
    int (*pause)(int enable);
    /* Writes interleaved int32 at full 32-bit scale; the backend converts to
     * the wire format in spec.bits (see audio/sample_convert.h).  May block,
     * and may return a short count (the non-blocking ALSA PCM does when its
     * ring is nearly full): the caller retries the rest of the chunk,
     * negative means hard failure. */
    ssize_t (*write)(const int32_t *buf, size_t frames);

    /* Frames still queued at the device; used to report the audible position
     * rather than the decoder's position. */
    long (*delay_frames)(void);

    /* A new PCM device may only be selected while nothing is open. */
    int (*device_settable)(void);

    /* Hardware volume.  The device has a DAC volume table and an amixer path;
     * the desktop scales samples instead, so these are no-ops here. */
    int (*volume_table_ready)(void);   /* 0 when hardware volume is usable */
    /* trim_steps is an additional DAC-volume-table offset used by
     * loudness compensation; the desktop backend ignores it. */
    void (*hw_volume_set)(int volume, int trim_steps);
    /* Calibration override: write a raw DAC volume-table index (0..120)
     * directly, bypassing the user volume mapping.  The desktop backend has
     * no table and treats this as a no-op. */
    void (*hw_volume_raw_set)(int raw);
    void (*mixer_prepare)(int is_bt);
    /* Re-apply the mixer (headphone amp/gain) after a jack or gain change. */
    void (*refresh_mixer)(void);
    /* Output-side underrun/recovery count since open (AUD/SRA backend
     * decoupling: stats live with the backend, not the engine).  May be
     * NULL; callers treat that as 0. */
    long (*xruns)(void);
} AudioOutputOps;

extern const AudioOutputOps audio_out_ops;
extern const AudioOutputOps audio_out_airplay_ops;

static inline const AudioOutputOps *audio_active_out_ops(int airplay) {
    return airplay ? &audio_out_airplay_ops : &audio_out_ops;
}

#endif /* PLAYER_AUDIO_OUTPUT_H */
