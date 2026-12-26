/* platform/sim/airplay_sim.c - deterministic AirPlay Sender simulator for
 * host/inproc/WASM builds (ADR-0102). */
#include "daemon/airplay/backend.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static AirplaySnapshot g_sim;
static uint32_t g_gen = 1;
static int g_inited = 0;

const char *airplay_state_name(AirplayState st) {
    switch (st) {
    case AIRPLAY_STATE_OFF:        return "off";
    case AIRPLAY_STATE_STARTING:   return "starting";
    case AIRPLAY_STATE_READY:      return "ready";
    case AIRPLAY_STATE_SCANNING:   return "scanning";
    case AIRPLAY_STATE_CONNECTING: return "connecting";
    case AIRPLAY_STATE_CONNECTED:  return "connected";
    case AIRPLAY_STATE_ERROR:      return "error";
    default:                       return "off";
    }
}

static void seed_devices(void) {
    g_sim.device_count = 3;
    memset(g_sim.devices, 0, sizeof(g_sim.devices));

    snprintf(g_sim.devices[0].id, sizeof(g_sim.devices[0].id), "02:00:00:00:00:01");
    snprintf(g_sim.devices[0].name, sizeof(g_sim.devices[0].name), "Kitchen HomePod");
    snprintf(g_sim.devices[0].ip, sizeof(g_sim.devices[0].ip), "192.0.2.10");
    snprintf(g_sim.devices[0].model, sizeof(g_sim.devices[0].model), "AudioAccessory5,1");
    g_sim.devices[0].port = 7000;
    g_sim.devices[0].acl = 0;
    g_sim.devices[0].is_airplay2 = 1;

    snprintf(g_sim.devices[1].id, sizeof(g_sim.devices[1].id), "02:00:00:00:00:02");
    snprintf(g_sim.devices[1].name, sizeof(g_sim.devices[1].name), "Living Room Apple TV");
    snprintf(g_sim.devices[1].ip, sizeof(g_sim.devices[1].ip), "192.0.2.11");
    snprintf(g_sim.devices[1].model, sizeof(g_sim.devices[1].model), "AppleTV11,1");
    g_sim.devices[1].port = 7000;
    g_sim.devices[1].acl = 0;
    g_sim.devices[1].is_airplay2 = 1;

    snprintf(g_sim.devices[2].id, sizeof(g_sim.devices[2].id), "02:00:00:00:00:03");
    snprintf(g_sim.devices[2].name, sizeof(g_sim.devices[2].name), "Studio Mac");
    snprintf(g_sim.devices[2].ip, sizeof(g_sim.devices[2].ip), "192.0.2.12");
    snprintf(g_sim.devices[2].model, sizeof(g_sim.devices[2].model), "Mac16,9");
    g_sim.devices[2].port = 7000;
    g_sim.devices[2].acl = 0;
    g_sim.devices[2].requires_pw = 1;
    g_sim.devices[2].is_airplay2 = 1;
}

int airplay_backend_start(void) {
    pthread_mutex_lock(&g_mu);
    if (!g_inited) {
        memset(&g_sim, 0, sizeof(g_sim));
        g_sim.available = 1;
        g_sim.state = AIRPLAY_STATE_OFF;
        g_sim.sample_rate = 44100;
        g_sim.volume = 60;
        snprintf(g_sim.codec, sizeof(g_sim.codec), "ALAC");
        g_inited = 1;
    }
    pthread_mutex_unlock(&g_mu);
    return 0;
}

void airplay_backend_shutdown(void) {
    pthread_mutex_lock(&g_mu);
    g_sim.enabled = 0;
    g_sim.connected = 0;
    g_sim.streaming = 0;
    g_sim.state = AIRPLAY_STATE_OFF;
    pthread_mutex_unlock(&g_mu);
}

void airplay_backend_snapshot(AirplaySnapshot *out) {
    if (!out) return;
    pthread_mutex_lock(&g_mu);
    *out = g_sim;
    pthread_mutex_unlock(&g_mu);
}

