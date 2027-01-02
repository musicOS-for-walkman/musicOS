/* cover_thumbs.c - see cover_thumbs.h and ADR-0040. */
#define _GNU_SOURCE
#include "frontends/lvgl/ui/cover_thumbs.h"
#include "shared/log.h"
#include "frontends/lvgl/ui/ui_fonts.h"
#include "frontends/lvgl/ui/assets/note_icon.h"

#include "shared/fsutil.h"
#include "frontends/lvgl/ui/ui_art.h"
#include "shared/pathcfg.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <strings.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
#include <sys/resource.h>
#include <sys/syscall.h>
#endif

#define THUMB_CACHE_MAX 64
#define THUMB_QUEUE_MAX 64
/* Decoded 96x96 ARGB thumbs are 36 KiB each.  Keep the persistent cache
 * bounded; the memory cache above only holds what the visible rows pin. */
#define THUMB_DISK_MAX_BYTES (24 * 1024 * 1024)
#define THUMB_DISK_HEADER 40

enum {
    THUMB_EMPTY = 0,
    THUMB_LOADING,
    THUMB_READY,
    THUMB_FAILED,
};

typedef struct {
    char key[512];
    uint8_t *data;
    lv_image_dsc_t dsc;
    int pins;
    int state;
    unsigned age;
} ThumbEntry;

typedef struct {
    char key[512];
    char cover[512];
    char track[512];
} ThumbRequest;

static void key_for(const char *cover_path, const char *track_path,
                    char *key, size_t cap);
static int disk_open_dir(void);

static struct {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    pthread_t thread;
    int started;
    int stop;
    ThumbEntry entries[THUMB_CACHE_MAX];
    ThumbRequest queue[THUMB_QUEUE_MAX];
    int qhead;
    int qtail;
    int qcount;
    unsigned version;
    unsigned age;
    char disk_dir[512];
    int disk_ready;
    unsigned disk_writes;
} g;

static pthread_once_t g_once = PTHREAD_ONCE_INIT;

static void *thumb_worker(void *arg);

static void thumbs_start(void) {
    pthread_mutex_init(&g.mu, NULL);
    pthread_cond_init(&g.cv, NULL);
    (void)disk_open_dir();
    if (pthread_create(&g.thread, NULL, thumb_worker, NULL) == 0) {
        g.started = 1;
        LOG_I("cover", "thumbnail worker started\n");
    } else {
        LOG_W("cover", "cannot start thumbnail worker\n");
    }
}

int cover_thumbs_init(void) {
    pthread_once(&g_once, thumbs_start);
    return g.started ? 0 : -1;
}

static ThumbEntry *entry_find(const char *key) {
    for (int i = 0; i < THUMB_CACHE_MAX; i++)
        if (g.entries[i].key[0] && !strcmp(g.entries[i].key, key))
            return &g.entries[i];
    return NULL;
}

/* Free/clear one entry; caller holds g.mu.  Never called for a pinned entry. */
static void entry_release(ThumbEntry *e) {
    if (e->data) ui_art_free(e->data);
    memset(e, 0, sizeof(*e));
}

/* Find a cache slot: an unused one first, else the least-recently-used entry
 * that no visible row pins.  Returns NULL when every slot is pinned. */
static ThumbEntry *entry_alloc(const char *key) {
    ThumbEntry *best = NULL;
    for (int i = 0; i < THUMB_CACHE_MAX; i++) {
        ThumbEntry *e = &g.entries[i];
        if (!e->key[0]) {
            best = e;
            break;
        }
        if (e->pins == 0 && (!best || e->age < best->age)) best = e;
    }
    if (!best) return NULL;
    entry_release(best);
    snprintf(best->key, sizeof(best->key), "%s", key);
    best->state = THUMB_EMPTY;
    best->age = ++g.age;
    return best;
}

