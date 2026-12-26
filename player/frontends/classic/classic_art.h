// SPDX-License-Identifier: GPL-3.0-or-later
/* classic_art.h - bounded async artwork LRU over mf_artwork_* (ADR-0100 D4). */
#ifndef MUSICOS_CLASSIC_ART_H
#define MUSICOS_CLASSIC_ART_H

#include <stdbool.h>
#include <stdint.h>

#include "musicos_frontend/mf.h"

typedef struct ClassicArt ClassicArt;

typedef struct ClassicArtImage {
    const uint32_t *pixels; /* BGRA pixels */
    int             w;
    int             h;
} ClassicArtImage;

ClassicArt *classic_art_create(void);
void        classic_art_destroy(ClassicArt *art);

/* Non-blocking lookup: returns true and fills *out on hit; on miss schedules
 * mf_artwork_resolve(nowait=true) once and returns false until ready. */
bool classic_art_get(ClassicArt *art, MfClient *mf, const char *source_path,
                     int max_side, ClassicArtImage *out);

/* Handle MF_EV_ARTWORK_READY from mf_tick(); returns true if a cover loaded. */
bool classic_art_on_ready(ClassicArt *art, const MfEventArtwork *ev);

#endif /* MUSICOS_CLASSIC_ART_H */
