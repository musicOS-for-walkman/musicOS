/* bt/sim.c - the virtual device's Bluetooth source backend (ADR-0059).
 *
 * Replaces bt/stub.c on host and wasm with a small state machine so the whole
 * pairing/connection flow can be experienced without BlueZ: the adapter powers
 * up, a scan surfaces a handful of fake peers, pair -> connect walks through
 * PAIRING/CONNECTING and lands in CONNECTED with a codec, rate and delay that
 * the settings page and the AVRCP volume path can display.
 *
 * There is no worker thread: every command just records the next state and a
 * deadline, and bt_backend_snapshot() advances the machine by the clock.  The
 * UI already polls that snapshot once a second.
 */
#include "daemon/bt/backend.h"
#include "shared/log.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#ifdef MUSICOS_WASM
#include <emscripten.h>
#endif

#define SIM_BT_MAX 6

typedef struct {
    const char *address;
    const char *name;
    const char *codec;
    int rate;
    int delay_ms;
    int rssi;
} SimPeer;

static const SimPeer PEERS[SIM_BT_MAX] = {
    { "AC:80:0A:3F:11:01", "WH-1000XM5",   "LDAC", 96000, 180, -48 },
    { "F4:4E:FD:2A:77:10", "AirPods Pro",  "AAC",  44100, 210, -61 },
    { "C8:3F:26:9B:04:22", "Mi Buds 5 Pro", "SBC", 48000, 160, -70 },
    { "00:1B:66:AA:31:09", "Bose QC35 II", "SBC",  44100, 190, -76 },
    { "94:DB:DA:10:55:31", "WI-1000XM2",   "LDAC", 48000, 170, -55 },
    { "58:18:62:77:20:03", "SoundCore Q30", "AAC", 44100, 200, -82 },
};

typedef enum {
    SIM_BT_OFF = 0,
    SIM_BT_INIT,
    SIM_BT_READY,
    SIM_BT_SCANNING,
    SIM_BT_PAIRING,
    SIM_BT_CONNECTING,
    SIM_BT_CONNECTED,
} SimBtState;

static struct {
    SimBtState state;
    int powered;
    int discoverable;
    uint64_t deadline;      /* when the current transitional state ends */
    int scan_seconds;
    int paired[SIM_BT_MAX];
    int discovered[SIM_BT_MAX];   /* found by a scan; kept until power off */
    int current;            /* index into PEERS, -1 = none */
    int target;             /* pair/connect target */
    int volume;             /* 0..127, BlueALSA-style */
    int volume_valid;
    char codec_override[16];
    char error[160];
} g_bt = {
    .state = SIM_BT_OFF,
    .current = -1,
    .target = -1,
    .volume = 96,
    .volume_valid = 1,
};

static uint64_t bt_now_ms(void) {
#ifdef MUSICOS_WASM
    return (uint64_t)emscripten_get_now();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000);
#endif
}

const char *bt_state_name(BtState state) {
    switch (state) {
    case BT_STATE_OFF: return "off";
    case BT_STATE_INIT: return "init";
    case BT_STATE_READY: return "ready";
    case BT_STATE_SCANNING: return "scanning";
    case BT_STATE_PAIRING: return "pairing";
    case BT_STATE_CONNECTING: return "connecting";
    case BT_STATE_CONNECTED: return "connected";
    case BT_STATE_ERROR: return "error";
    }
    return "?";
}

static void advance(void) {
    uint64_t now = bt_now_ms();
    if (now < g_bt.deadline) return;
    switch (g_bt.state) {
    case SIM_BT_INIT:
        g_bt.state = SIM_BT_READY;
        break;
    case SIM_BT_SCANNING:
        g_bt.state = SIM_BT_READY;
        LOG_I("bt", "sim: scan finished\n");
        break;
    case SIM_BT_PAIRING:
        if (g_bt.target >= 0) {
            g_bt.paired[g_bt.target] = 1;
            LOG_I("bt", "sim: paired %s\n", PEERS[g_bt.target].name);
            /* BlueZ pairs and then connects in one user action; do the same so
             * tapping a device ends in "已连接" instead of stopping at bonded. */
            g_bt.state = SIM_BT_CONNECTING;
            g_bt.deadline = now + 1200;
        } else {
            g_bt.state = SIM_BT_READY;
        }
        break;
    case SIM_BT_CONNECTING:
        if (g_bt.target >= 0) {
            g_bt.current = g_bt.target;
            g_bt.target = -1;
            g_bt.state = SIM_BT_CONNECTED;
            LOG_I("bt", "sim: connected %s (%s)\n",
                    PEERS[g_bt.current].name, PEERS[g_bt.current].codec);
        } else {
            g_bt.state = SIM_BT_READY;
        }
        break;
    default:
        break;
    }
}