static int request_push(const char *key, const char *cover, const char *track) {
    if (g.qcount >= THUMB_QUEUE_MAX) return 0;
    ThumbRequest *r = &g.queue[g.qtail];
    snprintf(r->key, sizeof(r->key), "%s", key);
    snprintf(r->cover, sizeof(r->cover), "%s", cover ? cover : "");
    snprintf(r->track, sizeof(r->track), "%s", track ? track : "");
    g.qtail = (g.qtail + 1) % THUMB_QUEUE_MAX;
    g.qcount++;
    pthread_cond_signal(&g.cv);
    return 1;
}

static int art_from_track(const char *track, uint8_t **data,
                          lv_image_dsc_t *dsc) {
    if (!track || !track[0]) return -1;
    /* The daemon resolves the track's embedded art; no temp file is written. */
    return ui_art_load(track, COVER_THUMB_SIZE, data, dsc);
}

static int is_audio_name(const char *n) {
    const char *dot = strrchr(n, '.');
    if (!dot) return 0;
    static const char *exts[] = { ".flac", ".mp3", ".m4a", ".wav", ".aac",
                                  ".alac", ".ogg", ".opus", ".dsf", ".dff" };
    for (size_t i = 0; i < sizeof exts / sizeof exts[0]; i++)
        if (!strcasecmp(dot, exts[i])) return 1;
    return 0;
}

/* The first track of an album is not always the one carrying the art (intros,
 * bonus tracks).  If its extraction failed, try a few siblings in the same
 * directory before marking the album as coverless. */
