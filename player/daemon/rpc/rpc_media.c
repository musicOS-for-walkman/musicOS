/* core/rpc_media.c - library rows and artwork resolution for the control plane.
 *
 * Split out of rpc_methods.c (A10 line ceiling).  Both handlers exist to keep
 * the shell free of SQLite and image decoders: the daemon owns the database and
 * the artwork pipeline, a frontend gets plain rows and a raw RGBA file it can
 * upload as a texture.
 */
#define _GNU_SOURCE
#include "daemon/rpc/rpc_internal.h"
#include "daemon/audio/loudness.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "daemon/core/artwork.h"
#include "daemon/core/playback.h"
#include "daemon/media/media.h"
#include "daemon/library/library.h"
#include "shared/pathcfg.h"

static void fail(const char **code, const char **msg, const char *c,
                 const char *m) {
    if (code) *code = c;
    if (msg) *msg = m;
}

int rpc_m_library_list(RpcServer *srv, RpcClient *c, const JsonVal *params,
                          JsonWriter *out, const char **code,
                          const char **msg) {
    (void)c; (void)code; (void)msg;
    int off = (int)json_int_or(params ? json_get(params, "offset") : NULL, 0);
    int lim = (int)json_int_or(params ? json_get(params, "limit") : NULL, 128);
    int n = library_count();
    if (off < 0) off = 0;
    if (lim <= 0 || lim > 512) lim = 128;
    if (off > n) off = n;
    int scan_done = 0, scan_total = 0;
    library_scan_progress(&scan_done, &scan_total);
    json_obj_open(out, NULL);
    json_int(out, "total", n);
    json_int(out, "visible", library_visible_count());
    json_int(out, "scanning", library_scanning());
    json_int(out, "scan_done", scan_done);
    json_int(out, "scan_total", scan_total);
    json_int(out, "generation", (long long)library_generation());
    char inst[24];
    snprintf(inst, sizeof(inst), "%016llx",
             (unsigned long long)rpc_server_instance_id(srv));
    json_str(out, "daemon_instance", inst);
    json_int(out, "offset", off);
    json_arr_open(out, "rows");
    for (int i = off; i < n && i < off + lim; i++) {
        const LibraryTrack *t = library_get(i);
        if (!t) continue;
        json_obj_open(out, NULL);
        json_int(out, "id", t->id);
        json_str(out, "uid", t->uid);
        json_int(out, "index", i);
        json_str(out, "path", t->path);
        json_str(out, "cover", t->cover);
        json_str(out, "title", t->title);
        json_str(out, "album", t->album);
        json_str(out, "artist", t->artist);
        json_str(out, "album_artist", t->album_artist);
        json_str(out, "codec", t->codec);
        json_str(out, "format", t->format);
        json_int(out, "duration", t->duration);
        json_int(out, "sample_rate", t->sample_rate);
        json_int(out, "channels", t->channels);
        json_int(out, "bit_depth", t->bit_depth);
        json_int(out, "track_no", t->track_no);
        json_int(out, "disc_no", t->disc_no);
        json_int(out, "ignored", t->ignored);
        json_int(out, "artist_count", t->artist_count);
        json_arr_open(out, "artists");
        for (int k = 0; k < t->artist_count && k < MEDIA_MAX_ARTISTS; k++)
            json_str(out, NULL, t->artists[k]);
        json_arr_close(out);
        json_obj_close(out);
    }
    json_arr_close(out);
    json_obj_close(out);
    return 0;
}

/* Decode album art in the daemon and hand the frontend a raw RGBA file: the
 * shell then needs no libjpeg/FFmpeg at all (ADR-0098 D4 artwork.resolve). */
static unsigned fnv1a(const char *s) {
    unsigned h = 2166136261u;
    for (; s && *s; s++) {
        h ^= (unsigned char)*s;
        h *= 16777619u;
    }
    return h;
}

/* The cover source for a *track* path, in priority order: the library row's
 * cover (what the browser already renders), the container's embedded picture,
 * then the path itself when the caller passed an image.  The previous version
 * fed the audio path straight to the decoder, which can only sniff JPEG/PNG
 * and therefore failed for every real FLAC/MP3. */
static int resolve_cover_source(const char *path, char *out, size_t cap) {
    int idx = library_find_path(path);
    if (idx >= 0) {
        const LibraryTrack *t = library_get(idx);
        if (t && t->cover[0] && access(t->cover, R_OK) == 0) {
            snprintf(out, cap, "%s", t->cover);
            return 0;
        }
    }
    char tmp[512];
    if (media_export_cover(path, tmp, sizeof(tmp)) == 0) {
        snprintf(out, cap, "%s", tmp);
        return 0;
    }
    if (access(path, R_OK) == 0) {
        /* An image path (browser thumbnails, explicit cover file). */
        snprintf(out, cap, "%s", path);
        return 0;
    }
    return -1;
}

