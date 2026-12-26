/* sim/wifi_sim.c - host/wasm simulated Wi-Fi backend (ADR-0101).
 *
 * Mirrors platform/sim/bt_sim.c: deterministic state machine without worker
 * threads or /dev/wmtWifi, so host tests, musicos-ctl, and LVGL settings UI
 * can exercise Wi-Fi (including unsupported WPA3-only/EAP badges, wrong-key
 * errors, keep_awake, and SSH toggle) on desktop.
 */
#include "daemon/wifi/private.h"
#include "shared/log.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#ifdef MUSICOS_WASM
#include <emscripten.h>
#endif

typedef struct {
    const char *ssid;
    const char *bssid;
    int freq;
    int rssi;
    WifiSecurity sec;
    int supported;
} SimAp;

static const SimAp SIM_APS[] = {
    { "Studio-2.4G",   "aa:05:d6:ce:8a:36", 2412, -38, WIFI_SEC_WPA2_WPA3, 1 },
    { "Home-IoT",      "9c:05:d6:ce:8a:36", 2412, -46, WIFI_SEC_WPA2_PSK,  1 },
    { "Cafe-Guest",    "0c:15:43:02:01:79", 2437, -58, WIFI_SEC_OPEN,      1 },
    { "Office-WPA3",   "a2:05:d6:ce:8a:36", 2412, -41, WIFI_SEC_WPA3_ONLY, 0 },
    { "Corp-802.1X",   "12:ea:14:d0:62:fe", 2462, -62, WIFI_SEC_EAP,       0 },
};
#define SIM_AP_COUNT ((int)(sizeof(SIM_APS) / sizeof(SIM_APS[0])))

static struct {
    int started;
    WifiState state;
    int powered;
    int scanning;
    int keep_awake;
    int ssh_enabled;
    int suspended;
    uint64_t deadline;
    char target_ssid[WIFI_SSID_LEN];
    int target_bad_key;
    char connected_ssid[WIFI_SSID_LEN];
    char connected_bssid[WIFI_BSSID_LEN];
    int connected_freq;
    int connected_rssi;
    char ip[WIFI_IP_LEN];
    WifiSavedNetwork saved[WIFI_MAX_SAVED];
    int saved_count;
    char error[160];
} g_sim;

static uint64_t sim_now_ms(void) {
#ifdef MUSICOS_WASM
    return (uint64_t)emscripten_get_now();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000);
#endif
}

static int sim_find_saved(const char *ssid) {
    for (int i = 0; i < g_sim.saved_count; i++)
        if (strcmp(g_sim.saved[i].ssid, ssid) == 0) return i;
    return -1;
}

static void sim_advance(void) {
    uint64_t now = sim_now_ms();
    while (g_sim.deadline != 0 && now >= g_sim.deadline) {
        uint64_t prev_deadline = g_sim.deadline;
        g_sim.deadline = 0;
        if (g_sim.state == WIFI_STATE_STARTING) {
            g_sim.state = WIFI_STATE_DISCONNECTED;
        } else if (g_sim.state == WIFI_STATE_SCANNING) {
            g_sim.scanning = 0;
            g_sim.state = g_sim.connected_ssid[0] ? WIFI_STATE_CONNECTED
                                                  : WIFI_STATE_DISCONNECTED;
        } else if (g_sim.state == WIFI_STATE_CONNECTING) {
            if (g_sim.target_bad_key) {
                g_sim.state = WIFI_STATE_ERROR;
                snprintf(g_sim.error, sizeof(g_sim.error), "@i18n:WIFI_WRONG_KEY");
                return;
            }
            g_sim.state = WIFI_STATE_OBTAINING_IP;
            g_sim.deadline = prev_deadline + 200;
        } else if (g_sim.state == WIFI_STATE_OBTAINING_IP) {
            snprintf(g_sim.connected_ssid, sizeof(g_sim.connected_ssid),
                     "%s", g_sim.target_ssid);
            g_sim.connected_bssid[0] = '\0';
            g_sim.connected_freq = 2412;
            g_sim.connected_rssi = -42;
            for (int i = 0; i < SIM_AP_COUNT; i++) {
                if (strcmp(SIM_APS[i].ssid, g_sim.target_ssid) == 0) {
                    snprintf(g_sim.connected_bssid, sizeof(g_sim.connected_bssid),
                             "%s", SIM_APS[i].bssid);
                    g_sim.connected_freq = SIM_APS[i].freq;
                    g_sim.connected_rssi = SIM_APS[i].rssi;
                    break;
                }
            }
            snprintf(g_sim.ip, sizeof(g_sim.ip), "192.168.1.42");
            if (sim_find_saved(g_sim.connected_ssid) < 0 &&
                g_sim.saved_count < WIFI_MAX_SAVED) {
                WifiSavedNetwork *s = &g_sim.saved[g_sim.saved_count++];
                snprintf(s->ssid, sizeof(s->ssid), "%s", g_sim.connected_ssid);
                s->security = WIFI_SEC_WPA2_PSK;
                s->enabled = 1;
            }
            g_sim.error[0] = '\0';
            g_sim.state = WIFI_STATE_CONNECTED;
        }
    }
}

