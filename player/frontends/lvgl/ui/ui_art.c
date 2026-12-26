/* ui_art.c - frontend artwork loader and owner-thread request cache.
 *
 * Moved out of the transitional compat_shim/ in ADR-0100 Phase 4.  The SDK
 * resolves a source path to a BGRA cache file on the owner thread; thumbnail
 * workers wait on the small LRU/negative cache (Phase 3c).
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "frontends/lvgl/ui/ui_art.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "musicos_frontend/mf_media_io.h"

static MfClient *g_client;
static pthread_t g_owner;
static int g_owner_set;

/* The UI routinely holds a 448px now-playing cover plus a screen of 96px
 * thumbnails; a 16-entry, append-only cache ran out after the first page and
 * then made every worker wait for the full 3 s timeout.  Keep a small LRU that
 * also remembers negative answers. */
#define ART_CACHE_MAX 32
#define ART_REQ_MAX 32
enum { ART_PENDING = 0, ART_READY, ART_MISSING };

typedef struct {
    char source[512];
    int side;
    int state;
    char path[512];
    int width;
    int height;
    unsigned long used;
} ArtCache;
typedef struct {
    char path[512];
    int side;
} ArtReq;

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;
static ArtCache g_cache[ART_CACHE_MAX];
static int g_cache_n;
static unsigned long g_clock;
static ArtReq g_req[ART_REQ_MAX];
static int g_req_n;

void ui_art_bind(MfClient *client) {
    g_client = client;
    g_owner = pthread_self();
    g_owner_set = 1;
}

static int is_owner(void) {
    return g_owner_set && pthread_equal(pthread_self(), g_owner);
}

static int norm_side(int side) { return side > 0 ? side : 448; }

static ArtCache *cache_find(const char *source, int side) {
    for (int i = 0; i < g_cache_n; i++)
        if (g_cache[i].side == side && !strcmp(g_cache[i].source, source)) {
            g_cache[i].used = ++g_clock;
            return &g_cache[i];
        }
    return NULL;
}

/* Prefer evicting a completed entry over one whose worker is still waiting. */
static ArtCache *cache_alloc(void) {
    if (g_cache_n < ART_CACHE_MAX) return &g_cache[g_cache_n++];
    ArtCache *victim = NULL;
    for (int i = 0; i < g_cache_n; i++) {
        ArtCache *c = &g_cache[i];
        if (c->state == ART_PENDING) continue;
        if (!victim || c->used < victim->used) victim = c;
    }
    if (!victim) {
        victim = &g_cache[0];
        for (int i = 1; i < g_cache_n; i++)
            if (g_cache[i].used < victim->used) victim = &g_cache[i];
    }
    memset(victim, 0, sizeof(*victim));
    return victim;
}

void ui_art_ready(const MfEvent *ev) {
    if (!ev || ev->kind != MF_EV_ARTWORK_READY) return;
    int side = norm_side(ev->u.artwork.side);
    pthread_mutex_lock(&g_mu);
    ArtCache *c = cache_find(ev->u.artwork.source_path, side);
    if (!c) c = cache_alloc();
    memset(c, 0, sizeof(*c));
    snprintf(c->source, sizeof(c->source), "%s", ev->u.artwork.source_path);
    c->side = side;
    c->used = ++g_clock;
    if (ev->u.artwork.ready) {
        c->state = ART_READY;
        snprintf(c->path, sizeof(c->path), "%s", ev->u.artwork.path);
        c->width = ev->u.artwork.width;
        c->height = ev->u.artwork.height;
    } else {
        c->state = ART_MISSING;   /* negative cache: wake waiters at once */
    }
    pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_mu);
}

void ui_art_pump(void) {
    if (!g_client || !is_owner()) return;
    ArtReq batch[ART_REQ_MAX];
    int n;
    pthread_mutex_lock(&g_mu);
    n = g_req_n;
    memcpy(batch, g_req, sizeof(batch[0]) * (size_t)n);
    g_req_n = 0;
    pthread_mutex_unlock(&g_mu);
    for (int i = 0; i < n; i++)
        (void)mf_artwork_resolve(g_client, batch[i].path, batch[i].side, true);
}