static int art_from_sibling(const char *track, uint8_t **data,
                            lv_image_dsc_t *dsc) {
    char dir[512];
    snprintf(dir, sizeof dir, "%s", track);
    char *slash = strrchr(dir, '/');
    if (!slash) return -1;
    *slash = 0;

    DIR *d = opendir(dir);
    if (!d) return -1;
    int tried = 0, rc = -1;
    struct dirent *de;
    while (rc != 0 && tried < 12 && (de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        char path[768];
        snprintf(path, sizeof path, "%s/%s", dir, de->d_name);
        if (!strcmp(path, track)) continue;
        if (!is_audio_name(de->d_name)) continue;
        tried++;
        rc = art_from_track(path, data, dsc);
    }
    closedir(d);
    return rc;
}

/* ------------------------------------------------------------------ */
/* persistent decoded-thumbnail cache                                  */
/* ------------------------------------------------------------------ */

/* The cache stores the post-decode 96x96 ARGB image, not the JPEG and not the
 * embedded stream.  That skips both libjpeg and (for embedded art) the
 * ffmpeg extraction on the next launch.  Files live under /opt3/musicOS/data, are
 * keyed by the same album group as the memory cache, and are invalidated by
 * the source file's mtime+size. */
static uint32_t disk_hash(const char *key) {
    uint32_t h = 2166136261u;
    for (const unsigned char *p = (const unsigned char *)key; *p; p++)
        h = (h ^ *p) * 16777619u;
    return h;
}

static uint32_t disk_sig(const char *cover_path, const char *track_path) {
    struct stat st;
    const char *path = (cover_path && cover_path[0]) ? cover_path : track_path;
    if (!path || stat(path, &st) != 0) return 0;
    return (uint32_t)st.st_mtime ^ ((uint32_t)st.st_size * 2654435761u);
}

static int disk_open_dir(void) {
    if (g.disk_ready) return 0;
    snprintf(g.disk_dir, sizeof(g.disk_dir), "%s/cover-cache", music_config_dir());
    if (mkdir(g.disk_dir, 0755) != 0 && errno != EEXIST) {
        g.disk_dir[0] = 0;
        return -1;
    }
    g.disk_ready = 1;
    return 0;
}

static void disk_path_for(const char *key, char *out, size_t cap) {
    snprintf(out, cap, "%s/%08x.bin", g.disk_dir, disk_hash(key));
}

static int disk_load(const char *key, const char *cover, const char *track,
                     uint8_t **out_data, lv_image_dsc_t *out_dsc) {
    if (!g.disk_ready || !key || !key[0]) return -1;
    char path[600];
    disk_path_for(key, path, sizeof(path));
    FILE *f = fopen(path, "rbe");
    if (!f) return -1;

    uint8_t hdr[THUMB_DISK_HEADER];
    /* MTC2: the PNG decoder/color-order change invalidates thumbnails
     * written by the JPEG-only build. */
    if (fread(hdr, 1, sizeof(hdr), f) != sizeof(hdr) ||
        memcmp(hdr, "MTC2", 4) != 0) {
        fclose(f);
        return -1;
    }
    uint32_t key_len, sig, w, h, stride, size;
    memcpy(&key_len, hdr + 4, 4);
    memcpy(&sig, hdr + 8, 4);
    memcpy(&w, hdr + 12, 4);
    memcpy(&h, hdr + 16, 4);
    memcpy(&stride, hdr + 20, 4);
    memcpy(&size, hdr + 24, 4);
    if (key_len == 0 || key_len > 500 || w == 0 || h == 0 ||
        w > 256 || h > 256 || stride < w * 4 || size != stride * h ||
        size > 256 * 256 * 4) {
        fclose(f);
        return -1;
    }
    char stored_key[512];
    if (fread(stored_key, 1, key_len, f) != key_len) {
        fclose(f);
        return -1;
    }
    stored_key[key_len] = 0;
    if (strcmp(stored_key, key) != 0 || sig != disk_sig(cover, track)) {
        fclose(f);
        return -1;
    }
    uint8_t *data = malloc(size);
    if (!data || fread(data, 1, size, f) != size) {
        free(data);
        fclose(f);
        return -1;
    }
    fclose(f);
    memset(out_dsc, 0, sizeof(*out_dsc));
    out_dsc->header.magic = LV_IMAGE_HEADER_MAGIC;
    out_dsc->header.cf = LV_COLOR_FORMAT_ARGB8888;
    out_dsc->header.w = (uint16_t)w;
    out_dsc->header.h = (uint16_t)h;
    out_dsc->header.stride = (uint16_t)stride;
    out_dsc->data_size = size;
    out_dsc->data = data;
    *out_data = data;
    return 0;
}

struct disk_file {
    char path[600];
    time_t mtime;
    long size;
};

static int cmp_disk_mtime(const void *a, const void *b) {
    const struct disk_file *x = a, *y = b;
    return (x->mtime > y->mtime) - (x->mtime < y->mtime);
}

static void disk_trim(void) {
    if (!g.disk_ready) return;
    DIR *d = opendir(g.disk_dir);
    if (!d) return;
    struct disk_file *v = NULL;
    int n = 0, cap = 0;
    long total = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        size_t nl = strlen(de->d_name);
        if (nl < 5 || strcmp(de->d_name + nl - 4, ".bin") != 0) continue;
        char path[600];
        snprintf(path, sizeof(path), "%s/%s", g.disk_dir, de->d_name);
        struct stat st;
        if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) continue;
        if (n == cap) {
            cap = cap ? cap * 2 : 64;
            struct disk_file *nv = realloc(v, (size_t)cap * sizeof(*v));
            if (!nv) break;
            v = nv;
        }
        snprintf(v[n].path, sizeof(v[n].path), "%s", path);
        v[n].mtime = st.st_mtime;
        v[n].size = (long)st.st_size;
        total += (long)st.st_size;
        n++;
    }
    closedir(d);
    if (total > THUMB_DISK_MAX_BYTES && n > 0) {
        qsort(v, (size_t)n, sizeof(*v), cmp_disk_mtime);
        for (int i = 0; i < n && total > THUMB_DISK_MAX_BYTES; i++) {
            if (unlink(v[i].path) == 0) total -= v[i].size;
        }
        LOG_D("cover", "disk cache trimmed to %ld bytes\n", total);
    }
    free(v);
}