int wifi_backend_start(void) {
    if (g_sim.started) return 0;
    memset(&g_sim, 0, sizeof(g_sim));
    WifiPrefs prefs;
    wifi_prefs_load(&prefs);
    g_sim.keep_awake = prefs.keep_awake;
    g_sim.ssh_enabled = prefs.ssh_enabled;
    g_sim.started = 1;
    if (prefs.enabled) {
        g_sim.powered = 1;
        g_sim.state = WIFI_STATE_DISCONNECTED;
    }
    return 0;
}

void wifi_backend_shutdown(void) {
    g_sim.started = 0;
    g_sim.powered = 0;
    g_sim.state = WIFI_STATE_OFF;
}

void wifi_backend_snapshot(WifiSnapshot *out) {
    if (!out) return;
    if (!g_sim.started) (void)wifi_backend_start();
    sim_advance();
    memset(out, 0, sizeof(*out));
    out->available = 1;
    out->state = g_sim.state;
    out->powered = g_sim.powered;
    out->scanning = g_sim.scanning;
    out->connected = (g_sim.state == WIFI_STATE_CONNECTED) ? 1 : 0;
    out->keep_awake = g_sim.keep_awake;
    out->ssh_enabled = g_sim.ssh_enabled;
    out->ssh_has_keys = 1;
    out->ssh_running = (g_sim.powered && g_sim.ssh_enabled) ? 1 : 0;
    snprintf(out->mac, sizeof(out->mac), "02:00:00:00:00:10");
    if (out->connected) {
        snprintf(out->ssid, sizeof(out->ssid), "%s", g_sim.connected_ssid);
        snprintf(out->bssid, sizeof(out->bssid), "%s", g_sim.connected_bssid);
        snprintf(out->ip, sizeof(out->ip), "%s", g_sim.ip);
        out->freq_mhz = g_sim.connected_freq;
        out->rssi = g_sim.connected_rssi;
        out->link_speed_mbps = 72;
    }
    if (g_sim.powered) {
        out->network_count = SIM_AP_COUNT;
        for (int i = 0; i < SIM_AP_COUNT; i++) {
            WifiNetwork *n = &out->networks[i];
            snprintf(n->ssid, sizeof(n->ssid), "%s", SIM_APS[i].ssid);
            snprintf(n->bssid, sizeof(n->bssid), "%s", SIM_APS[i].bssid);
            n->freq_mhz = SIM_APS[i].freq;
            n->rssi = SIM_APS[i].rssi;
            n->security = SIM_APS[i].sec;
            n->supported = SIM_APS[i].supported;
            n->saved = sim_find_saved(n->ssid) >= 0 ? 1 : 0;
            n->connected = (out->connected && strcmp(n->ssid, out->ssid) == 0);
        }
    }
    out->saved_count = g_sim.saved_count;
    if (g_sim.saved_count > 0)
        memcpy(out->saved, g_sim.saved,
               (size_t)g_sim.saved_count * sizeof(g_sim.saved[0]));
    snprintf(out->error, sizeof(out->error), "%s", g_sim.error);
}

static void save_sim_prefs(void) {
    WifiPrefs p = {
        .enabled = g_sim.powered,
        .keep_awake = g_sim.keep_awake,
        .ssh_enabled = g_sim.ssh_enabled,
    };
    (void)wifi_prefs_save(&p);
}

