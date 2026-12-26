/* btsink/sim.c - the virtual device's Bluetooth receiver backend (ADR-0059).
 *
 * Enabling the receiver makes the virtual adapter discoverable, and a virtual
 * phone walks up to it: WAITING -> CONNECTING -> STREAMING, with AVRCP-ish
 * metadata, a jitter/ALSA buffer, an end-to-end delay and an input scope.  The
 * panel's "手机推流" switch pauses the phone so DISCONNECTED can be seen too.
 */
#include "daemon/btsink/backend.h"
#include "shared/log.h"
#include "platform/sim/sim.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#ifdef MUSICOS_WASM
#include <emscripten.h>
#endif

#define SIM_SINK_CONNECT_MS 1500
#define SIM_SINK_STREAM_MS 1200

static struct {
    int active;
    int push;          /* the virtual phone is allowed to stream */
    BtSinkState state;
    uint64_t deadline;
    uint64_t since;    /* when the peer connected */
    double phase;
} g_sink = {
    .push = 1,
    .state = BT_SINK_IDLE,
};

static uint64_t sink_now_ms(void) {
#ifdef MUSICOS_WASM
    return (uint64_t)emscripten_get_now();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000);
#endif
}

int btsink_backend_available(void) { return 1; }

static void advance(void) {
    uint64_t now = sink_now_ms();
    if (now < g_sink.deadline) return;
    switch (g_sink.state) {
    case BT_SINK_WAITING:
        if (g_sink.push) {
            g_sink.state = BT_SINK_CONNECTING;
            g_sink.deadline = now + 1200;
            LOG_I("btsink", "sim: phone connecting\n");
        }
        break;
    case BT_SINK_CONNECTING:
        g_sink.state = BT_SINK_STREAMING;
        g_sink.since = now;
        g_sink.deadline = now + 1000;
        LOG_I("btsink", "sim: phone streaming\n");
        break;
    default:
        break;
    }
}

int btsink_backend_activate(void) {
    if (g_sink.active) return 0;
    g_sink.active = 1;
    g_sink.state = BT_SINK_WAITING;
    g_sink.deadline = sink_now_ms() + SIM_SINK_CONNECT_MS;
    g_sink.since = g_sink.deadline;
    LOG_I("btsink", "sim: receiver discoverable\n");
    return 1;
}

int btsink_backend_deactivate(void) {
    if (!g_sink.active) return 0;
    g_sink.active = 0;
    g_sink.state = BT_SINK_IDLE;
    return 1;
}

void btsink_backend_get_status(BtSinkStatus *out) {
    if (!out) return;
    advance();
    memset(out, 0, sizeof(*out));
    out->state = g_sink.state;
    snprintf(out->adapter_name, sizeof(out->adapter_name), "musicOS");
    out->discoverable = g_sink.active ? 1 : 0;
    out->transport_ready = 1;
    out->endpoint_ready = 1;
    out->bluealsa_present = 1;

    if (!g_sink.active) return;

    snprintf(out->device, sizeof(out->device), "Pixel 9");
    snprintf(out->address, sizeof(out->address), "6C:1D:3A:8F:22:47");
    out->peer_count = 1;
    snprintf(out->peers[0].address, sizeof(out->peers[0].address),
             "6C:1D:3A:8F:22:47");
    snprintf(out->peers[0].name, sizeof(out->peers[0].name), "Pixel 9");

    switch (g_sink.state) {
    case BT_SINK_WAITING:
        return;
    case BT_SINK_CONNECTING:
        snprintf(out->codec, sizeof(out->codec), "SBC");
        return;
    case BT_SINK_STREAMING: {
        uint64_t now = sink_now_ms();
        int uptime = (int)((now > g_sink.since ? now - g_sink.since : 0) / 1000);
        snprintf(out->codec, sizeof(out->codec), "AAC");
        out->sample_rate = 44100;
        out->channels = 2;
        out->buffer_ms = 150;
        out->delay_ms = 240;
        out->uptime_s = uptime;
        out->playing = 1;
        out->data_mb = 44100 * 2 * 2 * uptime / 1048576;
        snprintf(out->title, sizeof(out->title), "Levitating");
        snprintf(out->artist, sizeof(out->artist), "Dua Lipa");
        snprintf(out->album, sizeof(out->album), "Future Nostalgia");
        snprintf(out->play_status, sizeof(out->play_status), "playing");
        out->position_ms = 42000 + uptime * 1000;
        out->duration_ms = 203000;
        out->level = 45 + (int)(25.0 * (0.5 + 0.5 * sin((double)now / 520.0)));
        break;
    }
    default:
        break;
    }
}

int btsink_backend_forget(const char *address) {
    (void)address;
    return -1;   /* the sim peer is not a stored bond */
}

int btsink_backend_read_scope(int32_t *dst, int max_frames, int *rate,
                              int *channels) {
    if (!dst || max_frames <= 0) return 0;
    advance();
    if (g_sink.state != BT_SINK_STREAMING) return 0;
    if (rate) *rate = 44100;
    if (channels) *channels = 2;
    double amp = 0.22 * (0.6 + 0.4 * sin((double)sink_now_ms() / 800.0));
    for (int i = 0; i < max_frames; i++) {
        g_sink.phase += 1.0 / 44100.0;
        if (g_sink.phase > 1.0) g_sink.phase -= 1.0;
        double v = amp * (sin(2 * M_PI * 220.0 * g_sink.phase) * 0.6 +
                          sin(2 * M_PI * 660.0 * g_sink.phase) * 0.4);
        int32_t s = (int32_t)(v * 2147483647.0);
        dst[i * 2 + 0] = s;
        dst[i * 2 + 1] = s;
    }
    return max_frames;
}

/* ---- control surface (dev panel) ------------------------------------- */

void sim_sink_push(int on) {
    int was = g_sink.push;
    g_sink.push = on ? 1 : 0;
    if (!g_sink.active) return;
    if (g_sink.push && !was) {
        /* Phone comes back: reconnect rather than jump straight to streaming. */
        g_sink.state = BT_SINK_CONNECTING;
        g_sink.deadline = sink_now_ms() + 1000;
    } else if (!g_sink.push && was) {
        g_sink.state = BT_SINK_WAITING;
        g_sink.deadline = sink_now_ms() + SIM_SINK_STREAM_MS;
    }
}
