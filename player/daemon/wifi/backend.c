/* wifi/backend.c - device CONSYS Wi-Fi worker thread & state machine (ADR-0101).
 *
 * All blocking radio/socket/child-process operations execute inside one worker
 * thread; the daemon main loop and RPC handlers only queue intents or copy
 * the mutex-protected WifiSnapshot.
 */
#define _GNU_SOURCE
#include "daemon/wifi/private.h"

#include "shared/log.h"

#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define WPA_CTRL_SOCK "/run/wpa_supplicant/wlan0"
#define WIFI_CMD_CAP  16

typedef enum {
    WCMD_POWER = 1,
    WCMD_SCAN,
    WCMD_CONNECT,
    WCMD_DISCONNECT,
    WCMD_FORGET,
    WCMD_SSH,
    WCMD_SUSPEND,
    WCMD_RESUME,
} WifiCmdKind;

typedef struct {
    WifiCmdKind kind;
    int flag;
    char ssid[WIFI_SSID_LEN];
    char psk[65]; /* PBKDF2 hex only; wiped right after use, never logged */
} WifiCmd;

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_suspend_cv = PTHREAD_COND_INITIALIZER;
static pthread_t g_thr;
static int g_running = 0;
static int g_stop = 0;
static int g_suspend_done = 0;
static int g_wake_pipe[2] = { -1, -1 };

static WifiPrefs g_prefs;
static WifiSnapshot g_snap;
static WifiCmd g_queue[WIFI_CMD_CAP];
static int g_qhead = 0, g_qtail = 0, g_qcount = 0;

static WifiWpaCtrl *g_ctrl = NULL;
static WifiWpaCtrl *g_mon = NULL;
static char         g_dhcp_ssid[WIFI_SSID_LEN];
static int g_suspended = 0;

static uint64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000);
}

static void wake_worker(void) {
    if (g_wake_pipe[1] >= 0) {
        char b = 1;
        ssize_t r = write(g_wake_pipe[1], &b, 1);
        (void)r;
    }
}

static int queue_push(const WifiCmd *cmd) {
    pthread_mutex_lock(&g_mu);
    if (!g_running || g_qcount >= WIFI_CMD_CAP) {
        pthread_mutex_unlock(&g_mu);
        return -1;
    }
    g_queue[g_qtail] = *cmd;
    g_qtail = (g_qtail + 1) % WIFI_CMD_CAP;
    g_qcount++;
    pthread_mutex_unlock(&g_mu);
    wake_worker();
    return 0;
}

static int queue_pop(WifiCmd *out) {
    pthread_mutex_lock(&g_mu);
    if (g_qcount == 0) {
        pthread_mutex_unlock(&g_mu);
        return 0;
    }
    *out = g_queue[g_qhead];
    memset(&g_queue[g_qhead], 0, sizeof(g_queue[g_qhead]));
    g_qhead = (g_qhead + 1) % WIFI_CMD_CAP;
    g_qcount--;
    pthread_mutex_unlock(&g_mu);
    return 1;
}

static void refresh_saved(void) {
    if (!g_ctrl) return;
    WifiSavedNetwork list[WIFI_MAX_SAVED];
    int count = wifi_wpa_list_networks(g_ctrl, list, WIFI_MAX_SAVED);
    if (count < 0) return;
    pthread_mutex_lock(&g_mu);
    g_snap.saved_count = count;
    if (count > 0) memcpy(g_snap.saved, list, (size_t)count * sizeof(list[0]));
    pthread_mutex_unlock(&g_mu);
}

static void refresh_scan(void) {
    if (!g_ctrl) return;
    WifiSavedNetwork saved[WIFI_MAX_SAVED];
    int saved_n;
    char conn_ssid[WIFI_SSID_LEN];
    pthread_mutex_lock(&g_mu);
    saved_n = g_snap.saved_count;
    if (saved_n > 0)
        memcpy(saved, g_snap.saved, (size_t)saved_n * sizeof(saved[0]));
    snprintf(conn_ssid, sizeof(conn_ssid), "%s", g_snap.ssid);
    pthread_mutex_unlock(&g_mu);

    WifiNetwork nets[WIFI_MAX_NETWORKS];
    int n = wifi_wpa_scan_results(g_ctrl, saved, saved_n, conn_ssid,
                                  nets, WIFI_MAX_NETWORKS);
    if (n < 0) return;
    pthread_mutex_lock(&g_mu);
    g_snap.network_count = n;
    if (n > 0) memcpy(g_snap.networks, nets, (size_t)n * sizeof(nets[0]));
    g_snap.scanning = 0;
    if (g_snap.state == WIFI_STATE_SCANNING)
        g_snap.state = g_snap.connected ? WIFI_STATE_CONNECTED
                                        : WIFI_STATE_DISCONNECTED;
    pthread_mutex_unlock(&g_mu);
}

