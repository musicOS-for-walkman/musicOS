/* frontend/src/mf_media_io.c - UI-framework-free data-plane helpers
 * (ADR-0100 D4).
 *
 * Two independent paths:
 *   - the artwork cache file reader is a stateless function safe on any
 *     worker thread;
 *   - the PCM tap maps MusicosTapShm read-only, while the external-input
 *     scope wraps the transitional JSON methods with a non-blocking cache on
 *     the client owner thread.
 */
#include "mf_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wire/tap_shm.h"

MfError mf_artwork_read_file_bgra(const char *cache_path, uint8_t *pixels,
                                  size_t cap, int *width, int *height) {
    if (!cache_path || !cache_path[0] || !pixels) return MF_ERR_INVALID_ARG;
    FILE *f = fopen(cache_path, "rb");
    if (!f) return MF_ERR_NOT_FOUND;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return MF_ERR_IO;
    }
    long size = ftell(f);
    if (size <= 0 || (size % 4) != 0) {
        fclose(f);
        return MF_ERR_PROTOCOL;
    }
    double side_d = sqrt((double)size / 4.0);
    int side = (int)(side_d + 0.5);
    if (side <= 0 || (long)side * side * 4 != size) {
        fclose(f);
        return MF_ERR_PROTOCOL;
    }
    if ((size_t)size > cap) {
        fclose(f);
        return MF_ERR_NOMEM;
    }
    if (fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return MF_ERR_IO;
    }
    size_t got = fread(pixels, 1, (size_t)size, f);
    fclose(f);
    if (got != (size_t)size) return MF_ERR_IO;
    if (width) *width = side;
    if (height) *height = side;
    return MF_OK;
}

MfError mf_artwork_resolve(MfClient *mf, const char *source_path, int max_side,
                           bool nowait) {
    if (!mf || !source_path || !source_path[0]) return MF_ERR_INVALID_ARG;
    if (max_side <= 0) max_side = 448;
    if (max_side < 32 || max_side > 1024) return MF_ERR_INVALID_ARG;
    char params[768];
    JsonWriter w;
    json_init(&w, params, sizeof(params));
    json_obj_open(&w, NULL);
    json_str(&w, "path", source_path);
    json_int(&w, "max_side", max_side);
    json_bool(&w, "nowait", nowait ? 1 : 0);
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (!doc) return MF_ERR_PROTOCOL;
    MfError rc = mf__enqueue_ex(mf, MF_REQ_ARTWORK, 0, NULL, "artwork.resolve",
                                doc, max_side, source_path, false);
    if (rc != MF_OK) mf__seterr(mf, rc, "artwork request rejected");
    return rc;
}

/* ---- local PCM tap ---------------------------------------------------- */

struct MfTapReader {
    TapReader *reader;
};

static void tap_shm_name(const char *path, char *out, size_t cap) {
    if (!path || !path[0]) {
        snprintf(out, cap, "%s", MUSICOS_TAP_NAME);
        return;
    }
    const char *prefix = "/dev/shm/";
    const char *name = path;
    if (!strncmp(path, prefix, strlen(prefix)))
        name = path + strlen(prefix) - 1;   /* keep the leading slash */
    if (name[0] != '/')
        snprintf(out, cap, "/%s", name);
    else
        snprintf(out, cap, "%s", name);
}

MfTapReader *mf_tap_open(const char *shm_path) {
    char name[256];
    tap_shm_name(shm_path, name, sizeof(name));
    TapReader *r = tap_reader_open(name);
    if (!r) return NULL;
    MfTapReader *mr = calloc(1, sizeof(*mr));
    if (!mr) {
        tap_reader_close(r);
        return NULL;
    }
    mr->reader = r;
    return mr;
}

int mf_tap_read_stereo(MfTapReader *reader, int16_t *interleaved, int frames) {
    if (!reader || !reader->reader || !interleaved || frames <= 0) return 0;
    return tap_reader_read(reader->reader, interleaved, frames, NULL, NULL);
}

int mf_tap_read_meter(MfTapReader *reader, uint64_t *cursor,
                      uint32_t *clip_seq, int *peak_out, bool *clipped_out) {
    if (peak_out) *peak_out = 0;
    if (clipped_out) *clipped_out = false;
    if (!reader || !reader->reader) return -1;
    int clip = 0;
    int rc = tap_reader_meter(reader->reader, cursor, clip_seq, peak_out, &clip);
    if (clipped_out) *clipped_out = clip != 0;
    return rc;
}