/* Embedded art is exported into a mkstemp file under /tmp; whatever happens
 * next, the daemon must not leave it behind. */
static void release_extracted(char *source, size_t cap) {
    if (strncmp(source, "/tmp/musicos-cover-", 19) == 0) unlink(source);
    if (cap) source[0] = 0;
}

/* Start a rescan (the settings/browser pages trigger this from the UI). */
int rpc_m_library_scan(RpcServer *srv, RpcClient *c, const JsonVal *params,
                       JsonWriter *out, const char **code,
                       const char **msg) {
    (void)srv; (void)c; (void)params; (void)code; (void)msg;
    int rc = library_rescan();
    int scan_done = 0, scan_total = 0;
    library_scan_progress(&scan_done, &scan_total);
    json_obj_open(out, NULL);
    json_bool(out, "started", rc == 0);
    json_int(out, "tracks", library_count());
    json_int(out, "visible", library_visible_count());
    json_int(out, "scanning", library_scanning());
    json_int(out, "scan_done", scan_done);
    json_int(out, "scan_total", scan_total);
    json_obj_close(out);
    return 0;
}

int rpc_m_library_rebuild(RpcServer *srv, RpcClient *c, const JsonVal *params,
                          JsonWriter *out, const char **code,
                          const char **msg) {
    (void)c; (void)params;
    if (library_scanning()) {
        fail(code, msg, "BUSY", "library scan in progress");
        return -1;
    }
    if (srv && srv->core) core_clear_track(srv->core);
    int rc = library_rebuild();
    if (rc < 0) {
        fail(code, msg, "IO_ERROR", "library rebuild failed");
        return -1;
    }
    if (srv)
        rpc_server_notify_dirty(srv, CORE_DIRTY_QUEUE | CORE_DIRTY_STATUS);
    int scan_done = 0, scan_total = 0;
    library_scan_progress(&scan_done, &scan_total);
    json_obj_open(out, NULL);
    json_bool(out, "started", rc == 1);
    json_int(out, "tracks", library_count());
    json_int(out, "visible", library_visible_count());
    json_int(out, "scanning", library_scanning());
    json_int(out, "scan_done", scan_done);
    json_int(out, "scan_total", scan_total);
    json_obj_close(out);
    return 0;
}

int rpc_m_library_scan_status(RpcServer *srv, RpcClient *c,
                              const JsonVal *params, JsonWriter *out,
                              const char **code, const char **msg) {
    (void)srv; (void)c; (void)params; (void)code; (void)msg;
    int scan_done = 0, scan_total = 0;
    library_scan_progress(&scan_done, &scan_total);
    json_obj_open(out, NULL);
    json_int(out, "scanning", library_scanning());
    json_int(out, "scan_done", scan_done);
    json_int(out, "scan_total", scan_total);
    json_int(out, "tracks", library_count());
    json_int(out, "visible", library_visible_count());
    json_obj_close(out);
    return 0;
}


/* ---- artwork cache (shared by the RPC handler and the prefetcher) ------- */

static void art_cache_path(const char *path, int side, char *out, size_t cap) {
    char dir[600];
    snprintf(dir, sizeof(dir), "%s/cache/art", music_config_dir());
    char mk[660];
    snprintf(mk, sizeof(mk), "%s", dir);
    for (char *p = mk + 1; *p; p++) {
        if (*p != '/') continue;
        *p = 0;
        mkdir(mk, 0755);
        *p = '/';
    }
    mkdir(dir, 0755);
    /* The source's identity belongs in the key: a file replaced at the same
     * path used to keep serving the old bitmap because only the path was
     * hashed (2026-12-03 review P2-14).  Prefer the cover file when the
     * library knows one, otherwise the track file itself. */
    struct stat st;
    memset(&st, 0, sizeof(st));
    const char *key_path = path;
    int idx = library_find_path(path);
    if (idx >= 0) {
        const LibraryTrack *t = library_get(idx);
        if (t && t->cover[0]) key_path = t->cover;
    }
    if (stat(key_path, &st) != 0 && key_path != path) stat(path, &st);
    snprintf(out, cap, "%s/%08x-%d-%llx-%llx.argb", dir, fnv1a(path), side,
             (unsigned long long)st.st_mtime, (unsigned long long)st.st_size);
}

