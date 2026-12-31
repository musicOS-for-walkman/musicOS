/* rpc_art_cache.c - daemon-side decoded RGBA artwork cache with LRU eviction.
 *
 * The daemon decodes album art into raw ARGB8888 files under
 * <config>/cache/art so frontends need no image decoders (ADR-0098 D4).
 *
 * Both the RPC main thread (sync artwork.resolve) and the artwork prefetch
 * worker call into this module: snapshot lookups always go through
 * library_cover_of(), and cache eviction/trimming is serialised by g_trim_mu.
 */
#define _GNU_SOURCE
#include "daemon/rpc/rpc_internal.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "daemon/core/artwork.h"
#include "daemon/library/library.h"
#include "daemon/media/media.h"
#include "shared/log.h"
#include "shared/pathcfg.h"

/* Bound persistent disk usage on the small /opt3 state partition: 32 MiB holds
 * ~40 full-size 448 px covers or ~900 thumbnails while preventing a 50,000-
 * track library from filling /opt3. */
#define ART_CACHE_DISK_MAX_BYTES (32u * 1024u * 1024u)
#define ART_CACHE_TRIM_EVERY 8u

static pthread_mutex_t g_trim_mu = PTHREAD_MUTEX_INITIALIZER;
static unsigned g_write_seq;

static unsigned fnv1a(const char *s) {
    unsigned h = 2166136261u;
    for (; s && *s; s++) {
        h ^= (unsigned char)*s;
        h *= 16777619u;
    }
    return h;
}

static size_t cache_max_bytes(void) {
    const char *env = getenv("MUSICOS_ART_CACHE_MAX_BYTES");
    if (env && env[0]) {
        char *end = NULL;
        unsigned long long v = strtoull(env, &end, 10);
        if (end && *end == 0 && v > 0) return (size_t)v;
    }
    return ART_CACHE_DISK_MAX_BYTES;
}

static void cache_dir(char *out, size_t cap) {
    snprintf(out, cap, "%s/cache/art", music_config_dir());
}

static void ensure_dir(const char *dir) {
    char mk[660];
    snprintf(mk, sizeof(mk), "%s", dir);
    for (char *p = mk + 1; *p; p++) {
        if (*p != '/') continue;
        *p = 0;
        mkdir(mk, 0755);
        *p = '/';
    }
    mkdir(dir, 0755);
}

/* The cover source for a *track* path, in priority order: the library row's
 * cover (what the browser already renders), the container's embedded picture,
 * then the path itself when the caller passed an image. */
static int resolve_cover_source(const char *path, char *out, size_t cap) {
    char tmp[512];
    if (library_cover_of(path, tmp, sizeof(tmp)) && access(tmp, R_OK) == 0) {
        snprintf(out, cap, "%s", tmp);
        return 0;
    }
    if (media_export_cover(path, tmp, sizeof(tmp)) == 0) {
        snprintf(out, cap, "%s", tmp);
        return 0;
    }
    if (access(path, R_OK) == 0) {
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

void rpc_art_cache_path(const char *path, int side, char *out, size_t cap) {
    char dir[600];
    cache_dir(dir, sizeof(dir));
    ensure_dir(dir);
    /* Look up the sibling cover under snapshot_lock() so the prefetch worker
     * never races with clear_tracks()/strpool_free().  Hashing `key_path` also
     * lets every track sharing one cover.jpg share a single cached bitmap. */
    char cover_tmp[512];
    const char *key_path =
        library_cover_of(path, cover_tmp, sizeof(cover_tmp)) ? cover_tmp : path;
    struct stat st;
    memset(&st, 0, sizeof(st));
    if (stat(key_path, &st) != 0 && key_path != path) {
        key_path = path;
        (void)stat(path, &st);
    }
    snprintf(out, cap, "%s/%08x-%d-%llx-%llx.argb", dir, fnv1a(key_path), side,
             (unsigned long long)st.st_mtime, (unsigned long long)st.st_size);
}

int rpc_art_cache_ready(const char *file, size_t want) {
    struct stat st;
    if (stat(file, &st) != 0 || (size_t)st.st_size != want) return 0;
    /* Touch mtime on hit so eviction removes least-recently-used entries. */
    (void)utimensat(AT_FDCWD, file, NULL, 0);
    return 1;
}

typedef struct {
    char path[700];
    time_t mtime;
    long long size;
} ArtCacheFile;

static int cmp_cache_mtime(const void *a, const void *b) {
    const ArtCacheFile *x = (const ArtCacheFile *)a;
    const ArtCacheFile *y = (const ArtCacheFile *)b;
    if (x->mtime != y->mtime) return (x->mtime > y->mtime) - (x->mtime < y->mtime);
    return strcmp(x->path, y->path);
}

static void art_cache_trim_locked(const char *dir, const char *keep_file,
                                  size_t max_bytes) {
    DIR *d = opendir(dir);
    if (!d) return;
    ArtCacheFile *v = NULL;
    int n = 0, cap = 0;
    long long total = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        size_t nl = strlen(de->d_name);
        if (nl < 6 || strcmp(de->d_name + nl - 5, ".argb") != 0) continue;
        char full[700];
        int len = snprintf(full, sizeof(full), "%s/%s", dir, de->d_name);
        if (len < 0 || (size_t)len >= sizeof(full)) continue;
        struct stat st;
        if (stat(full, &st) != 0 || !S_ISREG(st.st_mode)) continue;
        if (n == cap) {
            int ncap = cap ? cap * 2 : 64;
            ArtCacheFile *nv = realloc(v, (size_t)ncap * sizeof(*nv));
            if (!nv) break;
            v = nv;
            cap = ncap;
        }
        snprintf(v[n].path, sizeof(v[n].path), "%s", full);
        v[n].mtime = st.st_mtime;
        v[n].size = (long long)st.st_size;
        total += v[n].size;
        n++;
    }
    closedir(d);
    if ((size_t)total > max_bytes && n > 0) {
        qsort(v, (size_t)n, sizeof(*v), cmp_cache_mtime);
        for (int i = 0; i < n && (size_t)total > max_bytes; i++) {
            if (keep_file && strcmp(v[i].path, keep_file) == 0) continue;
            if (unlink(v[i].path) == 0) total -= v[i].size;
        }
        LOG_D("art", "cache trimmed to %lld bytes\n", total);
    }
    free(v);
}

int rpc_art_cache_build(const char *path, int side) {
    char file[700];
    rpc_art_cache_path(path, side, file, sizeof(file));
    size_t want = (size_t)side * (size_t)side * 4;
    if (rpc_art_cache_ready(file, want)) return 0;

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

    pthread_mutex_lock(&g_trim_mu);
    unsigned seq = ++g_write_seq;
    pthread_mutex_unlock(&g_trim_mu);

    char tmp[732];
    snprintf(tmp, sizeof(tmp), "%s.%u.tmp", file, seq);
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

    size_t max_bytes = cache_max_bytes();
    if (seq == 1 || seq % ART_CACHE_TRIM_EVERY == 0 ||
        max_bytes < 1024u * 1024u) {
        char dir[600];
        cache_dir(dir, sizeof(dir));
        pthread_mutex_lock(&g_trim_mu);
        art_cache_trim_locked(dir, file, max_bytes);
        pthread_mutex_unlock(&g_trim_mu);
    }
    return 0;
}