static void disk_save(const char *key, const char *cover, const char *track,
                      const lv_image_dsc_t *dsc) {
    if (!g.disk_ready || !key || !dsc || !dsc->data || dsc->data_size == 0)
        return;
    if (strlen(key) > 500) return;
    char path[600];
    disk_path_for(key, path, sizeof(path));
    uint8_t hdr[THUMB_DISK_HEADER];
    memset(hdr, 0, sizeof(hdr));
    memcpy(hdr, "MTC2", 4);
    uint32_t key_len = (uint32_t)strlen(key);
    uint32_t sig = disk_sig(cover, track);
    uint32_t w = dsc->header.w, h = dsc->header.h;
    uint32_t stride = dsc->header.stride, size = dsc->data_size;
    if (w == 0 || h == 0 || stride < w * 4 || size != stride * h) return;
    memcpy(hdr + 4, &key_len, 4);
    memcpy(hdr + 8, &sig, 4);
    memcpy(hdr + 12, &w, 4);
    memcpy(hdr + 16, &h, 4);
    memcpy(hdr + 20, &stride, 4);
    memcpy(hdr + 24, &size, 4);
    size_t total = sizeof(hdr) + key_len + size;
    uint8_t *blob = malloc(total);
    if (!blob) return;
    memcpy(blob, hdr, sizeof(hdr));
    memcpy(blob + sizeof(hdr), key, key_len);
    memcpy(blob + sizeof(hdr) + key_len, dsc->data, size);
    int ok = fsutil_write_atomic(path, blob, total) == 0;
    free(blob);
    if (!ok) return;
    if ((++g.disk_writes % 32u) == 0)
        disk_trim();
}

static void *thumb_worker(void *arg) {
    (void)arg;
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
    /* Decode below the audio/UI threads; a missing cover must never compete
     * with the PCM writer for CPU. */
    setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 10);
#endif
    for (;;) {
        ThumbRequest req;
        pthread_mutex_lock(&g.mu);
        while (!g.stop && g.qcount == 0)
            pthread_cond_wait(&g.cv, &g.mu);
        if (g.stop) {
            pthread_mutex_unlock(&g.mu);
            break;
        }
        req = g.queue[g.qhead];
        g.qhead = (g.qhead + 1) % THUMB_QUEUE_MAX;
        g.qcount--;
        /* A fast fling can queue covers that scrolled off before the worker
         * reached them.  Skip work nobody is waiting for any more. */
        ThumbEntry *want = entry_find(req.key);
        int needed = want && want->pins > 0 && want->state == THUMB_LOADING;
        if (getenv("COVER_DEBUG"))
            LOG_D("cover", "req %s pins=%d state=%d needed=%d\n",
                    req.key + (strlen(req.key) > 48 ? strlen(req.key) - 48 : 0),
                    want ? want->pins : -1, want ? want->state : -1, needed);
        if (!needed && want && want->pins == 0) {
            want->state = THUMB_EMPTY;
            /* A dropped request must wake the page so it can re-request; the
             * scene polls this counter to invalidate stale row textures. */
            __atomic_add_fetch(&g.version, 1, __ATOMIC_RELEASE);
        }
        pthread_mutex_unlock(&g.mu);
        if (!needed) continue;

        uint8_t *data = NULL;
        lv_image_dsc_t dsc;
        memset(&dsc, 0, sizeof(dsc));
        int rc = disk_load(req.key, req.cover, req.track, &data, &dsc);
        int from_disk = rc == 0;
        if (rc != 0) {
            if (req.cover[0])
                rc = ui_art_load(req.cover, COVER_THUMB_SIZE, &data, &dsc);
            if (rc != 0 && req.track[0]) {
                rc = ui_art_load(req.track, COVER_THUMB_SIZE, &data, &dsc);
            }
            if (rc == 0 && data) disk_save(req.key, req.cover, req.track, &dsc);
        }
        if (getenv("COVER_DEBUG"))
            LOG_D("cover", "source=%s rc=%d key=%.60s\n",
                    from_disk ? "disk" : "jpeg", rc,
                    req.key + (strlen(req.key) > 60 ? strlen(req.key) - 60 : 0));

        if (getenv("COVER_DEBUG"))
            LOG_D("cover", "done rc=%d key=%.60s\n", rc,
                    req.key + (strlen(req.key) > 60 ? strlen(req.key) - 60 : 0));
        pthread_mutex_lock(&g.mu);
        ThumbEntry *e = entry_find(req.key);
        if (e) {
            if (rc == 0) {
                if (e->data) ui_art_free(e->data);
                e->data = data;
                e->dsc = dsc;
                e->state = THUMB_READY;
            } else {
                e->state = THUMB_FAILED;
            }
            e->age = ++g.age;
            __atomic_add_fetch(&g.version, 1, __ATOMIC_RELEASE);
        } else if (rc == 0) {
            ui_art_free(data);
        }
        pthread_mutex_unlock(&g.mu);
    }
    return NULL;
}

