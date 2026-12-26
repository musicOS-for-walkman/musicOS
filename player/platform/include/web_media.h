/* web_media.h - async remote media bridge for the WASM demo.
 *
 * Device and host builds have all music on local filesystems, so every helper
 * compiles to a zero-cost inline stub.  In Emscripten builds, when a remote
 * media manifest (e.g. Cloudflare R2) is configured, tracks are pre-indexed in
 * a prebuilt library.db and fetched asynchronously into MEMFS on demand.
 */
#ifndef PLATFORM_WEB_MEDIA_H
#define PLATFORM_WEB_MEDIA_H

#include <stddef.h>

#ifdef __EMSCRIPTEN__

/* 1 when a remote manifest was loaded at boot (keeps /contents/Music rows
 * intact during manual rescans that only scan a mounted local SD folder). */
int web_media_has_remote(void);

/* Ensure `path` is present in MEMFS before playback starts:
 *   1  ready now (materialized in MEMFS or not a remote-managed track)
 *   0  async download in flight; caller waits for web_media_take_ready()
 *  -1  download could not be started
 */
int web_media_ensure(const char *path);

/* Non-blocking background prefetch hint (e.g. first track or next in queue). */
void web_media_prefetch(const char *path);

/* Pop the latest completed/failed download notification for the active wait.
 * Returns 1 when an event was popped, 0 otherwise. */
int web_media_take_ready(char *out_path, size_t cap, int *out_ok);

/* Drop any in-flight playback wait (e.g. user paused or switched tracks). */
void web_media_cancel_wait(void);

#else

static inline int web_media_has_remote(void) { return 0; }
static inline int web_media_ensure(const char *path) { (void)path; return 1; }
static inline void web_media_prefetch(const char *path) { (void)path; }
static inline int web_media_take_ready(char *out_path, size_t cap, int *out_ok) {
    (void)out_path; (void)cap; (void)out_ok;
    return 0;
}
static inline void web_media_cancel_wait(void) {}

#endif

#endif /* PLATFORM_WEB_MEDIA_H */
