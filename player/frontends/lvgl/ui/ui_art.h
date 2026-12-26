/* ui_art.h - frontend artwork loading (ADR-0100 Phase 4, formerly
 * compat_shim/artwork_cache).
 *
 * The shell has no image decoders: the daemon resolves a source path (track or
 * sidecar) into a raw BGRA cache file and the shell only reads those bytes.
 * The owner thread pumps resolve requests; thumbnail workers wait on a small
 * LRU with negative results, safe across threads.
 */
#ifndef PLAYER_UI_ART_H
#define PLAYER_UI_ART_H

#include <stdint.h>

#include "lvgl/lvgl.h"
#include "musicos_frontend/mf.h"

/* Bind the shared SDK client to the artwork cache (owner thread). */
void ui_art_bind(MfClient *client);
/* Owner-thread pump: issue queued artwork.resolve requests. */
void ui_art_pump(void);
/* Record an artwork.ready event (or its negative result). */
void ui_art_ready(const MfEvent *ev);
/* Decode `source` (a track path, image path or cached cover path) to BGRA at
 * most `max_side` pixels on the long edge.  Returns 0 and fills `out_data`
 * (free with ui_art_free) / `out_dsc`.  Safe from a worker thread. */
int ui_art_load(const char *source, int max_side, uint8_t **out_data,
                lv_image_dsc_t *out_dsc);

void ui_art_free(uint8_t *data);

#endif /* PLAYER_UI_ART_H */