int airplay_backend_set_enabled(int on) {
    pthread_mutex_lock(&g_mu);
    if (on) {
        g_sim.enabled = 1;
        g_sim.state = AIRPLAY_STATE_READY;
        g_sim.error[0] = 0;
        seed_devices();
    } else {
        g_sim.enabled = 0;
        g_sim.connected = 0;
        g_sim.streaming = 0;
        g_sim.current_id[0] = 0;
        g_sim.current_name[0] = 0;
        g_sim.current_ip[0] = 0;
        g_sim.current_port = 0;
        g_sim.device_count = 0;
        g_sim.state = AIRPLAY_STATE_OFF;
        g_sim.error[0] = 0;
    }
    pthread_mutex_unlock(&g_mu);
    return 0;
}

int airplay_backend_request_scan(void) {
    pthread_mutex_lock(&g_mu);
    g_sim.enabled = 1;
    seed_devices();
    if (g_sim.connected) {
        for (int i = 0; i < g_sim.device_count; i++)
            g_sim.devices[i].connected = !strcmp(g_sim.devices[i].id, g_sim.current_id);
    } else {
        g_sim.state = AIRPLAY_STATE_READY;
    }
    g_sim.error[0] = 0;
    pthread_mutex_unlock(&g_mu);
    return 0;
}

int airplay_backend_request_connect(const char *id, const char *pin) {
    (void)pin;
    if (!id || !id[0]) return -1;
    pthread_mutex_lock(&g_mu);
    int found = -1;
    for (int i = 0; i < g_sim.device_count; i++) {
        if (!strcmp(g_sim.devices[i].id, id)) { found = i; break; }
    }
    if (found < 0) {
        g_sim.state = AIRPLAY_STATE_ERROR;
        snprintf(g_sim.error, sizeof(g_sim.error), "@i18n:AP_NOT_FOUND");
        pthread_mutex_unlock(&g_mu);
        return -1;
    }
    g_gen++;
    g_sim.enabled = 1;
    g_sim.connected = 1;
    g_sim.streaming = 1;
    g_sim.state = AIRPLAY_STATE_CONNECTED;
    snprintf(g_sim.current_id, sizeof(g_sim.current_id), "%s", g_sim.devices[found].id);
    snprintf(g_sim.current_name, sizeof(g_sim.current_name), "%s", g_sim.devices[found].name);
    snprintf(g_sim.current_ip, sizeof(g_sim.current_ip), "%s", g_sim.devices[found].ip);
    g_sim.current_port = g_sim.devices[found].port;
    snprintf(g_sim.codec, sizeof(g_sim.codec), "ALAC");
    g_sim.sample_rate = 44100;
    g_sim.error[0] = 0;
    for (int i = 0; i < g_sim.device_count; i++)
        g_sim.devices[i].connected = (i == found);
    pthread_mutex_unlock(&g_mu);
    return 0;
}

int airplay_backend_request_disconnect(void) {
    pthread_mutex_lock(&g_mu);
    g_gen++;
    g_sim.connected = 0;
    g_sim.streaming = 0;
    g_sim.current_id[0] = 0;
    g_sim.current_name[0] = 0;
    g_sim.current_ip[0] = 0;
    g_sim.current_port = 0;
    for (int i = 0; i < g_sim.device_count; i++) g_sim.devices[i].connected = 0;
    g_sim.state = g_sim.enabled ? AIRPLAY_STATE_READY : AIRPLAY_STATE_OFF;
    pthread_mutex_unlock(&g_mu);
    return 0;
}

int airplay_backend_set_volume(int volume_0_120) {
    pthread_mutex_lock(&g_mu);
    if (volume_0_120 < 0) volume_0_120 = 0;
    if (volume_0_120 > 120) volume_0_120 = 120;
    g_sim.volume = volume_0_120;
    int conn = g_sim.connected;
    pthread_mutex_unlock(&g_mu);
    return conn ? 0 : -1;
}

int airplay_backend_flush(void) {
    pthread_mutex_lock(&g_mu);
    g_gen++;
    pthread_mutex_unlock(&g_mu);
    return 0;
}

void airplay_backend_suspend(void) {
    (void)airplay_backend_set_enabled(0);
}

uint32_t airplay_backend_generation(void) {
    pthread_mutex_lock(&g_mu);
    uint32_t g = g_gen;
    pthread_mutex_unlock(&g_mu);
    return g;
}

const char *airplay_backend_pcm_sock(void) { return ""; }

int airplay_backend_is_connected(void) {
    pthread_mutex_lock(&g_mu);
    int c = g_sim.connected;
    pthread_mutex_unlock(&g_mu);
    return c;
}