static void refresh_status(void) {
    if (!g_ctrl) return;
    WifiWpaStatus st;
    if (wifi_wpa_query_status(g_ctrl, &st) != 0) return;

    char ip[WIFI_IP_LEN] = "";
    if (st.completed) (void)wifi_ops_read_ipv4("wlan0", ip, sizeof(ip));

    pthread_mutex_lock(&g_mu);
    snprintf(g_snap.ssid, sizeof(g_snap.ssid), "%s", st.completed ? st.ssid : "");
    snprintf(g_snap.bssid, sizeof(g_snap.bssid), "%s",
             st.completed ? st.bssid : "");
    snprintf(g_snap.ip, sizeof(g_snap.ip), "%s", ip);
    g_snap.freq_mhz = st.completed ? st.freq_mhz : 0;
    g_snap.rssi = st.completed ? st.rssi : 0;
    g_snap.link_speed_mbps = st.completed ? st.link_speed_mbps : 0;
    g_snap.connected = (st.completed && ip[0]) ? 1 : 0;
    if (st.completed) {
        g_snap.state = ip[0] ? WIFI_STATE_CONNECTED : WIFI_STATE_OBTAINING_IP;
        if (ip[0]) g_snap.error[0] = '\0';
    } else if (st.connecting) {
        g_snap.state = WIFI_STATE_CONNECTING;
    } else if (!g_snap.scanning && g_snap.powered) {
        g_snap.state = WIFI_STATE_DISCONNECTED;
    }
    g_snap.ssh_running = wifi_ops_ssh_running();
    g_snap.ssh_has_keys = wifi_ops_ssh_has_keys();
    for (int i = 0; i < g_snap.network_count; i++) {
        WifiNetwork *n = &g_snap.networks[i];
        n->connected = (g_snap.connected && g_snap.ssid[0] &&
                        strcmp(n->ssid, g_snap.ssid) == 0) ? 1 : 0;
        n->saved = 0;
        for (int j = 0; j < g_snap.saved_count; j++) {
            if (strcmp(n->ssid, g_snap.saved[j].ssid) == 0) {
                n->saved = 1;
                break;
            }
        }
    }
    pthread_mutex_unlock(&g_mu);
}

static void do_power_off(void) {
    (void)wifi_ops_ssh_apply(0, 0, NULL, 0);
    wifi_ops_stop_dhcp();
    g_dhcp_ssid[0] = '\0';
    if (g_mon) { wifi_wpa_ctrl_close(g_mon); g_mon = NULL; }
    wifi_ops_stop_wpa(g_ctrl);
    if (g_ctrl) { wifi_wpa_ctrl_close(g_ctrl); g_ctrl = NULL; }
    wifi_ops_radio_off();

    pthread_mutex_lock(&g_mu);
    g_snap.powered = 0;
    g_snap.scanning = 0;
    g_snap.connected = 0;
    g_snap.state = WIFI_STATE_OFF;
    g_snap.ssid[0] = '\0';
    g_snap.bssid[0] = '\0';
    g_snap.ip[0] = '\0';
    g_snap.freq_mhz = 0;
    g_snap.rssi = 0;
    g_snap.link_speed_mbps = 0;
    g_snap.network_count = 0;
    g_snap.ssh_running = 0;
    g_snap.error[0] = '\0';
    pthread_mutex_unlock(&g_mu);
}

