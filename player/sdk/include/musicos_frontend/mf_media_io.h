/* mf_media_io.h - UI-framework-free data-plane helpers (ADR-0100 D4).
 *
 * Nothing here may depend on LVGL, EGL/GLES2 or SDL: a GLES2 Cover Flow and a
 * CLI/TUI share the same helpers.  The artwork cache file format is the
 * B,G,R,A byte order documented in docs/frontend-protocol.md §8, which is why
 * the pixel reader is a stateless function with no MfClient: a background
 * thumbnail thread may call it concurrently while the UI thread talks to the
 * daemon (ADR-0100 D2.3).
 *
 * Two data paths are available:
 *   - local PCM tap: `mf_tap_open()` maps MusicosTapShm read-only and
 *     `mf_tap_read_stereo()` returns the newest published window;
 *   - external input scope: `mf_scope_read_stereo()` wraps the transitional
 *     JSON `btsink.scope` / `usbdac.scope` methods on the owner thread with a
 *     non-blocking cache.  Phase 3d (ARCH-04) can switch the latter to SHM
 *     without changing the signature.
 *
 * Frozen: ADR-0100 Phase 2b (2026-12-13).  Phase 2a/2b exercised this
 * header from a headless CLI and a non-LVGL reference frontend; no
 * signature change was needed.  Changing it now requires a new ADR.
 */
#ifndef MUSICOS_FRONTEND_MF_MEDIA_IO_H
#define MUSICOS_FRONTEND_MF_MEDIA_IO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "musicos_frontend/mf_types.h"


/* Read a cached `.argb` cover into `pixels` as B,G,R,A bytes.  Pure function:
 * no MfClient, no socket, no global state; safe from any thread.  `pixels`
 * must hold at least width*height*4 bytes; width/height are returned through
 * the out pointers when non-NULL.  The file is `side*side*4` bytes, so the
 * reader derives `side` from the file size. */
MfError mf_artwork_read_file_bgra(const char *cache_path, uint8_t *pixels,
                                  size_t cap, int *width, int *height);

/* Ask the daemon to resolve/decode artwork for `source_path` (usually the
 * track path or its embedded-cover key) and write the ARGB cache file.
 * Asynchronous: the answer (cache path on success, source path on failure)
 * arrives as MF_EV_ARTWORK_READY inside a later mf_tick().  `nowait` asks the
 * daemon to prefetch in the background; a pending answer is followed by a
 * second MF_EV_ARTWORK_READY when the cache file is ready. */
MfError mf_artwork_resolve(MfClient *mf, const char *source_path, int max_side,
                           bool nowait);

/* Read-only PCM tap reader (MusicosTapShm).  Opaque: no wire/tap_shm.h in the
 * public headers, so the SDK compiles as strict C99.  `shm_path` accepts the
 * protocol's `/dev/shm/name` endpoint as well as the bare POSIX SHM name.
 *
 * The reader is independent of MfClient and maps one daemon lifetime.  When a
 * later MF_EV_VIEW_COMMITTED reports a different `daemon_instance` or
 * `shm_tap_path`, close the reader and mf_tap_open() the new path: a restarted
 * daemon creates a new SHM object, and the old mapping must not be read. */
typedef struct MfTapReader MfTapReader;
MfTapReader *mf_tap_open(const char *shm_path);
/* Interleaved S16 stereo frames; returns frames read (0 when nothing new). */
int mf_tap_read_stereo(MfTapReader *reader, int16_t *interleaved, int frames);
/* Incremental peak & overload meter over newly published frames since *cursor.
 * Seed *clip_seq to UINT32_MAX on first call.  Returns 1 with new frames, 0
 * when idle/paused, -1 on error. */
int mf_tap_read_meter(MfTapReader *reader, uint64_t *cursor,
                      uint32_t *clip_seq, int *peak_out, bool *clipped_out);
void mf_tap_close(MfTapReader *reader);

typedef enum MfScopeSource {
    MF_SCOPE_AUTO = 0,             /* BT sink while it plays, else USB DAC */
    MF_SCOPE_BT_SINK = 1,
    MF_SCOPE_USBDAC = 2
} MfScopeSource;

/* Non-blocking external-input scope.  Requests one `btsink.scope` /
 * `usbdac.scope` window (at most 2048 frames) when the local cache is empty,
 * throttled to ~20 windows/s, and returns whatever is already buffered.
 * Returns the number of interleaved stereo frames copied; 0 means "call again
 * after the next mf_tick()".  Must run on the client owner thread. */
int mf_scope_read_stereo(MfClient *mf, MfScopeSource source,
                         int16_t *interleaved, int frames);
/* Incremental peak meter over the external-input SHM scope ring.  Returns 1
 * when new frames were scanned, 0 when idle, -1 when SHM scope is unavailable. */
int mf_scope_read_meter(MfClient *mf, uint64_t *cursor, int *peak_out);

/* Non-blocking loudness lookup backed by a small owner-thread cache of
 * `loudness.get` replies.  Returns:
 *   0  - analyzed, `*lufs` populated;
 *   1  - `loudness.get` in flight (poll again after a later mf_tick());
 *  -1  - not analyzed yet or disconnected; caller may queue
 *       `mf_cmd_loudness_request()`. */
int mf_loudness_lookup(MfClient *mf, const char *path, double *lufs);

#endif /* MUSICOS_FRONTEND_MF_MEDIA_IO_H */