void cover_thumbs_shutdown(void) {
    cover_thumbs_init();
    pthread_mutex_lock(&g.mu);
    if (g.started) {
        g.stop = 1;
        pthread_cond_signal(&g.cv);
        pthread_mutex_unlock(&g.mu);
        pthread_join(g.thread, NULL);
        pthread_mutex_lock(&g.mu);
        g.started = 0;
    }
    for (int i = 0; i < THUMB_CACHE_MAX; i++) entry_release(&g.entries[i]);
    g.qhead = g.qtail = g.qcount = 0;
    pthread_mutex_unlock(&g.mu);
}

static int acquire_impl(const char *key, const char *cover_path,
                        const char *track_path, const lv_image_dsc_t **dsc) {
    if (dsc) *dsc = NULL;
    cover_thumbs_init();
    if (!key || !key[0]) return -1;

    pthread_mutex_lock(&g.mu);
    ThumbEntry *e = entry_find(key);
    if (!e) {
        e = entry_alloc(key);
        if (e) {
            e->state = THUMB_LOADING;
            if (!g.started || !request_push(key, cover_path, track_path))
                e->state = THUMB_EMPTY;
        }
    } else {
        /* A failed attempt may have used a copy without art; a row that does
         * know a sibling cover gets one more chance. */
        if (e->state == THUMB_FAILED && cover_path && cover_path[0])
            e->state = THUMB_EMPTY;
        if (e->state == THUMB_EMPTY && g.started &&
            request_push(key, cover_path, track_path))
            e->state = THUMB_LOADING;
    }
    if (!e) {
        pthread_mutex_unlock(&g.mu);
        return -1;
    }
    e->pins++;
    e->age = ++g.age;
    int handle = (int)(e - g.entries);
    if (e->state == THUMB_READY && dsc) *dsc = &e->dsc;
    pthread_mutex_unlock(&g.mu);
    return handle;
}

int cover_thumbs_acquire(const char *cover_path, const char *track_path,
                         const lv_image_dsc_t **dsc) {
    char key[512];
    key_for(cover_path, track_path, key, sizeof key);
    return acquire_impl(key, cover_path, track_path, dsc);
}

int cover_thumbs_acquire_key(const char *key, const char *cover_path,
                             const char *track_path,
                             const lv_image_dsc_t **dsc) {
    if (!key || !key[0]) return cover_thumbs_acquire(cover_path, track_path, dsc);
    return acquire_impl(key, cover_path, track_path, dsc);
}

const lv_image_dsc_t *cover_thumbs_dsc(int handle) {
    if (handle < 0 || handle >= THUMB_CACHE_MAX) return NULL;
    pthread_mutex_lock(&g.mu);
    ThumbEntry *e = &g.entries[handle];
    const lv_image_dsc_t *dsc = e->state == THUMB_READY ? &e->dsc : NULL;
    pthread_mutex_unlock(&g.mu);
    return dsc;
}

void cover_thumbs_ensure(int handle, const char *cover_path,
                         const char *track_path) {
    if (handle < 0 || handle >= THUMB_CACHE_MAX) return;
    pthread_mutex_lock(&g.mu);
    ThumbEntry *e = &g.entries[handle];
    if (e->key[0] && e->state == THUMB_EMPTY && g.started &&
        request_push(e->key, cover_path, track_path))
        e->state = THUMB_LOADING;
    pthread_mutex_unlock(&g.mu);
}