void mf_tap_close(MfTapReader *reader) {
    if (!reader) return;
    tap_reader_close(reader->reader);
    free(reader);
}

/* ---- external input scope (JSON wrapper, Phase 1b) -------------------- */

void mf__handle_scope_response(MfClient *mf, int source, const JsonVal *root,
                               const JsonVal *errv) {
    MfScopeCache *s = &mf->scope;
    s->pending = false;
    s->source = (MfScopeSource)source;
    s->next_ms = mf__now(mf) + 50;
    if (errv || !root || root->type != JSON_OBJ) return;
    s->rate = (int)json_int_or(json_get(root, "rate"), 0);
    s->channels = (int)json_int_or(json_get(root, "channels"), 2);
    const JsonVal *frames = json_get(root, "frames");
    if (!frames || frames->type != JSON_ARR) {
        s->frames = 0;
        s->read_off = 0;
        return;
    }
    int n = 0;
    for (const JsonVal *v = frames->child;
         v && n < MF_SCOPE_MAX_FRAMES * 2; v = v->next) {
        long long sample = json_int_or(v, 0);
        if (sample > 32767) sample = 32767;
        if (sample < -32768) sample = -32768;
        s->pcm[n++] = (int16_t)sample;
    }
    s->frames = n / 2;
    s->read_off = 0;
}

static MfScopeSource scope_pick(MfClient *mf) {
    const MfBtSinkView *sink = &mf->view.btsink;
    if (sink->present &&
        (sink->playing || !strcmp(sink->state, "streaming")))
        return MF_SCOPE_BT_SINK;
    if (mf->view.usbdac.present &&
        (!strcmp(mf->view.usbdac.state, "streaming") ||
         !strcmp(mf->view.usbdac.state, "ready")))
        return MF_SCOPE_USBDAC;
    return MF_SCOPE_BT_SINK;
}

int mf_scope_read_stereo(MfClient *mf, MfScopeSource source,
                         int16_t *interleaved, int frames) {
    if (!mf || !interleaved || frames <= 0) return 0;
    /* ARCH-04: prefer the daemon's external-input SHM ring over the JSON
     * btsink.scope/usbdac.scope window.  The ring carries whichever external
     * source is active; the caller's rate/channels still come from the view. */
    if (!mf->scope_reader && mf->hello.shm_scope_path[0])
        mf->scope_reader = mf_tap_open(mf->hello.shm_scope_path);
    if (mf->scope_reader) {
        int n = mf_tap_read_stereo(mf->scope_reader, interleaved, frames);
        if (n > 0) return n;
        return 0;
    }
    MfScopeCache *s = &mf->scope;
    uint32_t now = mf__now(mf);
    MfScopeSource chosen = source == MF_SCOPE_AUTO ? scope_pick(mf) : source;
    /* Never hand back PCM captured from a different source (BT sink vs USB
     * DAC): the two inputs have unrelated clocks and signals. */
    if (s->source != chosen) {
        s->frames = 0;
        s->read_off = 0;
        s->source = chosen;
    }
    if (s->pending &&
        (uint32_t)(now - s->pending_ms) >= MF_FETCH_REQ_TIMEOUT_MS) {
        s->pending = false;   /* lost scope response: allow a retry */
    }
    if (s->frames > s->read_off) {
        int avail = s->frames - s->read_off;
        int n = frames < avail ? frames : avail;
        memcpy(interleaved, &s->pcm[s->read_off * 2],
               (size_t)n * 2 * sizeof(int16_t));
        s->read_off += n;
        if (s->read_off >= s->frames) {
            s->frames = 0;
            s->read_off = 0;
        }
        return n;
    }
    if (s->pending || (int32_t)(now - s->next_ms) < 0) return 0;
    const char *method = chosen == MF_SCOPE_USBDAC ? "usbdac.scope"
                                                   : "btsink.scope";
    char params[64];
    snprintf(params, sizeof(params), "{\"frames\":512}");
    MfError rc = mf__enqueue_ex(mf, MF_REQ_SCOPE, 0, NULL, method, params,
                                (int)chosen, NULL, false);
    if (rc == MF_OK) {
        s->pending = true;
        s->pending_ms = now;
    } else {
        s->next_ms = now + 100;
    }
    return 0;
}