static void request(const char *source, int side) {
    pthread_mutex_lock(&g_mu);
    for (int i = 0; i < g_req_n; i++)
        if (g_req[i].side == side && !strcmp(g_req[i].path, source)) {
            pthread_mutex_unlock(&g_mu);
            return;
        }
    if (g_req_n == ART_REQ_MAX) {
        /* Keep the newest request; the oldest one is already superseded by a
         * fling and would just delay the visible row. */
        memmove(&g_req[0], &g_req[1], sizeof(g_req[0]) * (ART_REQ_MAX - 1));
        g_req_n--;
    }
    snprintf(g_req[g_req_n].path, sizeof(g_req[0].path), "%s", source);
    g_req[g_req_n].side = side;
    g_req_n++;
    pthread_mutex_unlock(&g_mu);
}

static int read_cached(const ArtCache *c, uint8_t **out_data,
                       lv_image_dsc_t *out_dsc) {
    if (!c || c->state != ART_READY || !c->path[0] || c->width <= 0 ||
        c->height <= 0)
        return -1;
    size_t want = (size_t)c->width * (size_t)c->height * 4;
    uint8_t *px = malloc(want);
    if (!px) return -1;
    int w = 0, h = 0;
    if (mf_artwork_read_file_bgra(c->path, px, want, &w, &h) != MF_OK) {
        free(px);
        return -1;
    }
    if (out_data) *out_data = px;
    if (out_dsc) {
        size_t stride = (size_t)w * 4u;
        out_dsc->header.magic = LV_IMAGE_HEADER_MAGIC;
        out_dsc->header.cf = LV_COLOR_FORMAT_ARGB8888;
        out_dsc->header.w = (uint32_t)w;
        out_dsc->header.h = (uint32_t)h;
        out_dsc->header.stride = (uint32_t)stride;
        out_dsc->data = px;
        out_dsc->data_size = (uint32_t)(stride * (size_t)h);
    }
    return 0;
}

int ui_art_load(const char *path, int max_side, uint8_t **out_data,
                    lv_image_dsc_t *out_dsc) {
    if (out_data) *out_data = NULL;
    if (out_dsc) memset(out_dsc, 0, sizeof(*out_dsc));
    if (!path || !path[0] || !g_client) return -1;
    int side = norm_side(max_side);
    char file[512] = "";
    int cw = 0, ch = 0;
    int state = ART_PENDING;

    pthread_mutex_lock(&g_mu);
    ArtCache *c = cache_find(path, side);
    if (!c) {
        c = cache_alloc();
        memset(c, 0, sizeof(*c));
        snprintf(c->source, sizeof(c->source), "%s", path);
        c->side = side;
        c->state = ART_PENDING;
        c->used = ++g_clock;
    }
    state = c->state;
    if (state == ART_READY) {
        snprintf(file, sizeof(file), "%s", c->path);
        cw = c->width;
        ch = c->height;
    }
    pthread_mutex_unlock(&g_mu);

    if (state == ART_MISSING) return -1;
    if (state == ART_READY) {
        ArtCache tmp;
        memset(&tmp, 0, sizeof(tmp));
        tmp.state = ART_READY;
        snprintf(tmp.path, sizeof(tmp.path), "%s", file);
        tmp.width = cw;
        tmp.height = ch;
        return read_cached(&tmp, out_data, out_dsc);
    }

    /* ART_PENDING: ask once (owner synchronously, thumbnail workers through
     * ui_art_pump) and wait for the matching ready/negative answer. */
    if (is_owner()) {
        MfError rc = mf_artwork_resolve(g_client, path, side, true);
        pthread_mutex_lock(&g_mu);
        c = cache_find(path, side);
        if (rc != MF_OK && c && c->state == ART_PENDING) {
            c->state = ART_MISSING;
            pthread_cond_broadcast(&g_cv);
        }
        pthread_mutex_unlock(&g_mu);
        return -1;
    }

    request(path, side);
    struct timespec deadline;
    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_sec += 3;
    pthread_mutex_lock(&g_mu);
    while ((c = cache_find(path, side)) && c->state == ART_PENDING) {
        if (pthread_cond_timedwait(&g_cv, &g_mu, &deadline) != 0) break;
    }
    if (c && c->state == ART_READY) {
        snprintf(file, sizeof(file), "%s", c->path);
        cw = c->width;
        ch = c->height;
    }
    pthread_mutex_unlock(&g_mu);
    if (!c || !file[0] || cw <= 0 || ch <= 0) return -1;

    ArtCache tmp;
    memset(&tmp, 0, sizeof(tmp));
    tmp.state = ART_READY;
    snprintf(tmp.path, sizeof(tmp.path), "%s", file);
    tmp.width = cw;
    tmp.height = ch;
    return read_cached(&tmp, out_data, out_dsc);
}

void ui_art_free(uint8_t *data) { free(data); }