static void do_power_on(void) {
    pthread_mutex_lock(&g_mu);
    g_snap.state = WIFI_STATE_STARTING;
    g_snap.powered = 1;
    g_snap.error[0] = '\0';
    pthread_mutex_unlock(&g_mu);

    char conf[256];
    wifi_wpa_conf_path(conf, sizeof(conf));
    if (wifi_ensure_wpa_conf() != 0 || wifi_ops_radio_on() != 0 ||
        wifi_ops_start_wpa(conf) != 0) {
        pthread_mutex_lock(&g_mu);
        g_snap.powered = 0;
        g_snap.state = WIFI_STATE_ERROR;
        snprintf(g_snap.error, sizeof(g_snap.error), "@i18n:WIFI_POWER_ERR");
        pthread_mutex_unlock(&g_mu);
        return;
    }

    g_ctrl = wifi_wpa_ctrl_open(WPA_CTRL_SOCK);
    g_mon = wifi_wpa_ctrl_open(WPA_CTRL_SOCK);
    if (!g_ctrl || !g_mon || wifi_wpa_ctrl_attach(g_mon) != 0) {
        do_power_off();
        pthread_mutex_lock(&g_mu);
        g_snap.state = WIFI_STATE_ERROR;
        snprintf(g_snap.error, sizeof(g_snap.error), "@i18n:WIFI_WPA_ERR");
        pthread_mutex_unlock(&g_mu);
        return;
    }

    char mac[WIFI_MAC_LEN] = "";
    (void)wifi_ops_read_mac("wlan0", mac, sizeof(mac));
    pthread_mutex_lock(&g_mu);
    snprintf(g_snap.mac, sizeof(g_snap.mac), "%s", mac);
    g_snap.state = WIFI_STATE_DISCONNECTED;
    int want_ssh = g_prefs.ssh_enabled;
    pthread_mutex_unlock(&g_mu);

    char ssh_err[160] = "";
    if (want_ssh && wifi_ops_ssh_apply(1, 1, ssh_err, sizeof(ssh_err)) != 0)
        LOG_W("wifi", "ssh start skipped: %s\n", ssh_err);

    refresh_saved();
    refresh_status();
    wifi_wpa_cmd_ok(g_ctrl, "SCAN");
}

static void handle_wpa_event(const char *ev) {
    if (strstr(ev, "CTRL-EVENT-SCAN-RESULTS")) {
        refresh_scan();
    } else if (strstr(ev, "CTRL-EVENT-CONNECTED")) {
        refresh_status();
        char ssid[WIFI_SSID_LEN] = "", ip[WIFI_IP_LEN] = "";
        pthread_mutex_lock(&g_mu);
        snprintf(ssid, sizeof(ssid), "%s", g_snap.ssid);
        snprintf(ip, sizeof(ip), "%s", g_snap.ip);
        pthread_mutex_unlock(&g_mu);
        if (wifi_ops_dhcp_running() && ip[0] && ssid[0] &&
            strcmp(ssid, g_dhcp_ssid) == 0) {
            /* Same-SSID BSSID roam: keep current IPv4 and renew in-place so
             * udhcpc deconfig (ifconfig wlan0 0.0.0.0) never drops active
             * AirPlay / SSH TCP sessions. */
            LOG_I("wifi", "roamed on %s; keeping %s (in-place renew)\n", ssid, ip);
            (void)wifi_ops_renew_dhcp();
        } else {
            LOG_I("wifi", "associated (%s); starting udhcpc\n", ssid[0] ? ssid : "?");
            snprintf(g_dhcp_ssid, sizeof(g_dhcp_ssid), "%s", ssid);
            (void)wifi_ops_start_dhcp();
        }
        refresh_status();
    } else if (strstr(ev, "CTRL-EVENT-DISCONNECTED")) {
        /* Keep udhcpc/IP alive across transient multi-AP roam flaps; an
         * explicit disconnect, power-off, or SSID change handles cleanup. */
        refresh_status();
    } else if (strstr(ev, "CTRL-EVENT-SSID-TEMP-DISABLED")) {
        pthread_mutex_lock(&g_mu);
        snprintf(g_snap.error, sizeof(g_snap.error), "%s",
                 strstr(ev, "WRONG_KEY") ? "@i18n:WIFI_WRONG_KEY" : "@i18n:WIFI_AUTH_FAIL");
        g_snap.state = WIFI_STATE_ERROR;
        pthread_mutex_unlock(&g_mu);
    }
}

