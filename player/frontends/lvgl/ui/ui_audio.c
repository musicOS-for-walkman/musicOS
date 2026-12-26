/* ui_audio.c - the split shell's SHM tap reader (ADR-0100 Phase 3d). */
#include "frontends/lvgl/ui/ui_audio.h"

#include <stdio.h>
#include <string.h>

#include "musicos_frontend/mf_media_io.h"

static MfClient *g_mf;
static MfTapReader *g_tap;
static char g_path[256];
static uint64_t g_tap_cursor;
static uint32_t g_tap_clip_seq = UINT32_MAX;
static int g_tap_clip_latch;
static uint64_t g_scope_cursor;

void ui_audio_bind(MfClient *mf) {
    g_mf = mf;
    g_tap_cursor = 0;
    g_tap_clip_seq = UINT32_MAX;
    g_tap_clip_latch = 0;
    g_scope_cursor = 0;
}

static MfTapReader *ensure_tap(void) {
    if (!g_mf) return NULL;
    const MfHelloInfo *hello = mf_hello_info(g_mf);
    const char *path = hello ? hello->shm_tap_path : "";
    if (!path[0]) return NULL;
    if (!g_tap || strcmp(g_path, path)) {
        mf_tap_close(g_tap);
        g_tap = mf_tap_open(path);
        snprintf(g_path, sizeof(g_path), "%s", path);
        g_tap_cursor = 0;
        g_tap_clip_seq = UINT32_MAX;
        g_tap_clip_latch = 0;
    }
    return g_tap;
}

int ui_audio_tap_read(int16_t *interleaved, int frames, int *rate,
                      int *channels) {
    if (!interleaved || frames <= 0) return 0;
    MfTapReader *tap = ensure_tap();
    if (!tap) return 0;
    int n = mf_tap_read_stereo(tap, interleaved, frames);
    if (n > 0) {
        if (rate) *rate = 0;
        if (channels) *channels = 2;
    }
    return n;
}

int ui_audio_tap_meter(int *peak_out) {
    MfTapReader *tap = ensure_tap();
    if (!tap) {
        if (peak_out) *peak_out = 0;
        return -1;
    }
    bool clipped = false;
    int rc = mf_tap_read_meter(tap, &g_tap_cursor, &g_tap_clip_seq,
                               peak_out, &clipped);
    if (clipped) g_tap_clip_latch = 1;
    return rc;
}

int ui_audio_scope_meter(int *peak_out) {
    if (!g_mf) {
        if (peak_out) *peak_out = 0;
        return -1;
    }
    return mf_scope_read_meter(g_mf, &g_scope_cursor, peak_out);
}

int ui_audio_clip_take(void) {
    int c = g_tap_clip_latch;
    g_tap_clip_latch = 0;
    return c;
}