void cover_thumbs_release(int handle) {
    if (handle < 0 || handle >= THUMB_CACHE_MAX) return;
    pthread_mutex_lock(&g.mu);
    if (g.entries[handle].pins > 0) g.entries[handle].pins--;
    pthread_mutex_unlock(&g.mu);
}

unsigned cover_thumbs_version(void) {
    return __atomic_load_n(&g.version, __ATOMIC_ACQUIRE);
}

int cover_thumbs_pending(void) {
    cover_thumbs_init();
    int n = 0;
    pthread_mutex_lock(&g.mu);
    n = g.qcount;
    for (int i = 0; i < THUMB_CACHE_MAX; i++)
        if (g.entries[i].key[0] && g.entries[i].state == THUMB_LOADING) n++;
    pthread_mutex_unlock(&g.mu);
    return n;
}

void cover_thumb_create(CoverThumb *t, lv_obj_t *parent, int x, int y, int size) {
    if (!t || !parent) return;
    if (size <= 0) size = COVER_THUMB_SIZE;
    memset(t, 0, sizeof(*t));

    lv_obj_t *frame = ui_obj_new(parent, x, y, size, size);
    lv_obj_remove_flag(frame, LV_OBJ_FLAG_CLICKABLE);   /* the row takes it */
    lv_obj_set_style_bg_color(frame, C_ART_BG, 0);
    lv_obj_set_style_bg_opa(frame, LV_OPA_COVER, 0);
    /* Song-list art is full-bleed with square corners; smaller is rounded. */
    lv_obj_set_style_radius(frame, size >= 80 ? 0 : 4, 0);
    lv_obj_set_style_clip_corner(frame, true, 0);
    t->frame = frame;

    /* Same A8 note bitmap as the now-playing empty cover, not a font glyph:
     * the symbol font is easy to lose in a custom build and the grey tile then
     * looks like a failed image rather than an empty state.  40 px matches the
     * 80 px asset at the 84 px row height and the main cover's 40/84 ratio. */
    t->ph = lv_image_create(frame);
    lv_image_set_src(t->ph, ui_scale() >= 2 ? &note_icon_80 : &note_icon_40);
    lv_obj_set_style_image_recolor(t->ph, C_ART_INK, 0);
    lv_obj_set_style_image_recolor_opa(t->ph, LV_OPA_COVER, 0);
    lv_obj_set_size(t->ph, 40, 40);
    lv_obj_center(t->ph);

    t->img = lv_image_create(frame);
    lv_obj_set_pos(t->img, 0, 0);
    lv_obj_set_size(t->img, size, size);
    lv_image_set_inner_align(t->img, LV_IMAGE_ALIGN_COVER);
    ui_set_hidden(t->img, 1);
}

/* Set the image or the grey note; caller must hold a pin on `dsc` when non-NULL. */
static void thumb_show(const CoverThumb *t, const lv_image_dsc_t *dsc) {
    if (!t || !t->img || !t->ph) return;
    if (dsc) {
        lv_image_set_src(t->img, dsc);
        ui_set_hidden(t->img, 0);
        ui_set_hidden(t->ph, 1);
    } else {
        lv_image_set_src(t->img, NULL);
        ui_set_hidden(t->img, 1);
        ui_set_hidden(t->ph, 0);
    }
}

static void thumb_unpin(CoverThumb *t) {
    if (!t || !t->pinned) return;
    pthread_mutex_lock(&g.mu);
    ThumbEntry *e = entry_find(t->key);
    if (e && e->pins > 0) e->pins--;
    pthread_mutex_unlock(&g.mu);
    t->pinned = 0;
    t->key[0] = 0;
}

static void key_for(const char *cover_path, const char *track_path,
                    char *key, size_t cap) {
    key[0] = 0;
    if (cover_path && cover_path[0]) {
        snprintf(key, cap, "%s", cover_path);
        return;
    }
    if (!track_path || !track_path[0]) return;
    /* No album identity was supplied: key by the track itself.  Keying by
     * directory would make every album in a flat Music directory (different
     * albums, no cover.jpg) share whichever cover the worker decoded first. */
    snprintf(key, cap, "%s", track_path);
}

