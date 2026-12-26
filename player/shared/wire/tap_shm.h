/* wire/tap_shm.h - the audio data plane: a read-only PCM ring in POSIX SHM.
 *
 * `musicosd` owns the mapping and publishes the last output window at its own
 * cadence (the audio tap already exposes a non-consuming stereo window);
 * frontends mmap the same object read-only and consume it at 60 fps for
 * scope/FFT work without a single syscall per frame.
 *
 * The header layout is a wire format (ADR-0098 D4): magic/version guard a
 * mismatch, `write_frame` is the monotonic total frames written and the reader
 * retries when the wrap-around lapped it.
 */
#ifndef PLAYER_CORE_TAP_SHM_H
#define PLAYER_CORE_TAP_SHM_H

#include <stdatomic.h>
#include <stdint.h>

#define MUSICOS_TAP_MAGIC 0x4D544150u   /* "MTAP" */
#define MUSICOS_TAP_VERSION 1u
#define MUSICOS_TAP_FRAMES 32768u
#define MUSICOS_TAP_NAME "/musicos-tap"
#define MUSICOS_TAP_PATH "/dev/shm/musicos-tap"

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t sample_rate;
    uint32_t channels;
    uint32_t active_sources;   /* bit0 local, bit1 usbdac, bit2 btsink */
    uint32_t ring_frames;
    _Atomic uint64_t write_frame;   /* monotonic frames published */
    int16_t peak_l;
    int16_t peak_r;
    _Atomic uint32_t clip_seq;      /* incremented on mix saturation clamp */
    uint32_t reserved[7];
    int16_t pcm[MUSICOS_TAP_FRAMES * 2];
} MusicosTapShm;

typedef struct TapShm TapShm;      /* publisher (daemon) */
typedef struct TapReader TapReader; /* reader (frontend) */

/* Create (or re-open) the ring, zeroing the payload when a stale mapping of a
 * different version is found.  Returns NULL when SHM is unavailable. */
TapShm *tap_shm_create(const char *name);
void tap_shm_destroy(TapShm *t);
/* Publish one interleaved S16 stereo window.  Safe with frames == 0. */
void tap_shm_publish(TapShm *t, const int16_t *pcm, int frames, int rate,
                     unsigned active_sources);
/* Bump the monotonic overload counter (called by mix thread on saturation). */
void tap_shm_note_clip(TapShm *t);
/* Unlink the object (daemon shutdown). */
void tap_shm_unlink(const char *name);

/* Reader side.  `frames` is clamped to the ring size.  Returns the number of
 * frames copied (0 when the writer has not published anything yet). */
TapReader *tap_reader_open(const char *name);
void tap_reader_close(TapReader *r);
int tap_reader_read(TapReader *r, int16_t *dst, int frames, int *rate,
                    int *active_sources);
/* Incremental peak & clip meter over newly published frames since *last_wf.
 * Pass *last_clip_seq = UINT32_MAX on the first call to seed without flashing
 * historical clips.  Returns 1 when new frames were scanned, 0 when the stream
 * is idle/paused, -1 on invalid reader. */
int tap_reader_meter(TapReader *r, uint64_t *last_wf, uint32_t *last_clip_seq,
                     int *peak_out, int *clipped_out);

#endif /* PLAYER_CORE_TAP_SHM_H */
