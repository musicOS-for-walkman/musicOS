/* out_web.c - WebAudio output backend for the wasm experience build.
 *
 * Replaces audio/out_sdl.c on the browser target.  SDL's emscripten audio
 * backend only works on the main thread (it owns the AudioContext), while the
 * engine opens the device from its writer thread, so this backend keeps its
 * own shared-memory ring and lets an AudioWorklet on the audio rendering
 * thread consume it:
 *
 *   writer thread (wasm)            AudioWorklet (audio thread)
 *   write() -> ring[cap*ch]  <---   Atomics loads/stores, no copy, no locks
 *
 * The ring lives inside the wasm heap, which is a SharedArrayBuffer in a
 * `-pthread` build, so it can be handed to the worklet directly.  That is also
 * why the wasm build keeps a fixed heap (`-sALLOW_MEMORY_GROWTH=0`): a grown
 * heap would replace the SAB under the worklet's feet.
 *
 * All JS that needs the main thread (AudioContext creation, pause/resume) is
 * dispatched with MAIN_THREAD_EM_ASM; see wasm/audio.js.
 */
#include "daemon/audio/engine.h"
#include "shared/log.h"
#include "daemon/audio/output.h"

#include <emscripten.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ~750 ms at 44.1 kHz: enough for a slow main thread, small enough that a
 * seek does not replay stale audio. */
#define WEB_RING_FRAMES 32768

static int32_t *g_ring;
static atomic_uint *g_ctl;  /* [0] = frames written, [1] = frames consumed */
static size_t g_cap;
static int g_ch;
static int g_open;

static long web_delay_frames(void);

static void ring_clear(void) {
    if (!g_ctl) return;
    /* Order matters: reset the indices first, publish the generation last.
     * A worklet that was already inside process() sees the new generation at
     * its store and skips committing the old read index. */
    atomic_store_explicit(&g_ctl[1], 0, memory_order_release);
    atomic_store_explicit(&g_ctl[0], 0, memory_order_release);
    unsigned gen = atomic_load_explicit(&g_ctl[2], memory_order_relaxed);
    atomic_store_explicit(&g_ctl[2], gen + 1, memory_order_release);
}

static int out_open(OutputSpec *spec) {
    if (g_open) return 0;
    int old_ch = g_ch;
    g_ch = spec->channels;
    g_cap = WEB_RING_FRAMES;
    if (g_ring && old_ch == spec->channels) {
        /* Reuse the allocation.  out_close() deliberately does not free it
         * while the AudioWorklet may still be inside process(); a single
         * fixed-size ring covers every normal reopen. */
        g_ctl = (atomic_uint *)(g_ring + g_cap * (size_t)g_ch);
        ring_clear();
    } else {
        size_t bytes = g_cap * (size_t)g_ch * sizeof(int32_t) +
                       3 * sizeof(uint32_t);
        int32_t *ring = (int32_t *)malloc(bytes);
        if (!ring) {
            g_ch = old_ch;
            return -1;
        }
        if (g_ring) {
            /* Channel count changed: retire the old buffer rather than free
             * it under a worklet that may not have run to completion yet. */
            LOG_I("audio", "web ring: retire old %zu-frame buffer\n", g_cap);
        }
        g_ring = ring;
        g_ctl = (atomic_uint *)(g_ring + g_cap * (size_t)g_ch);
        /* zero the generation/indices before the first publish */
        g_ctl[0] = 0;
        g_ctl[1] = 0;
        g_ctl[2] = 0;
    }

    int ok = MAIN_THREAD_EM_ASM_INT({
        return Module.musicosAudioOpen($0, $1, $2, $3);
    }, (int)(intptr_t)g_ring, (int)g_cap, g_ch, (int)spec->rate);
    if (!ok) {
        free(g_ring);
        g_ring = NULL;
        g_ctl = NULL;
        return -1;
    }
    g_open = 1;
    LOG_I("audio", "web ring %zu frames %d ch %u Hz\n", g_cap, g_ch,
            spec->rate);
    return 0;
}

