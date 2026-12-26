/* cover_thumbs.h - async album-art thumbnails for full-height list rows.
 *
 * The list pools reuse a handful of rows, so a thumbnail must survive scrolling
 * and must never block the UI thread on JPEG decode.  Each row owns a
 * CoverThumb; cover_thumb_set_track() applies a cached image immediately or
 * leaves the grey music-note placeholder and queues a decode on one worker
 * thread.  Pages poll cover_thumbs_version() from their 100 ms UI tick and
 * rebind the visible rows when a decode lands.
 *
 * The cache is keyed by an explicit sibling cover (cover.jpg/cover.png) first,
 * then by the album identity (cover_thumb_set_track_group) when the caller
 * supplies one, otherwise by the track path (embedded-cover fallback).  One
 * album cover therefore decodes once for all its tracks.  Entries with pins
 * > 0 (currently displayed rows) are never evicted.
 *
 * See ADR-0040.
 */
#ifndef PLAYER_UI_COVER_THUMBS_H
#define PLAYER_UI_COVER_THUMBS_H

#include "lvgl/lvgl.h"

/* Decode size.  Rows display the image at their full height (92 px browser,
 * 84 px queue); 96 px keeps it crisp and is still cheap to decode. */
#define COVER_THUMB_SIZE 96

/* Per-row state.  Zero-initialise it; cover_thumb_create() fills the widgets. */
typedef struct {
    lv_obj_t *frame;
    lv_obj_t *img;
    lv_obj_t *ph;
    char key[512];
    int pinned;
} CoverThumb;

/* Starts the worker (idempotent).  Returns 0 when it is running. */
int cover_thumbs_init(void);

/* Stops and joins the worker and frees the cache.  Safe to call twice. */
void cover_thumbs_shutdown(void);

/* Builds the rounded frame, the grey note placeholder and the image child. */
void cover_thumb_create(CoverThumb *t, lv_obj_t *parent, int x, int y, int size);

/* Hides/shows the whole tile; hiding also unpins the current cache entry. */
void cover_thumb_show(CoverThumb *t, int show);

/* Bind `t` to a track.  `cover_path` is the sibling cover.jpg/cover.png (may
 * be empty);
 * `track_path` is used for the embedded-cover fallback. */
void cover_thumb_set_track(CoverThumb *t, const char *cover_path,
                           const char *track_path);

/* Shared album-identity key used by browser rows, playlist rows and GPU
 * providers: case-folded whitespace-collapsed album_artist \x01 album. */
void cover_thumb_album_key(char *dst, size_t cap, const char *a, const char *b);

/* Bind with an explicit album-identity key (same group key used by GPU rows,
 * e.g. album_artist + ALBUM).  An explicit cover_path wins as the cache key;
 * group is used only when no sibling cover path is known, then track_path. */
void cover_thumb_set_track_group(CoverThumb *t, const char *group,
                                 const char *cover_path,
                                 const char *track_path);

/* No track on this row: image and placeholder reset, cache entry unpinned. */
void cover_thumb_clear(CoverThumb *t);

/* Monotonic counter bumped when a decode succeeds or fails.  Pages compare it
 * in their tick and rebind the visible rows when it changed. */
unsigned cover_thumbs_version(void);

/* Queued + currently-decoding requests; 0 when the worker is idle.  Used by
 * the --dump harness to capture the final rows instead of placeholders. */
int cover_thumbs_pending(void);

/* Pin a decoded thumbnail without an LVGL widget (the GPU row scene).  Returns
 * a handle >= 0 and sets *dsc when the image is ready, or leaves *dsc NULL and
 * keeps the request queued.  Release with cover_thumbs_release(). */
int cover_thumbs_acquire(const char *cover_path, const char *track_path,
                         const lv_image_dsc_t **dsc);
/* Same, but with an explicit group key (album identity) so every copy of an
 * album shares one entry even when paths/directories differ. */
int cover_thumbs_acquire_key(const char *key, const char *cover_path,
                             const char *track_path,
                             const lv_image_dsc_t **dsc);
void cover_thumbs_release(int handle);
/* Image of a pinned handle, or NULL while it is still decoding. */
const lv_image_dsc_t *cover_thumbs_dsc(int handle);
/* Re-queue a pinned handle whose request was dropped (state EMPTY) without
 * changing the pin count.  Safe to call on every row re-render. */
void cover_thumbs_ensure(int handle, const char *cover_path,
                         const char *track_path);

#endif /* PLAYER_UI_COVER_THUMBS_H */
