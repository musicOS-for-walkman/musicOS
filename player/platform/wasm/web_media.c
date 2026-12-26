/* web_media.c - C side of the WASM async remote media loader.
 *
 * Bridges daemon playback/queue/scanner hooks to Module.musicosRemoteMedia
 * (implemented in remote_media.js).  All C callers run on the browser main
 * thread (Emscripten rAF tick), while the actual HTTP download runs via the
 * browser's asynchronous fetch() API so the UI never stalls.
 */
#include "web_media.h"

#include <emscripten.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static int g_ready_valid;
static int g_ready_ok;
static char g_ready_path[512];

int web_media_has_remote(void) {
    return EM_ASM_INT({
        return (Module.musicosRemoteMedia && Module.musicosRemoteMedia.active) ? 1 : 0;
    });
}

int web_media_ensure(const char *path) {
    if (!path || !*path) return 1;
    struct stat st;
    if (stat(path, &st) == 0 && st.st_size > 0) {
        EM_ASM({
            if (Module.musicosRemoteMedia && Module.musicosRemoteMedia.touch) {
                Module.musicosRemoteMedia.touch(UTF8ToString($0));
            }
        }, path);
        return 1;
    }
    return EM_ASM_INT({
        if (!Module.musicosRemoteMedia || !Module.musicosRemoteMedia.active) return 1;
        return Module.musicosRemoteMedia.ensure(UTF8ToString($0));
    }, path);
}

void web_media_prefetch(const char *path) {
    if (!path || !*path) return;
    EM_ASM({
        if (Module.musicosRemoteMedia && Module.musicosRemoteMedia.active) {
            Module.musicosRemoteMedia.prefetch(UTF8ToString($0));
        }
    }, path);
}

EMSCRIPTEN_KEEPALIVE void web_media_on_ready(const char *path, int ok) {
    if (!path || !*path) return;
    pthread_mutex_lock(&g_mu);
    snprintf(g_ready_path, sizeof(g_ready_path), "%s", path);
    g_ready_ok = ok ? 1 : 0;
    g_ready_valid = 1;
    pthread_mutex_unlock(&g_mu);
}

int web_media_take_ready(char *out_path, size_t cap, int *out_ok) {
    int had = 0;
    pthread_mutex_lock(&g_mu);
    if (g_ready_valid) {
        if (out_path && cap > 0)
            snprintf(out_path, cap, "%s", g_ready_path);
        if (out_ok) *out_ok = g_ready_ok;
        g_ready_valid = 0;
        g_ready_path[0] = 0;
        had = 1;
    }
    pthread_mutex_unlock(&g_mu);
    return had;
}

void web_media_cancel_wait(void) {
    pthread_mutex_lock(&g_mu);
    g_ready_valid = 0;
    g_ready_path[0] = 0;
    pthread_mutex_unlock(&g_mu);
    EM_ASM({
        if (Module.musicosRemoteMedia && Module.musicosRemoteMedia.cancelWait) {
            Module.musicosRemoteMedia.cancelWait();
        }
    });
}