static void process_cmd(WifiCmd *cmd) {
    switch (cmd->kind) {
    case WCMD_POWER:
        if (cmd->flag) { if (!g_ctrl) do_power_on(); }
        else do_power_off();
        break;
    case WCMD_SUSPEND:
        if (g_ctrl) do_power_off();
        pthread_mutex_lock(&g_mu);
        g_suspend_done = 1;
        pthread_cond_broadcast(&g_suspend_cv);
        pthread_mutex_unlock(&g_mu);
        break;
    case WCMD_RESUME:
        if (g_suspended && g_prefs.enabled && !g_ctrl) {
            g_suspended = 0;
            do_power_on();
        }
        break;
    case WCMD_SCAN:
        if (g_ctrl) {
            pthread_mutex_lock(&g_mu);
            g_snap.scanning = 1;
            if (!g_snap.connected) g_snap.state = WIFI_STATE_SCANNING;
            pthread_mutex_unlock(&g_mu);
            wifi_wpa_cmd_ok(g_ctrl, "SCAN");
        }
        break;
    case WCMD_CONNECT:
        if (!g_ctrl) do_power_on();
        if (g_ctrl) {
            pthread_mutex_lock(&g_mu);
            g_snap.state = WIFI_STATE_CONNECTING;
            g_snap.error[0] = '\0';
            pthread_mutex_unlock(&g_mu);
            (void)wifi_wpa_connect_network(g_ctrl, cmd->ssid, cmd->psk);
            refresh_saved();
        }
        memset(cmd, 0, sizeof(*cmd));
        break;
    case WCMD_DISCONNECT:
        if (g_ctrl) {
            wifi_wpa_cmd_ok(g_ctrl, "DISCONNECT");
            wifi_ops_stop_dhcp();
            g_dhcp_ssid[0] = '\0';
            refresh_status();
        }
        break;
    case WCMD_FORGET:
        if (g_ctrl && wifi_wpa_forget_network(g_ctrl, cmd->ssid) == 0) {
            refresh_saved();
            refresh_scan();
        }
        break;
    case WCMD_SSH: {
        char err[160] = "";
        int rc = wifi_ops_ssh_apply(cmd->flag, g_ctrl != NULL, err, sizeof(err));
        pthread_mutex_lock(&g_mu);
        g_snap.ssh_running = wifi_ops_ssh_running();
        g_snap.ssh_has_keys = wifi_ops_ssh_has_keys();
        if (rc != 0 && err[0])
            snprintf(g_snap.error, sizeof(g_snap.error), "%s", err);
        pthread_mutex_unlock(&g_mu);
        break;
    }
    }
}

static void *worker_main(void *arg) {
    (void)arg;
    uint64_t last_poll = 0;

    for (;;) {
        WifiCmd cmd;
        while (queue_pop(&cmd)) {
            if (g_stop) break;
            process_cmd(&cmd);
        }
        if (g_stop) break;

        struct pollfd pfds[2];
        int nfds = 0, mon_idx = -1;
        pfds[nfds].fd = g_wake_pipe[0];
        pfds[nfds].events = POLLIN;
        nfds++;
        if (g_mon && wifi_wpa_ctrl_fd(g_mon) >= 0) {
            mon_idx = nfds;
            pfds[nfds].fd = wifi_wpa_ctrl_fd(g_mon);
            pfds[nfds].events = POLLIN;
            nfds++;
        }
        int rc = poll(pfds, (nfds_t)nfds, g_ctrl ? 1500 : 5000);
        if (rc > 0 && (pfds[0].revents & POLLIN)) {
            char drain[32];
            while (read(g_wake_pipe[0], drain, sizeof(drain)) > 0) {}
        }
        if (rc > 0 && mon_idx >= 0 && (pfds[mon_idx].revents & POLLIN)) {
            char ev[1024];
            while (wifi_wpa_ctrl_recv(g_mon, ev, sizeof(ev)) > 0)
                handle_wpa_event(ev);
        }
        uint64_t t = now_ms();
        if (g_ctrl && t - last_poll >= 2000) {
            last_poll = t;
            refresh_status();
        }
    }

    if (g_ctrl) do_power_off();
    pthread_mutex_lock(&g_mu);
    g_suspend_done = 1;
    pthread_cond_broadcast(&g_suspend_cv);
    pthread_mutex_unlock(&g_mu);
    return NULL;
}

int wifi_backend_start(void) {
    pthread_mutex_lock(&g_mu);
    if (g_running) { pthread_mutex_unlock(&g_mu); return 0; }
    memset(&g_snap, 0, sizeof(g_snap));
    wifi_prefs_load(&g_prefs);
    g_snap.available = wifi_ops_available();
    g_snap.keep_awake = g_prefs.keep_awake;
    g_snap.ssh_enabled = g_prefs.ssh_enabled;
    g_snap.ssh_has_keys = wifi_ops_ssh_has_keys();
    g_snap.ssh_running = wifi_ops_ssh_running();
    g_stop = 0;
    if (pipe2(g_wake_pipe, O_NONBLOCK | O_CLOEXEC) != 0) {
        pthread_mutex_unlock(&g_mu);
        return -1;
    }
    g_running = 1;
    if (pthread_create(&g_thr, NULL, worker_main, NULL) != 0) {
        g_running = 0;
        close(g_wake_pipe[0]); close(g_wake_pipe[1]);
        g_wake_pipe[0] = g_wake_pipe[1] = -1;
        pthread_mutex_unlock(&g_mu);
        return -1;
    }
    int auto_on = g_snap.available && g_prefs.enabled;
    pthread_mutex_unlock(&g_mu);

    if (auto_on) {
        WifiCmd cmd = { .kind = WCMD_POWER, .flag = 1 };
        (void)queue_push(&cmd);
    }
    return 0;
}

