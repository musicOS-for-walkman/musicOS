/* usbdac/sim.c - the virtual device's USB DAC backend (ADR-0059).
 *
 * Replaces the desktop stub with a state machine so the page and the main-menu
 * tile can be experienced without a UAC gadget: enabling the mode walks
 * OFF -> CONNECTING (gadget re-enumeration) -> READY, the dev panel plugs a
 * virtual host in (READY -> STREAMING once it plays), and unplugging it lands
 * in DISCONNECTED with a real reason string.
 *
 * The oscilloscope is fed by a synthetic signal, because in this mode nothing
 * is decoded locally: the "host" is the thing that would be sending PCM.
 */
#include "daemon/usbdac/backend.h"
#include "shared/log.h"
#include "platform/sim/sim.h"

#include <math.h>
#include <stdio.h>
#include <time.h>
#include <string.h>

#ifdef MUSICOS_WASM
#include <emscripten.h>
#endif

#define SIM_ENUM_MS 1200

static struct {
    int enabled;      /* mode activated from the page */
    int host;         /* virtual host attached (panel "USB 主机") */
    int playing;      /* host is streaming */
    int buffer_ms;
    uint64_t switch_ms;
    uint64_t start_ms;
    int rate;
    int bits;
    double phase;
    int64_t bytes;
} g_usb = {
    .host = 1,        /* the virtual host is cabled up from the start */
    .buffer_ms = 80,
    .rate = 96000,
    .bits = 24,
};

static uint64_t usb_now_ms(void) {
#ifdef MUSICOS_WASM
    return (uint64_t)emscripten_get_now();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000);
#endif
}

int usbdac_backend_available(void) { return 1; }

int usbdac_backend_activate(void) {
    if (g_usb.enabled) return 0;
    g_usb.enabled = 1;
    g_usb.switch_ms = usb_now_ms();
    g_usb.start_ms = g_usb.switch_ms + SIM_ENUM_MS;
    LOG_I("usbdac", "sim: enabling, gadget re-enumeration\n");
    return 1;
}

int usbdac_backend_wait_stopped(int timeout_ms) { (void)timeout_ms; return 0; }
int usbdac_backend_idle(void) { return 1; }

int usbdac_backend_deactivate(void) {
    if (!g_usb.enabled) return 0;
    g_usb.enabled = 0;
    g_usb.playing = 0;
    LOG_I("usbdac", "sim: disabled\n");
    return 0;
}

int usbdac_backend_reconnect(void) {
    g_usb.playing = 0;
    g_usb.switch_ms = usb_now_ms();
    g_usb.start_ms = g_usb.switch_ms + SIM_ENUM_MS;
    return 0;
}

void usbdac_backend_shutdown(void) {
    g_usb.enabled = 0;
    g_usb.playing = 0;
}

int usbdac_backend_set_buffer_ms(int ms) {
    if (ms < 10) ms = 10;
    if (ms > 160) ms = 160;
    g_usb.buffer_ms = ms;
    return ms;
}

int usbdac_backend_get_buffer_ms(void) { return g_usb.buffer_ms; }

static int usb_state(void) {
    uint64_t now = usb_now_ms();
    if (!g_usb.enabled) return USB_DAC_OFF;
    if (now < g_usb.start_ms) return USB_DAC_CONNECTING;
    if (!g_usb.host) return USB_DAC_DISCONNECTED;
    return g_usb.playing ? USB_DAC_STREAMING : USB_DAC_READY;
}

void usbdac_backend_get_status(UsbDacStatus *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    int st = usb_state();
    out->state = (UsbDacState)st;
    out->buffer_ms = g_usb.buffer_ms;
    if (st == USB_DAC_OFF) {
        snprintf(out->error, sizeof(out->error), "@i18n:UAC_SIM_OFF");
        return;
    }
    if (st == USB_DAC_CONNECTING) {
        snprintf(out->error, sizeof(out->error), "@i18n:UAC_SIM_SWITCH");
        return;
    }
    if (st == USB_DAC_DISCONNECTED) {
        snprintf(out->error, sizeof(out->error), "@i18n:UAC_SIM_DISC");
        return;
    }

    uint64_t now = usb_now_ms();
    int uptime = (int)((now - g_usb.start_ms) / 1000);
    snprintf(out->host, sizeof(out->host), "MacBook Pro");
    snprintf(out->host_detail, sizeof(out->host_detail), "macOS 15.2 · UAC2");
    snprintf(out->alt, sizeof(out->alt), "UAC2 · alt 1");
    snprintf(out->endpoint, sizeof(out->endpoint), "OUT 0x01 · IN 0x82");
    out->usb_speed = 2;
    out->uptime_s = uptime;
    out->charging = 1;
    out->buffer_ms = g_usb.buffer_ms;
    out->latency_ms = g_usb.buffer_ms + 100;

    if (st == USB_DAC_STREAMING) {
        out->rate = g_usb.rate;
        out->bits = g_usb.bits;
        out->channels = 2;
        snprintf(out->format, sizeof(out->format), "PCM");
        out->bytes_per_sec = (uint64_t)g_usb.rate * (uint64_t)g_usb.bits / 8u * 2u;
        out->data_mb = (int)((uint64_t)out->bytes_per_sec * (uint64_t)uptime / 1048576u);
        /* Something moving on the meters even when nobody is watching. */
        out->level = 40 + (int)(30.0 * (0.5 + 0.5 * sin((double)now / 700.0)));
    } else {
        snprintf(out->format, sizeof(out->format), "PCM");
    }
}

int usbdac_backend_read_scope(int32_t *dst, int max_frames, int *rate,
                              int *channels) {
    if (!dst || max_frames <= 0) return 0;
    if (usb_state() != USB_DAC_STREAMING) return 0;
    if (rate) *rate = g_usb.rate;
    if (channels) *channels = 2;
    /* 440 Hz + 1 kHz, slowly breathing: legible on a 20 ms scope window. */
    double sr = (double)g_usb.rate;
    double amp = 0.28 * (0.6 + 0.4 * sin((double)usb_now_ms() / 900.0));
    for (int i = 0; i < max_frames; i++) {
        g_usb.phase += 1.0 / sr;
        if (g_usb.phase > 1.0) g_usb.phase -= 1.0;
        double t = g_usb.phase;
        double v = amp * (sin(2 * M_PI * 440.0 * t * sr / sr) * 0.7 +
                          sin(2 * M_PI * 1000.0 * t) * 0.3);
        int32_t s = (int32_t)(v * 2147483647.0);
        dst[i * 2 + 0] = s;
        dst[i * 2 + 1] = s;
    }
    return max_frames;
}

/* ---- control surface (dev panel / tests) ---------------------------- */

void sim_usb_host(int attached) {
    g_usb.host = attached ? 1 : 0;
    if (!attached) g_usb.playing = 0;
    LOG_I("usbdac", "sim: host %s\n", attached ? "attached" : "detached");
}

void sim_usb_play(int playing) {
    g_usb.playing = playing ? 1 : 0;
}