int wifi_backend_set_powered(int on) {
    if (!g_sim.started) (void)wifi_backend_start();
    int want = on ? 1 : 0;
    g_sim.powered = want;
    g_sim.suspended = 0;
    g_sim.error[0] = '\0';
    if (want) {
        g_sim.state = WIFI_STATE_DISCONNECTED;
        g_sim.deadline = 0;
    } else {
        g_sim.state = WIFI_STATE_OFF;
        g_sim.scanning = 0;
        g_sim.connected_ssid[0] = '\0';
        g_sim.ip[0] = '\0';
        g_sim.deadline = 0;
    }
    save_sim_prefs();
    return 0;
}

int wifi_backend_set_keep_awake(int on) {
    if (!g_sim.started) (void)wifi_backend_start();
    g_sim.keep_awake = on ? 1 : 0;
    save_sim_prefs();
    return 0;
}

int wifi_backend_set_ssh(int on) {
    if (!g_sim.started) (void)wifi_backend_start();
    g_sim.ssh_enabled = on ? 1 : 0;
    save_sim_prefs();
    return 0;
}

int wifi_backend_request_scan(void) {
    if (!g_sim.started) (void)wifi_backend_start();
    if (!g_sim.powered) return -1;
    g_sim.scanning = 1;
    if (g_sim.state != WIFI_STATE_CONNECTED) g_sim.state = WIFI_STATE_SCANNING;
    g_sim.deadline = sim_now_ms() + 250;
    return 0;
}

int wifi_backend_request_connect(const char *ssid, const char *psk) {
    if (!wifi_ssid_valid(ssid)) return -1;
    if (!g_sim.started) (void)wifi_backend_start();
    if (!g_sim.powered) (void)wifi_backend_set_powered(1);
    for (int i = 0; i < SIM_AP_COUNT; i++) {
        if (strcmp(SIM_APS[i].ssid, ssid) == 0 && !SIM_APS[i].supported) {
            snprintf(g_sim.error, sizeof(g_sim.error), "@i18n:WIFI_UNSUP_SEC");
            g_sim.state = WIFI_STATE_ERROR;
            return -1;
        }
    }
    char hex[65];
    if (psk && psk[0]) {
        if (wifi_pbkdf2_psk_hex(ssid, psk, hex) != 0) return -1;
    }
    snprintf(g_sim.target_ssid, sizeof(g_sim.target_ssid), "%s", ssid);
    g_sim.target_bad_key = (psk && strcmp(psk, "wrongpass") == 0) ? 1 : 0;
    g_sim.state = WIFI_STATE_CONNECTING;
    g_sim.error[0] = '\0';
    g_sim.deadline = sim_now_ms() + 200;
    return 0;
}

int wifi_backend_request_disconnect(void) {
    if (!g_sim.powered) return 0;
    g_sim.connected_ssid[0] = '\0';
    g_sim.ip[0] = '\0';
    g_sim.state = WIFI_STATE_DISCONNECTED;
    g_sim.deadline = 0;
    return 0;
}

int wifi_backend_forget(const char *ssid) {
    if (!wifi_ssid_valid(ssid)) return -1;
    int idx = sim_find_saved(ssid);
    if (idx >= 0) {
        for (int i = idx; i + 1 < g_sim.saved_count; i++)
            g_sim.saved[i] = g_sim.saved[i + 1];
        g_sim.saved_count--;
    }
    if (strcmp(g_sim.connected_ssid, ssid) == 0)
        (void)wifi_backend_request_disconnect();
    return 0;
}

int wifi_backend_keep_awake_active(void) {
    return g_sim.powered && g_sim.keep_awake;
}

void wifi_backend_suspend(void) {
    if (!g_sim.powered) return;
    g_sim.suspended = 1;
    g_sim.powered = 0;
    g_sim.connected_ssid[0] = '\0';
    g_sim.ip[0] = '\0';
    g_sim.state = WIFI_STATE_OFF;
}

void wifi_backend_resume(void) {
    if (!g_sim.suspended) return;
    g_sim.suspended = 0;
    g_sim.powered = 1;
    g_sim.state = WIFI_STATE_DISCONNECTED;
}