static void out_close(int drain) {
    if (!g_open) return;
    if (drain) {
        int waited = 0;
        while (web_delay_frames() > 0 && waited < 1000) {
            usleep(10000);
            waited += 10;
        }
    }
    g_open = 0;
    MAIN_THREAD_EM_ASM({ Module.musicosAudioClose(); });
    /* Keep g_ring/g_ctl alive: AudioContext.close() is asynchronous and the
     * worklet can still be in process() for a few render quanta.  The next
     * out_open() reuses the buffer (or retires it if the channel count
     * changed). */
}

static int out_prepare(void) {
    if (!g_open) return -1;
    ring_clear();
    MAIN_THREAD_EM_ASM({ Module.musicosAudioResume(1); });
    return 0;
}

static int out_start(void) {
    if (!g_open) return -1;
    MAIN_THREAD_EM_ASM({ Module.musicosAudioResume(1); });
    return 0;
}

static int out_drop(void) {
    if (!g_open) return -1;
    ring_clear();
    return 0;
}

static int out_pause(int enable) {
    if (!g_open) return -1;
    MAIN_THREAD_EM_ASM({ Module.musicosAudioResume($0); }, enable ? 0 : 1);
    return 0;
}

static ssize_t out_write(const int32_t *buf, size_t frames) {
    if (!g_open || !buf || frames == 0) return g_open ? (ssize_t)frames : -1;

    size_t src = 0;
    while (src < frames) {
        if (!g_open) return (ssize_t)src;
        unsigned wr = atomic_load_explicit(&g_ctl[0], memory_order_acquire);
        unsigned rd = atomic_load_explicit(&g_ctl[1], memory_order_acquire);
        size_t used = (size_t)(wr - rd);
        if (used >= g_cap) {
            usleep(2000);
            continue;
        }
        size_t room = g_cap - used;
        size_t take = frames - src < room ? frames - src : room;
        size_t w = wr % g_cap;
        size_t first = g_cap - w < take ? g_cap - w : take;
        memcpy(g_ring + w * (size_t)g_ch, buf + src * (size_t)g_ch,
               first * (size_t)g_ch * sizeof(int32_t));
        if (take > first)
            memcpy(g_ring, buf + (src + first) * (size_t)g_ch,
                   (take - first) * (size_t)g_ch * sizeof(int32_t));
        atomic_store_explicit(&g_ctl[0], wr + (unsigned)take, memory_order_release);
        src += take;
    }
    return (ssize_t)frames;
}

static long web_delay_frames(void) {
    if (!g_open || !g_ctl) return 0;
    unsigned wr = atomic_load_explicit(&g_ctl[0], memory_order_acquire);
    unsigned rd = atomic_load_explicit(&g_ctl[1], memory_order_acquire);
    return (long)(wr - rd);
}

static int out_device_settable(void) { return !g_open; }

/* Software volume, like the desktop build. */
static int out_volume_table_ready(void) { return -1; }
static void out_hw_volume_set(int volume, int trim_steps) {
    (void)volume;
    (void)trim_steps;
}
static void out_hw_volume_raw_set(int raw) { (void)raw; }
static void out_mixer_prepare(int is_bt) { (void)is_bt; }
static void out_refresh_mixer(void) {}

const AudioOutputOps audio_out_ops = {
    .open = out_open,
    .close = out_close,
    .prepare = out_prepare,
    .start = out_start,
    .drop = out_drop,
    .pause = out_pause,
    .write = out_write,
    .delay_frames = web_delay_frames,
    .device_settable = out_device_settable,
    .volume_table_ready = out_volume_table_ready,
    .hw_volume_set = out_hw_volume_set,
    .hw_volume_raw_set = out_hw_volume_raw_set,
    .mixer_prepare = out_mixer_prepare,
    .refresh_mixer = out_refresh_mixer,
};