int mf_scope_read_meter(MfClient *mf, uint64_t *cursor, int *peak_out) {
    if (peak_out) *peak_out = 0;
    if (!mf) return -1;
    if (!mf->scope_reader && mf->hello.shm_scope_path[0])
        mf->scope_reader = mf_tap_open(mf->hello.shm_scope_path);
    if (!mf->scope_reader) return -1;
    return mf_tap_read_meter(mf->scope_reader, cursor, NULL, peak_out, NULL);
}

/* ---- loudness lookup cache (loudness.get) ------------------------------ */

enum {
    MF_LOUD_EMPTY = 0,
    MF_LOUD_PENDING = 1,
    MF_LOUD_ANALYZED = 2,
    MF_LOUD_MISSING = 3
};

static MfLoudnessEntry *loudness_find(MfClient *mf, const char *path) {
    for (int i = 0; i < MF_LOUDNESS_CACHE_MAX; i++) {
        MfLoudnessEntry *e = &mf->loudness[i];
        if (e->state != MF_LOUD_EMPTY && !strcmp(e->path, path)) {
            e->used = ++mf->loudness_clock;
            return e;
        }
    }
    return NULL;
}

static MfLoudnessEntry *loudness_alloc(MfClient *mf, const char *path) {
    MfLoudnessEntry *victim = NULL;
    for (int i = 0; i < MF_LOUDNESS_CACHE_MAX; i++) {
        MfLoudnessEntry *e = &mf->loudness[i];
        if (e->state == MF_LOUD_EMPTY) {
            victim = e;
            break;
        }
        if (e->state != MF_LOUD_PENDING &&
            (!victim || e->used < victim->used))
            victim = e;
    }
    if (!victim) {
        victim = &mf->loudness[0];
        for (int i = 1; i < MF_LOUDNESS_CACHE_MAX; i++)
            if (mf->loudness[i].used < victim->used) victim = &mf->loudness[i];
    }
    memset(victim, 0, sizeof(*victim));
    snprintf(victim->path, sizeof(victim->path), "%s", path);
    victim->used = ++mf->loudness_clock;
    return victim;
}

void mf__handle_loudness_response(MfClient *mf, const char *path,
                                  const JsonVal *root, const JsonVal *errv) {
    if (!mf || !path || !path[0]) return;
    MfLoudnessEntry *e = loudness_find(mf, path);
    if (!e) e = loudness_alloc(mf, path);
    e->updated_ms = mf__now(mf);
    if (errv || !root || root->type != JSON_OBJ) {
        e->state = MF_LOUD_MISSING;
        e->lufs = 0.0;
        return;
    }
    const JsonVal *av = json_get(root, "analyzed");
    bool analyzed = false;
    if (av) analyzed = av->type == JSON_BOOL ? av->bval != 0 : av->num != 0;
    if (analyzed) {
        e->state = MF_LOUD_ANALYZED;
        e->lufs = json_num_or(json_get(root, "lufs"), 0.0);
    } else {
        e->state = MF_LOUD_MISSING;
        e->lufs = 0.0;
    }
}

int mf_loudness_lookup(MfClient *mf, const char *path, double *lufs) {
    if (lufs) *lufs = 0.0;
    if (!mf || !path || !path[0]) return -1;
    uint32_t now = mf__now(mf);
    MfLoudnessEntry *e = loudness_find(mf, path);
    if (e) {
        if (e->state == MF_LOUD_ANALYZED) {
            if (lufs) *lufs = e->lufs;
            return 0;
        }
        if (e->state == MF_LOUD_PENDING &&
            (uint32_t)(now - e->updated_ms) < MF_FETCH_REQ_TIMEOUT_MS)
            return 1;
        if (e->state == MF_LOUD_MISSING &&
            (uint32_t)(now - e->updated_ms) < 1500u)
            return -1;
    }
    if (!mf->tp_open) return -1;
    char params[768];
    JsonWriter w;
    json_init(&w, params, sizeof(params));
    json_obj_open(&w, NULL);
    json_str(&w, "path", path);
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (!doc) return -1;
    MfError rc = mf__enqueue_ex(mf, MF_REQ_LOUDNESS, 0, NULL, "loudness.get",
                                doc, 0, path, false);
    if (rc != MF_OK) return -1;
    if (!e) e = loudness_alloc(mf, path);
    e->state = MF_LOUD_PENDING;
    e->updated_ms = now;
    return 1;
}
