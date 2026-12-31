/* daemon/dsp/dsp_routes.c - Phase 3b optional extra-route DSP bridges (RFC-0004).
 *
 * Bridges dual-source Mix mode (mix.c), exclusive USB DAC (uac_stream.c), and
 * exclusive Bluetooth Receiver (btsink/backend.c) onto the shared 1x same-rate
 * dsp_host pipeline with zero per-block heap allocations and zero-overhead
 * bypass when DSP or the route's opt-in switch is disabled.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "daemon/dsp/dsp.h"
#include "daemon/audio/mix.h"

#include <stdint.h>
#include <string.h>

/* ---- Dual-source Mix mode (via mix_set_dsp_ops callback) ---- */

static void mix_dsp_open(void *ctx, int rate, int channels) {
    (void)ctx;
    if (rate > 0 && channels == 2)
        dsp_host_stream_open(rate, rate, 1, 2, "mix");
}

static size_t mix_dsp_process(void *ctx, const int32_t *in, size_t in_frames,
                              int32_t *out, size_t out_cap) {
    (void)ctx;
    if (!in || !out || in_frames == 0 || out_cap == 0) return 0u;
    if (!dsp_host_route_active("mix")) {
        size_t n = in_frames < out_cap ? in_frames : out_cap;
        memcpy(out, in, n * 2u * sizeof(int32_t));
        return n;
    }
    size_t produced = 0u;
    (void)dsp_host_process(in, in_frames, out, out_cap, &produced);
    return produced;
}

static void mix_dsp_close(void *ctx) {
    (void)ctx;
    dsp_host_stream_close_route("mix");
}

static const MixDspOps g_mix_dsp_ops = {
    .on_open  = mix_dsp_open,
    .process  = mix_dsp_process,
    .on_close = mix_dsp_close,
};

void dsp_routes_register_mix(void) {
    mix_set_dsp_ops(&g_mix_dsp_ops, NULL);
}

void dsp_routes_unregister_mix(void) {
    mix_set_dsp_ops(NULL, NULL);
}

/* ---- Exclusive USB DAC (S32 stereo, 1x same-rate) ---- */

static int32_t g_uac_in[MUSICOS_DSP_MAX_FRAMES * 2u];

void dsp_route_usbdac_open(int rate) {
    if (rate > 0) dsp_host_stream_open(rate, rate, 1, 2, "usbdac");
}

void dsp_route_usbdac_close(void) {
    dsp_host_stream_close_route("usbdac");
}

void dsp_route_usbdac_discontinuity(void) {
    dsp_host_on_discontinuity();
}

size_t dsp_route_usbdac_process(int32_t *pcm, size_t frames, size_t cap) {
    if (!pcm || frames == 0 || cap == 0) return 0u;
    if (!dsp_host_route_active("usbdac")) return frames;

    size_t n = frames <= MUSICOS_DSP_MAX_FRAMES ? frames : MUSICOS_DSP_MAX_FRAMES;
    memcpy(g_uac_in, pcm, n * 2u * sizeof(int32_t));
    size_t produced = 0u;
    (void)dsp_host_process(g_uac_in, n, pcm, cap, &produced);
    return produced;
}

/* ---- Exclusive Bluetooth Receiver (S16 stereo <-> S32 DSP, 1x same-rate) ---- */

static int32_t g_btsink_in[MUSICOS_DSP_MAX_FRAMES * 2u];
static int32_t g_btsink_out[MUSICOS_DSP_MAX_FRAMES * 2u];

void dsp_route_btsink_open(int rate) {
    if (rate > 0) dsp_host_stream_open(rate, rate, 1, 2, "btsink");
}

void dsp_route_btsink_close(void) {
    dsp_host_stream_close_route("btsink");
}

void dsp_route_btsink_discontinuity(void) {
    dsp_host_on_discontinuity();
}

size_t dsp_route_btsink_process_s16(int16_t *pcm, size_t frames, size_t cap) {
    if (!pcm || frames == 0 || cap == 0) return 0u;
    if (!dsp_host_route_active("btsink")) return frames;

    size_t n = frames <= MUSICOS_DSP_MAX_FRAMES ? frames : MUSICOS_DSP_MAX_FRAMES;
    size_t out_cap = cap <= MUSICOS_DSP_MAX_FRAMES ? cap : MUSICOS_DSP_MAX_FRAMES;
    for (size_t i = 0; i < n * 2u; i++)
        g_btsink_in[i] = (int32_t)((uint32_t)(int32_t)pcm[i] << 16);

    size_t produced = 0u;
    (void)dsp_host_process(g_btsink_in, n, g_btsink_out, out_cap, &produced);
    for (size_t i = 0; i < produced * 2u; i++) {
        int64_t v = ((int64_t)g_btsink_out[i] + 32768LL) >> 16;
        if (v > 32767LL) v = 32767LL;
        else if (v < -32768LL) v = -32768LL;
        pcm[i] = (int16_t)v;
    }
    return produced;
}