int bt_backend_init(void) {
    /* The adapter is up as soon as the backend exists, so the headless CLI
     * (--bt-status / --bt-scan) sees the same state the app does. */
    if (g_bt.state == SIM_BT_OFF) {
        g_bt.state = SIM_BT_INIT;
        g_bt.powered = 1;
        g_bt.deadline = bt_now_ms() + 400;
    }
    return 0;
}

int bt_backend_start(void) {
    if (g_bt.state != SIM_BT_OFF) return 0;
    g_bt.state = SIM_BT_INIT;
    g_bt.powered = 1;
    g_bt.deadline = bt_now_ms() + 400;
    LOG_I("bt", "sim: adapter powering up\n");
    return 0;
}

void bt_backend_shutdown(void) {
    g_bt.state = SIM_BT_OFF;
    g_bt.powered = 0;
    g_bt.current = -1;
}

int bt_backend_refresh(void) { return 0; }

int bt_backend_scan(int seconds) {
    if (!g_bt.powered) return -1;
    for (int i = 0; i < SIM_BT_MAX; i++) g_bt.discovered[i] = 1;
    g_bt.state = SIM_BT_SCANNING;
    g_bt.scan_seconds = seconds > 0 ? seconds : 10;
    g_bt.deadline = bt_now_ms() + (uint64_t)g_bt.scan_seconds * 1000u;
    return 0;
}

int bt_backend_pair(const char *address) {
    if (!address) return -1;
    for (int i = 0; i < SIM_BT_MAX; i++) {
        if (!strcmp(PEERS[i].address, address)) {
            g_bt.target = i;
            g_bt.state = SIM_BT_PAIRING;
            g_bt.deadline = bt_now_ms() + 1500;
            return 0;
        }
    }
    return -1;
}

int bt_backend_connect(const char *address) {
    if (!address) return -1;
    for (int i = 0; i < SIM_BT_MAX; i++) {
        if (!strcmp(PEERS[i].address, address)) {
            g_bt.target = i;
            g_bt.state = SIM_BT_CONNECTING;
            g_bt.deadline = bt_now_ms() + 1200;
            return 0;
        }
    }
    return -1;
}

int bt_backend_disconnect(void) {
    if (g_bt.state != SIM_BT_CONNECTED) return -1;
    g_bt.current = -1;
    g_bt.state = SIM_BT_READY;
    return 0;
}

int bt_backend_set_volume(int volume) {
    if (g_bt.state != SIM_BT_CONNECTED) return -1;
    if (volume < 0) volume = 0;
    if (volume > 120) volume = 120;
    /* The sim stores the AVRCP 0..127 level, like the real backend. */
    g_bt.volume = (volume * 127 + 60) / 120;
    g_bt.volume_valid = 1;
    return 0;
}

int bt_backend_sink_set_volume(int volume) {
    (void)volume;
    return -1;
}

int bt_backend_sink_set_avrcp_level(int level) {
    (void)level;
    return -1;
}

int bt_backend_sink_soft_volume_off(void) {
    return -1;
}

/* ---- async UI commands ------------------------------------------------ */

int bt_backend_request_refresh(void) { return 0; }

int bt_backend_request_scan(int seconds) {
    LOG_I("bt", "sim: scan requested (%ds) state=%d\n", seconds, (int)g_bt.state);
    if (g_bt.state == SIM_BT_SCANNING) return -1;
    return bt_backend_scan(seconds) == 0 ? 0 : -1;
}

int bt_backend_request_scan_stop(void) {
    if (g_bt.state != SIM_BT_SCANNING) return -1;
    g_bt.state = SIM_BT_READY;
    return 0;
}

int bt_backend_request_pair(const char *address) {
    return bt_backend_pair(address) == 0 ? 0 : -1;
}

int bt_backend_request_connect(const char *address) {
    return bt_backend_connect(address) == 0 ? 0 : -1;
}

int bt_backend_request_disconnect(void) {
    return bt_backend_disconnect() == 0 ? 0 : -1;
}

int bt_backend_request_disconnect_addr(const char *address) {
    /* The sim has no A2DP sink peer: only the connected source peer can be
     * disconnected, and btsink/sim.c models the receiver on its own. */
    if (address && address[0]) {
        if (g_bt.current < 0 || strcmp(PEERS[g_bt.current].address, address))
            return -1;
    }
    return bt_backend_request_disconnect();
}