void wifi_backend_shutdown(void) {
    pthread_mutex_lock(&g_mu);
    if (!g_running) { pthread_mutex_unlock(&g_mu); return; }
    g_stop = 1;
    pthread_mutex_unlock(&g_mu);
    wake_worker();
    pthread_join(g_thr, NULL);
    pthread_mutex_lock(&g_mu);
    g_running = 0;
    if (g_wake_pipe[0] >= 0) close(g_wake_pipe[0]);
    if (g_wake_pipe[1] >= 0) close(g_wake_pipe[1]);
    g_wake_pipe[0] = g_wake_pipe[1] = -1;
    pthread_mutex_unlock(&g_mu);
}

void wifi_backend_snapshot(WifiSnapshot *out) {
    if (!out) return;
    pthread_mutex_lock(&g_mu);
    *out = g_snap;
    pthread_mutex_unlock(&g_mu);
}

int wifi_backend_set_powered(int on) {
    int want = on ? 1 : 0;
    pthread_mutex_lock(&g_mu);
    if (!g_snap.available && want) { pthread_mutex_unlock(&g_mu); return -1; }
    g_prefs.enabled = want;
    (void)wifi_prefs_save(&g_prefs);
    g_suspended = 0;
    pthread_mutex_unlock(&g_mu);
    WifiCmd cmd = { .kind = WCMD_POWER, .flag = want };
    return queue_push(&cmd);
}

int wifi_backend_set_keep_awake(int on) {
    int want = on ? 1 : 0;
    pthread_mutex_lock(&g_mu);
    g_prefs.keep_awake = want;
    g_snap.keep_awake = want;
    (void)wifi_prefs_save(&g_prefs);
    pthread_mutex_unlock(&g_mu);
    return 0;
}

int wifi_backend_set_ssh(int on) {
    int want = on ? 1 : 0;
    pthread_mutex_lock(&g_mu);
    g_prefs.ssh_enabled = want;
    g_snap.ssh_enabled = want;
    (void)wifi_prefs_save(&g_prefs);
    pthread_mutex_unlock(&g_mu);
    WifiCmd cmd = { .kind = WCMD_SSH, .flag = want };
    return queue_push(&cmd);
}

int wifi_backend_request_scan(void) {
    WifiCmd cmd = { .kind = WCMD_SCAN };
    return queue_push(&cmd);
}

int wifi_backend_request_connect(const char *ssid, const char *psk) {
    if (!wifi_ssid_valid(ssid)) return -1;
    WifiCmd cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.kind = WCMD_CONNECT;
    snprintf(cmd.ssid, sizeof(cmd.ssid), "%s", ssid);
    if (psk && psk[0] && wifi_pbkdf2_psk_hex(ssid, psk, cmd.psk) != 0)
        return -1;
    int rc = queue_push(&cmd);
    memset(&cmd, 0, sizeof(cmd));
    return rc;
}

int wifi_backend_request_disconnect(void) {
    WifiCmd cmd = { .kind = WCMD_DISCONNECT };
    return queue_push(&cmd);
}

int wifi_backend_forget(const char *ssid) {
    if (!wifi_ssid_valid(ssid)) return -1;
    WifiCmd cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.kind = WCMD_FORGET;
    snprintf(cmd.ssid, sizeof(cmd.ssid), "%s", ssid);
    return queue_push(&cmd);
}

int wifi_backend_keep_awake_active(void) {
    pthread_mutex_lock(&g_mu);
    int active = g_snap.powered && g_prefs.keep_awake;
    pthread_mutex_unlock(&g_mu);
    return active;
}

void wifi_backend_suspend(void) {
    pthread_mutex_lock(&g_mu);
    int was_on = g_snap.powered && g_running;
    if (was_on) {
        g_suspended = 1;
        g_suspend_done = 0;
    }
    pthread_mutex_unlock(&g_mu);
    if (!was_on) return;

    WifiCmd cmd = { .kind = WCMD_SUSPEND };
    if (queue_push(&cmd) != 0) return;

    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += 5;
    pthread_mutex_lock(&g_mu);
    while (!g_suspend_done && g_running) {
        if (pthread_cond_timedwait(&g_suspend_cv, &g_mu, &ts) != 0) break;
    }
    pthread_mutex_unlock(&g_mu);
}

void wifi_backend_resume(void) {
    pthread_mutex_lock(&g_mu);
    int need = g_suspended && g_prefs.enabled;
    pthread_mutex_unlock(&g_mu);
    if (!need) return;
    WifiCmd cmd = { .kind = WCMD_RESUME };
    (void)queue_push(&cmd);
}