static void key_for_group(const char *group, const char *cover_path,
                          const char *track_path, char *key, size_t cap) {
    key[0] = 0;
    if (cover_path && cover_path[0]) { snprintf(key, cap, "%s", cover_path); return; }
    if (group && group[0]) { snprintf(key, cap, "%s", group); return; }
    key_for(cover_path, track_path, key, cap);
}

static void cover_thumb_set_key(CoverThumb *t, const char *key,
                                const char *cover_path, const char *track_path) {
    if (!t || !t->img || !t->ph) return;
    cover_thumbs_init();

    /* Scrolling mostly rebinds the same row to the same track.  Re-check the
     * entry so a request dropped while the queue was full can be retried. */
    if (key[0] && t->pinned && !strcmp(t->key, key)) {
        const lv_image_dsc_t *dsc = NULL;
        pthread_mutex_lock(&g.mu);
        ThumbEntry *e = entry_find(key);
        if (e) {
            if (e->state == THUMB_EMPTY && g.started &&
                request_push(key, cover_path, track_path))
                e->state = THUMB_LOADING;
            if (e->state == THUMB_READY) dsc = &e->dsc;
        }
        pthread_mutex_unlock(&g.mu);
        if (!e) {
            t->pinned = 0;
            t->key[0] = 0;
        } else {
            thumb_show(t, dsc);
            return;
        }
    }

    thumb_show(t, NULL);
    thumb_unpin(t);
    if (!key[0]) return;

    const lv_image_dsc_t *dsc = NULL;
    pthread_mutex_lock(&g.mu);
    ThumbEntry *e = entry_find(key);
    if (!e) e = entry_alloc(key);
    if (e) {
        e->pins++;
        e->age = ++g.age;
        snprintf(t->key, sizeof(t->key), "%s", key);
        t->pinned = 1;
        if (e->state == THUMB_EMPTY && g.started &&
            request_push(key, cover_path, track_path))
            e->state = THUMB_LOADING;
        if (e->state == THUMB_READY) dsc = &e->dsc;
    }
    pthread_mutex_unlock(&g.mu);
    thumb_show(t, dsc);
}

void cover_thumb_set_track(CoverThumb *t, const char *cover_path,
                           const char *track_path) {
    char key[512];
    key_for(cover_path, track_path, key, sizeof(key));
    cover_thumb_set_key(t, key, cover_path, track_path);
}

void cover_thumb_album_key(char *dst, size_t cap, const char *a, const char *b) {
    if (!dst || cap == 0) return;
    size_t o = 0;
    const char *parts[2] = { a, b };
    for (int p = 0; p < 2 && o + 2 < cap; p++) {
        int space = 0;
        if (p) dst[o++] = '\x01';
        for (const char *q = parts[p]; q && *q && o + 1 < cap; q++) {
            unsigned char c = (unsigned char)*q;
            if (c == ' ' || c == '\t') {
                space |= o && dst[o - 1] != ' ' && dst[o - 1] != '\x01';
                continue;
            }
            if (space && o + 1 < cap) { dst[o++] = ' '; space = 0; }
            dst[o++] = (char)(c >= 'A' && c <= 'Z' ? c + 32 : c);
        }
    }
    dst[o] = 0;
}

void cover_thumb_set_track_group(CoverThumb *t, const char *group,
                                 const char *cover_path,
                                 const char *track_path) {
    char key[512];
    key_for_group(group, cover_path, track_path, key, sizeof(key));
    cover_thumb_set_key(t, key, cover_path, track_path);
}

void cover_thumb_clear(CoverThumb *t) {
    if (!t) return;
    thumb_show(t, NULL);
    if (t->pinned) {
        cover_thumbs_init();
        thumb_unpin(t);
    }
}

void cover_thumb_show(CoverThumb *t, int show) {
    if (!t || !t->frame) return;
    ui_set_hidden(t->frame, !show);
    if (!show) cover_thumb_clear(t);
}