static int art_cache_ready(const char *file, size_t want) {
    struct stat st;
    return stat(file, &st) == 0 && (size_t)st.st_size == want;
}

/* Decode + write the cache file.  Slow (0.3-0.7 s on the device), so callers
 * either accept the stall (explicit artwork.resolve) or run it on the
 * prefetch thread and wait for `artwork.ready`. */
static int art_cache_build(const char *path, int side) {
    char file[700];
    art_cache_path(path, side, file, sizeof(file));
    size_t want = (size_t)side * (size_t)side * 4;
    if (art_cache_ready(file, want)) return 0;
    char source[512] = "";
    if (resolve_cover_source(path, source, sizeof(source)) != 0) return -1;
    CoverImage img;
    int rc = cover_load_rgba(source, side, &img);
    release_extracted(source, sizeof(source));
    if (rc != 0) return -1;
    if (img.width != side || img.height != side) {
        cover_image_free(&img);
        return -1;
    }
    char tmp[720];
    snprintf(tmp, sizeof(tmp), "%s.tmp", file);
    FILE *f = fopen(tmp, "wb");
    if (!f) {
        cover_image_free(&img);
        return -1;
    }
    size_t wrote = fwrite(img.data, 1, want, f);
    if (fflush(f) != 0) wrote = 0;
    fclose(f);
    cover_image_free(&img);
    if (wrote != want || rename(tmp, file) != 0) {
        unlink(tmp);
        return -1;
    }
    return 0;
}

/* ---- artwork prefetch worker ------------------------------------------
 *
 * One resident worker with a bounded de-duplicating queue.  A detached thread
 * per request leaked on shutdown, a busy flag silently dropped concurrent
 * requests (switching tracks or a page of thumbnails), and a failed decode
 * published "ready" anyway, which made the shell retry forever.  This version:
 *   - queues {path, side}, so 80 px thumbnails and 448 px covers both work;
 *   - de-duplicates by (path, side) while queued or in flight;
 *   - caches failures (negative) so a coverless track is tried once;
 *   - joins cleanly from artwork_shutdown().
 */
#define ART_QUEUE_LEN 32
#define ART_FAILED_MAX 64

typedef struct {
    char path[512];
    int side;
} ArtJob;

static pthread_mutex_t g_art_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_art_cv = PTHREAD_COND_INITIALIZER;
static ArtJob g_art_q[ART_QUEUE_LEN];
static int g_art_qn;
static ArtJob g_art_inflight;
static int g_art_stop;
static pthread_t g_art_thread;
static int g_art_started;
static int g_art_quit;

static char g_art_failed[ART_FAILED_MAX][512];
static int g_art_failed_n;

static struct {
    char path[512];
    int side;
} g_art_ready[8];
static int g_art_ready_n;

static int art_failed_seen(const char *path) {
    for (int i = 0; i < g_art_failed_n; i++)
        if (!strcmp(g_art_failed[i], path)) return 1;
    return 0;
}

static void art_failed_add(const char *path) {
    if (g_art_failed_n >= ART_FAILED_MAX) {
        memmove(g_art_failed[0], g_art_failed[1],
                sizeof(g_art_failed[0]) * (ART_FAILED_MAX - 1));
        g_art_failed_n = ART_FAILED_MAX - 1;
    }
    snprintf(g_art_failed[g_art_failed_n++], sizeof(g_art_failed[0]), "%s",
             path);
}

static int art_queued_seen(const char *path, int side) {
    for (int i = 0; i < g_art_qn; i++)
        if (g_art_q[i].side == side && !strcmp(g_art_q[i].path, path)) return 1;
    if (g_art_qn > 0 && g_art_inflight.side == side &&
        !strcmp(g_art_inflight.path, path))
        return 1;
    return 0;
}

static void *art_worker(void *arg) {
    (void)arg;
    for (;;) {
        pthread_mutex_lock(&g_art_mu);
        while (g_art_qn == 0 && !g_art_quit) pthread_cond_wait(&g_art_cv, &g_art_mu);
        if (g_art_quit) {
            pthread_mutex_unlock(&g_art_mu);
            break;
        }
        g_art_inflight = g_art_q[0];
        memmove(g_art_q, g_art_q + 1, sizeof(g_art_q[0]) * (size_t)(g_art_qn - 1));
        g_art_qn--;
        pthread_mutex_unlock(&g_art_mu);

        int rc = art_cache_build(g_art_inflight.path, g_art_inflight.side);

        pthread_mutex_lock(&g_art_mu);
        if (rc == 0) {
            if (g_art_ready_n < 8) {
                snprintf(g_art_ready[g_art_ready_n].path,
                         sizeof(g_art_ready[0].path), "%s",
                         g_art_inflight.path);
                g_art_ready[g_art_ready_n].side = g_art_inflight.side;
                g_art_ready_n++;
            }
        } else {
            art_failed_add(g_art_inflight.path);
        }
        pthread_mutex_unlock(&g_art_mu);
    }
    return NULL;
}