int bt_backend_set_powered(int on) {
    if (on) {
        if (g_bt.powered) return 0;
        g_bt.powered = 1;
        g_bt.state = SIM_BT_INIT;
        g_bt.deadline = bt_now_ms() + 400;
    } else {
        g_bt.powered = 0;
        g_bt.current = -1;
        g_bt.state = SIM_BT_OFF;
        memset(g_bt.discovered, 0, sizeof(g_bt.discovered));
    }
    return 0;
}

int bt_backend_set_discoverable(int on) {
    g_bt.discoverable = on ? 1 : 0;
    return 0;
}

int bt_backend_forget(const char *address) {
    if (!address) return -1;
    for (int i = 0; i < SIM_BT_MAX; i++) {
        if (!strcmp(PEERS[i].address, address)) {
            g_bt.paired[i] = 0;
            if (g_bt.current == i) {
                g_bt.current = -1;
                g_bt.codec_override[0] = 0;
                g_bt.state = SIM_BT_READY;
            }
            return 0;
        }
    }
    return -1;
}

int bt_backend_set_codec(const char *codec) {
    if (!codec || !codec[0]) return -1;
    if (g_bt.current < 0) return -1;
    if (!strcmp(codec, "auto")) {
        g_bt.codec_override[0] = 0;
        return 0;
    }
    if (strcmp(codec, "LDAC") && strcmp(codec, "AAC") && strcmp(codec, "SBC"))
        return -1;
    snprintf(g_bt.codec_override, sizeof(g_bt.codec_override), "%s", codec);
    return 0;
}

/* ------------------------------------------------------------------ */

void bt_backend_snapshot(BtSnapshot *out) {
    if (!out) return;
    advance();

    memset(out, 0, sizeof(*out));
    out->powered = g_bt.powered;
    out->pairable = g_bt.powered;
    out->discoverable = g_bt.discoverable;
    snprintf(out->adapter, sizeof(out->adapter), "00:1A:7D:DA:71:13");
    snprintf(out->adapter_name, sizeof(out->adapter_name), "musicOS");
    snprintf(out->error, sizeof(out->error), "%s", g_bt.error);

    switch (g_bt.state) {
    case SIM_BT_OFF: out->state = BT_STATE_OFF; break;
    case SIM_BT_INIT: out->state = BT_STATE_INIT; break;
    case SIM_BT_READY: out->state = BT_STATE_READY; break;
    case SIM_BT_SCANNING:
        out->state = BT_STATE_SCANNING;
        out->discovering = 1;
        break;
    case SIM_BT_PAIRING: out->state = BT_STATE_PAIRING; break;
    case SIM_BT_CONNECTING: out->state = BT_STATE_CONNECTING; break;
    case SIM_BT_CONNECTED: out->state = BT_STATE_CONNECTED; break;
    }

    /* Peers stay listed after the scan window closes, like BlueZ does, so the
     * user can still tap one; powering the adapter off clears them. */
    int scanning = g_bt.state == SIM_BT_SCANNING;
    {
        uint64_t now = bt_now_ms();
        for (int i = 0; i < SIM_BT_MAX && out->device_count < BT_MAX_DEVICES; i++) {
            int visible = g_bt.discovered[i] || g_bt.paired[i] ||
                          g_bt.current == i || g_bt.target == i;
            if (!visible) continue;
            BtDevice *d = &out->devices[out->device_count++];
            snprintf(d->address, sizeof(d->address), "%s", PEERS[i].address);
            snprintf(d->name, sizeof(d->name), "%s", PEERS[i].name);
            d->paired = g_bt.paired[i] || g_bt.current == i;
            d->connected = g_bt.current == i;
            /* A little movement so the list looks alive. */
            d->rssi = PEERS[i].rssi + (int)((now / 900 + (uint64_t)i * 7) % 6);
        }
    }

    if (g_bt.current >= 0) {
        const SimPeer *p = &PEERS[g_bt.current];
        const char *active_codec = g_bt.codec_override[0]
                                       ? g_bt.codec_override
                                       : p->codec;
        int active_rate = !strcmp(active_codec, "LDAC") ? 96000
                        : !strcmp(active_codec, "AAC")  ? 44100
                        : (!strcmp(active_codec, "SBC") && g_bt.codec_override[0])
                              ? 48000
                              : p->rate;
        snprintf(out->current, sizeof(out->current), "%s", p->address);
        snprintf(out->codec, sizeof(out->codec), "%s", active_codec);
        snprintf(out->available_codecs, sizeof(out->available_codecs),
                 "LDAC,AAC,SBC");
        out->sample_rate = active_rate;
        out->delay_ms = p->delay_ms;
        out->volume = g_bt.volume;
        out->volume_valid = g_bt.volume_valid;
        out->source_connected = 1;
        snprintf(out->source_addr, sizeof(out->source_addr), "%s", p->address);
    }
}
