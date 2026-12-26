// SPDX-License-Identifier: GPL-3.0-or-later
/* classic_coverflow.h - Mali-450 / desktop GLES2 3D perspective Cover Flow. */
#ifndef MUSICOS_CLASSIC_COVERFLOW_H
#define MUSICOS_CLASSIC_COVERFLOW_H

#include <stdbool.h>
#include <stdint.h>

#include "classic_app.h"

typedef struct ClassicCoverFlow ClassicCoverFlow;

ClassicCoverFlow *classic_cf_create(void);
void              classic_cf_destroy(ClassicCoverFlow *cf);

/* Release GL resources (called when GL context is torn down or rebuilt). */
void classic_cf_release_gl(ClassicCoverFlow *cf);

/* Step spring physics for cf_pos & cf_flip_t; returns true if still animating. */
bool classic_cf_step(ClassicApp *app, uint32_t now_ms);

/* Render the 3D perspective album stack, reflections, and 3D flip-card track
 * list inside the active GLES2 frame (called from classic_gpu_present). */
void classic_cf_draw_gl(ClassicCoverFlow *cf, ClassicApp *app,
                        bool has_bgra, int panel_w, int panel_h);

/* Render the 3D tilted Now Playing album cover + perspective floor reflection
 * on the left half of the Now Playing LCD stage. */
void classic_cf_draw_np_gl(ClassicCoverFlow *cf, ClassicApp *app,
                           bool has_bgra, int panel_w, int panel_h);

/* Fetch (or upload into the bounded 16-slot LRU) a GL cover texture for src;
 * returns the pre-baked studio vinyl placeholder if unavailable/pending. */
unsigned classic_cf_cover_tex(ClassicCoverFlow *cf, ClassicApp *app,
                              bool has_bgra, const char *src);

#endif /* MUSICOS_CLASSIC_COVERFLOW_H */