static void art_worker_start(void) {
    if (g_art_started) return;
    g_art_started = 1;
    if (pthread_create(&g_art_thread, NULL, art_worker, NULL) != 0)
        g_art_started = 0;
}

/* 1 queued, 0 already queued/in flight, -1 known-missing, -2 queue full. */
static int art_enqueue(const char *path, int side) {
    pthread_mutex_lock(&g_art_mu);
    art_worker_start();
    if (!g_art_started) {
        pthread_mutex_unlock(&g_art_mu);
        return -2;
    }
    if (art_failed_seen(path)) {
        pthread_mutex_unlock(&g_art_mu);
        return -1;
    }
    if (art_queued_seen(path, side)) {
        pthread_mutex_unlock(&g_art_mu);
        return 0;
    }
    if (g_art_qn >= ART_QUEUE_LEN) {
        pthread_mutex_unlock(&g_art_mu);
        return -2;
    }
    snprintf(g_art_q[g_art_qn].path, sizeof(g_art_q[0].path), "%s", path);
    g_art_q[g_art_qn].side = side;
    g_art_qn++;
    pthread_cond_signal(&g_art_cv);
    pthread_mutex_unlock(&g_art_mu);
    return 1;
}

/* Drain one ready notice (daemon -> frontend event). */
int artwork_take_ready(char *out, size_t cap, int *side) {
    int got = 0;
    pthread_mutex_lock(&g_art_mu);
    if (g_art_ready_n > 0) {
        snprintf(out, cap, "%s", g_art_ready[0].path);
        if (side) *side = g_art_ready[0].side;
        memmove(g_art_ready, g_art_ready + 1,
                sizeof(g_art_ready[0]) * (size_t)(g_art_ready_n - 1));
        g_art_ready_n--;
        got = 1;
    }
    pthread_mutex_unlock(&g_art_mu);
    return got;
}

/* Called from daemon_stop(): no detached threads outlive the library. */
void artwork_shutdown(void) {
    if (!g_art_started) return;
    pthread_mutex_lock(&g_art_mu);
    g_art_quit = 1;
    pthread_cond_broadcast(&g_art_cv);
    pthread_mutex_unlock(&g_art_mu);
    pthread_join(g_art_thread, NULL);
    g_art_started = 0;
    pthread_mutex_lock(&g_art_mu);
    g_art_qn = 0;
    g_art_failed_n = 0;
    g_art_ready_n = 0;
    pthread_mutex_unlock(&g_art_mu);
}

/* The shell's cover loader sets this so it never waits for a decode. */
int rpc_m_artwork_resolve(RpcServer *srv, RpcClient *c,
                          const JsonVal *params, JsonWriter *out,
                          const char **code, const char **msg) {
    (void)srv; (void)c;
    char path[512];
    if (!json_str_to(params ? json_get(params, "path") : NULL, path,
                     sizeof(path)) || !path[0]) {
        fail(code, msg, "BAD_PARAMS", "path is required");
        return -1;
    }
    int side = (int)json_int_or(params ? json_get(params, "max_side") : NULL, 448);
    if (side < 32 || side > 1024) {
        fail(code, msg, "BAD_PARAMS", "max_side out of range");
        return -1;
    }
    const JsonVal *nw = params ? json_get(params, "nowait") : NULL;
    int nowait = nw && (nw->type == JSON_BOOL ? nw->bval : nw->num != 0);

    char file[700];
    art_cache_path(path, side, file, sizeof(file));
    size_t want = (size_t)side * (size_t)side * 4;
    int cached = art_cache_ready(file, want);

    if (!cached && nowait) {
        /* The frontend must not stall on a 0.3-0.7 s decode: build it in the
         * background and tell it when the file exists.  A negative cache hit
         * or a full queue must not answer "pending" forever (P2-14). */
        int q = art_enqueue(path, side);
        if (q == -1) {
            fail(code, msg, "NOT_FOUND", "no cover for this track");
            return -1;
        }
        if (q == -2) {
            fail(code, msg, "BUSY", "artwork queue is full");
            return -1;
        }
        json_obj_open(out, NULL);
        json_bool(out, "pending", 1);
        json_obj_close(out);
        return 0;
    }
    if (!cached && art_cache_build(path, side) != 0) {
        fail(code, msg, "NOT_FOUND", "no cover for this track");
        return -1;
    }

    json_obj_open(out, NULL);
    json_str(out, "path", file);
    json_int(out, "width", side);
    json_int(out, "height", side);
    json_int(out, "stride", side * 4);
    json_int(out, "bytes", (long long)want);
    /* cover_load_rgba() already returns B,G,R,A - LVGL's ARGB8888 order. */
    json_str(out, "format", "argb8888");
    json_int(out, "cached", cached);
    json_obj_close(out);
    return 0;
}

