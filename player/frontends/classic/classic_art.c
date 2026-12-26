// SPDX-License-Identifier: GPL-3.0-or-later
/* classic_art.c - bounded 16-slot BGRA cover LRU for musicos-ui-classic. */
#include "classic_art.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CART_SLOTS 16
#define CART_MAX_SIDE 200

typedef enum CartState {
    CART_EMPTY = 0,
    CART_PENDING = 1,
    CART_READY = 2,
    CART_MISSING = 3
} CartState;

typedef struct CartSlot {
    char      source[MF_MAX_PATH];
    int       side;
    CartState state;
    uint32_t  stamp;
    uint32_t *pixels;
    int       w;
    int       h;
} CartSlot;

struct ClassicArt {
    uint32_t clock;
    CartSlot slots[CART_SLOTS];
};

ClassicArt *classic_art_create(void) {
    return (ClassicArt *)calloc(1, sizeof(ClassicArt));
}

void classic_art_destroy(ClassicArt *art) {
    if (!art) return;
    for (int i = 0; i < CART_SLOTS; i++) free(art->slots[i].pixels);
    free(art);
}

static CartSlot *find_slot(ClassicArt *art, const char *src, int side) {
    for (int i = 0; i < CART_SLOTS; i++) {
        if (art->slots[i].state != CART_EMPTY &&
            art->slots[i].side == side &&
            strcmp(art->slots[i].source, src) == 0)
            return &art->slots[i];
    }
    return NULL;
}

static CartSlot *alloc_slot(ClassicArt *art) {
    int victim = 0;
    uint32_t oldest = UINT32_MAX;
    for (int i = 0; i < CART_SLOTS; i++) {
        if (art->slots[i].state == CART_EMPTY) {
            victim = i;
            break;
        }
        if (art->slots[i].stamp < oldest) {
            oldest = art->slots[i].stamp;
            victim = i;
        }
    }
    CartSlot *s = &art->slots[victim];
    free(s->pixels);
    memset(s, 0, sizeof(*s));
    return s;
}

bool classic_art_get(ClassicArt *art, MfClient *mf, const char *source_path,
                     int max_side, ClassicArtImage *out) {
    if (!art || !source_path || !source_path[0]) return false;
    if (max_side <= 0 || max_side > CART_MAX_SIDE) max_side = 176;
    art->clock++;

    CartSlot *s = find_slot(art, source_path, max_side);
    if (s) {
        s->stamp = art->clock;
        if (s->state == CART_READY && s->pixels && out) {
            out->pixels = s->pixels;
            out->w = s->w;
            out->h = s->h;
            return true;
        }
        return false;
    }

    if (!mf) return false;
    s = alloc_slot(art);
    snprintf(s->source, sizeof(s->source), "%s", source_path);
    s->side = max_side;
    s->state = CART_PENDING;
    s->stamp = art->clock;
    if (mf_artwork_resolve(mf, source_path, max_side, true) != MF_OK) {
        /* Retry later if send queue was momentarily busy. */
        s->state = CART_EMPTY;
    }
    return false;
}

bool classic_art_on_ready(ClassicArt *art, const MfEventArtwork *ev) {
    if (!art || !ev || !ev->source_path[0]) return false;
    CartSlot *s = find_slot(art, ev->source_path, ev->side);
    if (!s) {
        /* Match regardless of side if daemon resolved a nearby side. */
        for (int i = 0; i < CART_SLOTS; i++) {
            if (art->slots[i].state == CART_PENDING &&
                strcmp(art->slots[i].source, ev->source_path) == 0) {
                s = &art->slots[i];
                break;
            }
        }
    }
    if (!s) return false;

    if (!ev->ready || !ev->path[0]) {
        s->state = CART_MISSING;
        return false;
    }

    int side = ev->width > 0 ? ev->width : (ev->side > 0 ? ev->side : 176);
    if (side > CART_MAX_SIDE) side = CART_MAX_SIDE;
    size_t cap = (size_t)CART_MAX_SIDE * (size_t)CART_MAX_SIDE * 4u;
    uint8_t *buf = (uint8_t *)malloc(cap);
    if (!buf) return false;

    int w = 0, h = 0;
    MfError err = mf_artwork_read_file_bgra(ev->path, buf, cap, &w, &h);
    if (err != MF_OK || w <= 0 || h <= 0) {
        free(buf);
        s->state = CART_MISSING;
        return false;
    }

    free(s->pixels);
    s->pixels = (uint32_t *)buf;
    s->w = w;
    s->h = h;
    s->state = CART_READY;
    s->stamp = ++art->clock;
    return true;
}