/* Loudness: the analyzer DB lives in the daemon (audio/loudness.c).  The
 * track-info page asks over RPC instead of linking the audio stack. */
int rpc_m_loudness_get(RpcServer *srv, RpcClient *c, const JsonVal *params,
                       JsonWriter *out, const char **code, const char **msg) {
    (void)srv; (void)c;
    char path[512];
    if (!json_str_to(params ? json_get(params, "path") : NULL, path,
                     sizeof(path))) {
        if (code) *code = "BAD_PARAMS";
        if (msg) *msg = "path is required";
        return -1;
    }
    double lufs = 0.0;
    int ok = loudness_lookup(path, &lufs) == 0;
    json_obj_open(out, NULL);
    json_bool(out, "analyzed", ok);
    json_num(out, "lufs", ok ? lufs : 0.0);
    json_obj_close(out);
    return 0;
}

int rpc_m_loudness_request(RpcServer *srv, RpcClient *c, const JsonVal *params,
                           JsonWriter *out, const char **code,
                           const char **msg) {
    (void)srv; (void)c;
    char path[512];
    if (!json_str_to(params ? json_get(params, "path") : NULL, path,
                     sizeof(path))) {
        if (code) *code = "BAD_PARAMS";
        if (msg) *msg = "path is required";
        return -1;
    }
    int rc = loudness_request(path);
    json_obj_open(out, NULL);
    json_bool(out, "queued", rc == 0);
    json_obj_close(out);
    return 0;
}

/* ---- m3u playlists (fix review P1-07) ---------------------------------- */
int rpc_m_playlist_list(RpcServer *srv, RpcClient *c, const JsonVal *params,
                        JsonWriter *out, const char **code,
                        const char **msg) {
    (void)srv; (void)c; (void)params; (void)code; (void)msg;
    int n = library_playlist_count();
    json_obj_open(out, NULL);
    json_int(out, "count", n);
    json_arr_open(out, "items");
    for (int i = 0; i < n; i++) {
        LibraryPlaylist p;
        if (library_playlist_get(i, &p) != 0) continue;
        json_obj_open(out, NULL);
        json_int(out, "id", p.id);
        json_str(out, "path", p.path);
        json_str(out, "name", p.name);
        json_int(out, "track_count", p.track_count);
        json_obj_close(out);
    }
    json_arr_close(out);
    json_obj_close(out);
    return 0;
}

int rpc_m_playlist_tracks(RpcServer *srv, RpcClient *c, const JsonVal *params,
                          JsonWriter *out, const char **code,
                          const char **msg) {
    (void)srv; (void)c;
    char path[512];
    if (!json_str_to(params ? json_get(params, "path") : NULL, path,
                     sizeof(path)) || !path[0]) {
        fail(code, msg, "BAD_PARAMS", "path is required");
        return -1;
    }
    static int ids[LIBRARY_MAX_TRACKS];
    int n = library_playlist_track_ids(path, ids, LIBRARY_MAX_TRACKS);
    if (n < 0) n = 0;
    json_obj_open(out, NULL);
    json_int(out, "count", n);
    json_arr_open(out, "ids");
    for (int i = 0; i < n; i++) json_int(out, NULL, ids[i]);
    json_arr_close(out);
    json_obj_close(out);
    return 0;
}

int rpc_m_playlist_refresh(RpcServer *srv, RpcClient *c,
                           const JsonVal *params, JsonWriter *out,
                           const char **code, const char **msg) {
    (void)srv; (void)c;
    char path[512];
    if (!json_str_to(params ? json_get(params, "path") : NULL, path,
                     sizeof(path)) || !path[0]) {
        fail(code, msg, "BAD_PARAMS", "path is required");
        return -1;
    }
    int rc = library_playlist_refresh(path);
    json_obj_open(out, NULL);
    json_bool(out, "ok", rc == 0);
    json_obj_close(out);
    return 0;
}
