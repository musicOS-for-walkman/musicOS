/* wifi/wpa_ctrl.c - lightweight AF_UNIX SOCK_DGRAM wpa_supplicant client
 * and high-level command helpers (LIST_NETWORKS, SCAN_RESULTS, STATUS,
 * SIGNAL_POLL, ADD/SET/SELECT/REMOVE_NETWORK).
 */
#define _GNU_SOURCE
#include "daemon/wifi/private.h"

#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

struct WifiWpaCtrl {
    int fd;
    char local_path[108];
    struct sockaddr_un dest;
};

static unsigned g_wpa_ctrl_seq = 0;

WifiWpaCtrl *wifi_wpa_ctrl_open(const char *ctrl_path) {
    if (!ctrl_path || !ctrl_path[0]) return NULL;
    WifiWpaCtrl *c = (WifiWpaCtrl *)calloc(1, sizeof(*c));
    if (!c) return NULL;
    c->fd = socket(PF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (c->fd < 0) {
        free(c);
        return NULL;
    }

    struct sockaddr_un local;
    memset(&local, 0, sizeof(local));
    local.sun_family = AF_UNIX;
    unsigned seq = __sync_add_and_fetch(&g_wpa_ctrl_seq, 1);
    snprintf(c->local_path, sizeof(c->local_path),
             "/tmp/musicos-wpa-%d-%u", (int)getpid(), seq);
    snprintf(local.sun_path, sizeof(local.sun_path), "%s", c->local_path);
    unlink(c->local_path);
    if (bind(c->fd, (struct sockaddr *)&local, sizeof(local)) < 0) {
        close(c->fd);
        free(c);
        return NULL;
    }

    memset(&c->dest, 0, sizeof(c->dest));
    c->dest.sun_family = AF_UNIX;
    snprintf(c->dest.sun_path, sizeof(c->dest.sun_path), "%s", ctrl_path);
    if (connect(c->fd, (struct sockaddr *)&c->dest, sizeof(c->dest)) < 0) {
        close(c->fd);
        unlink(c->local_path);
        free(c);
        return NULL;
    }
    return c;
}

void wifi_wpa_ctrl_close(WifiWpaCtrl *ctrl) {
    if (!ctrl) return;
    if (ctrl->fd >= 0) close(ctrl->fd);
    if (ctrl->local_path[0]) unlink(ctrl->local_path);
    free(ctrl);
}

int wifi_wpa_ctrl_fd(const WifiWpaCtrl *ctrl) {
    return ctrl ? ctrl->fd : -1;
}

int wifi_wpa_ctrl_request(WifiWpaCtrl *ctrl, const char *cmd,
                          char *reply, size_t *reply_len, int timeout_ms) {
    if (!ctrl || ctrl->fd < 0 || !cmd) return -1;
    size_t cmd_len = strlen(cmd);
    if (send(ctrl->fd, cmd, cmd_len, 0) < 0) return -1;

    int remain = timeout_ms > 0 ? timeout_ms : 2000;
    for (;;) {
        struct pollfd pfd = { .fd = ctrl->fd, .events = POLLIN, .revents = 0 };
        int rc = poll(&pfd, 1, remain);
        if (rc < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (rc == 0) return -2;
        char tmp[4096];
        char *dst = reply ? reply : tmp;
        size_t cap = reply && reply_len && *reply_len > 1 ? *reply_len - 1
                                                          : sizeof(tmp) - 1;
        ssize_t n = recv(ctrl->fd, dst, cap, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        dst[n] = '\0';
        if (n > 0 && dst[0] == '<') continue;
        if (reply_len) *reply_len = (size_t)n;
        return 0;
    }
}

int wifi_wpa_ctrl_attach(WifiWpaCtrl *ctrl) {
    char buf[32];
    size_t len = sizeof(buf);
    if (wifi_wpa_ctrl_request(ctrl, "ATTACH", buf, &len, 2000) != 0) return -1;
    return strncmp(buf, "OK", 2) == 0 ? 0 : -1;
}

int wifi_wpa_ctrl_recv(WifiWpaCtrl *ctrl, char *buf, size_t cap) {
    if (!ctrl || ctrl->fd < 0 || !buf || cap < 2) return -1;
    ssize_t n = recv(ctrl->fd, buf, cap - 1, MSG_DONTWAIT);
    if (n <= 0) return -1;
    buf[n] = '\0';
    return (int)n;
}

void wifi_wpa_cmd_ok(WifiWpaCtrl *ctrl, const char *cmd) {
    char rep[64];
    size_t len = sizeof(rep);
    (void)wifi_wpa_ctrl_request(ctrl, cmd, rep, &len, 2000);
}

int wifi_wpa_list_networks(WifiWpaCtrl *ctrl, WifiSavedNetwork *out, int cap) {
    if (!ctrl || !out || cap <= 0) return 0;
    char buf[4096];
    size_t len = sizeof(buf);
    if (wifi_wpa_ctrl_request(ctrl, "LIST_NETWORKS", buf, &len, 2000) != 0)
        return -1;
    int count = 0;
    const char *p = strchr(buf, '\n');
    while (p && *++p && count < cap) {
        const char *end = strchr(p, '\n');
        size_t l = end ? (size_t)(end - p) : strlen(p);
        if (l > 0 && l < 256) {
            char line[256];
            memcpy(line, p, l);
            line[l] = '\0';
            char *t1 = strchr(line, '\t');
            char *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
            if (t1 && t2) {
                *t2 = '\0';
                if (t1[1]) {
                    memset(&out[count], 0, sizeof(out[count]));
                    snprintf(out[count].ssid, sizeof(out[count].ssid),
                             "%s", t1 + 1);
                    out[count].security = WIFI_SEC_WPA2_PSK;
                    out[count].enabled = 1;
                    count++;
                }
            }
        }
        p = end;
    }
    return count;
}

static int find_network_id(WifiWpaCtrl *ctrl, const char *ssid) {
    if (!ctrl || !ssid || !ssid[0]) return -1;
    char buf[4096];
    size_t len = sizeof(buf);
    if (wifi_wpa_ctrl_request(ctrl, "LIST_NETWORKS", buf, &len, 2000) != 0)
        return -1;
    const char *p = strchr(buf, '\n');
    while (p && *++p) {
        const char *end = strchr(p, '\n');
        size_t l = end ? (size_t)(end - p) : strlen(p);
        if (l > 0 && l < 256) {
            char line[256];
            memcpy(line, p, l);
            line[l] = '\0';
            char *t1 = strchr(line, '\t');
            char *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
            if (t1 && t2) {
                *t1 = '\0';
                *t2 = '\0';
                if (strcmp(t1 + 1, ssid) == 0) return atoi(line);
            }
        }
        p = end;
    }
    return -1;
}

int wifi_wpa_scan_results(WifiWpaCtrl *ctrl, const WifiSavedNetwork *saved,
                          int saved_count, const char *conn_ssid,
                          WifiNetwork *out, int cap) {
    if (!ctrl || !out || cap <= 0) return -1;
    char buf[16384];
    size_t len = sizeof(buf);
    if (wifi_wpa_ctrl_request(ctrl, "SCAN_RESULTS", buf, &len, 2000) != 0)
        return -1;
    return wifi_parse_scan_results(buf, saved, saved_count, conn_ssid, out, cap);
}

int wifi_wpa_query_status(WifiWpaCtrl *ctrl, WifiWpaStatus *out) {
    if (!ctrl || !out) return -1;
    memset(out, 0, sizeof(*out));
    char buf[2048];
    size_t len = sizeof(buf);
    if (wifi_wpa_ctrl_request(ctrl, "STATUS", buf, &len, 1500) != 0) return -1;

    char wpa_state[32] = "";
    char *save = NULL;
    for (char *ln = strtok_r(buf, "\n", &save); ln;
         ln = strtok_r(NULL, "\n", &save)) {
        if (strncmp(ln, "wpa_state=", 10) == 0)
            snprintf(wpa_state, sizeof(wpa_state), "%s", ln + 10);
        else if (strncmp(ln, "ssid=", 5) == 0)
            snprintf(out->ssid, sizeof(out->ssid), "%s", ln + 5);
        else if (strncmp(ln, "bssid=", 6) == 0)
            snprintf(out->bssid, sizeof(out->bssid), "%s", ln + 6);
        else if (strncmp(ln, "freq=", 5) == 0)
            out->freq_mhz = atoi(ln + 5);
    }

    out->completed = (strcmp(wpa_state, "COMPLETED") == 0);
    out->connecting = (strcmp(wpa_state, "ASSOCIATING") == 0 ||
                       strcmp(wpa_state, "4WAY_HANDSHAKE") == 0 ||
                       strcmp(wpa_state, "GROUP_HANDSHAKE") == 0 ||
                       strcmp(wpa_state, "AUTHENTICATING") == 0);
    if (out->completed) {
        char sp[512];
        size_t slen = sizeof(sp);
        if (wifi_wpa_ctrl_request(ctrl, "SIGNAL_POLL", sp, &slen, 1000) == 0) {
            char *s2 = NULL;
            for (char *ln = strtok_r(sp, "\n", &s2); ln;
                 ln = strtok_r(NULL, "\n", &s2)) {
                if (strncmp(ln, "RSSI=", 5) == 0)
                    out->rssi = atoi(ln + 5);
                else if (strncmp(ln, "LINKSPEED=", 10) == 0)
                    out->link_speed_mbps = atoi(ln + 10);
            }
        }
    }
    return 0;
}

int wifi_wpa_connect_network(WifiWpaCtrl *ctrl, const char *ssid,
                             const char *psk_hex_or_empty) {
    if (!ctrl || !wifi_ssid_valid(ssid)) return -1;
    int existed = 1;
    int id = find_network_id(ctrl, ssid);
    if (id < 0) {
        existed = 0;
        char rep[64];
        size_t len = sizeof(rep);
        if (wifi_wpa_ctrl_request(ctrl, "ADD_NETWORK", rep, &len, 2000) != 0)
            return -1;
        id = atoi(rep);
        if (id < 0) return -1;
        char hex_ssid[WIFI_SSID_LEN * 2 + 1];
        size_t slen = strlen(ssid);
        static const char hx[] = "0123456789abcdef";
        for (size_t i = 0; i < slen; i++) {
            hex_ssid[i * 2]     = hx[((unsigned char)ssid[i]) >> 4];
            hex_ssid[i * 2 + 1] = hx[((unsigned char)ssid[i]) & 0x0f];
        }
        hex_ssid[slen * 2] = '\0';
        char cmd[256];
        snprintf(cmd, sizeof(cmd), "SET_NETWORK %d ssid %s", id, hex_ssid);
        wifi_wpa_cmd_ok(ctrl, cmd);
    }

    char cmd[256];
    if (psk_hex_or_empty && psk_hex_or_empty[0]) {
        snprintf(cmd, sizeof(cmd), "SET_NETWORK %d key_mgmt WPA-PSK", id);
        wifi_wpa_cmd_ok(ctrl, cmd);
        snprintf(cmd, sizeof(cmd), "SET_NETWORK %d ieee80211w 0", id);
        wifi_wpa_cmd_ok(ctrl, cmd);
        snprintf(cmd, sizeof(cmd), "SET_NETWORK %d psk %s", id,
                 psk_hex_or_empty);
        wifi_wpa_cmd_ok(ctrl, cmd);
        memset(cmd, 0, sizeof(cmd));
    } else if (!existed) {
        snprintf(cmd, sizeof(cmd), "SET_NETWORK %d key_mgmt NONE", id);
        wifi_wpa_cmd_ok(ctrl, cmd);
    }

    snprintf(cmd, sizeof(cmd), "ENABLE_NETWORK %d", id);
    wifi_wpa_cmd_ok(ctrl, cmd);
    snprintf(cmd, sizeof(cmd), "SELECT_NETWORK %d", id);
    wifi_wpa_cmd_ok(ctrl, cmd);
    wifi_wpa_cmd_ok(ctrl, "SAVE_CONFIG");
    char conf[256];
    wifi_wpa_conf_path(conf, sizeof(conf));
    chmod(conf, 0600);
    return 0;
}

int wifi_wpa_forget_network(WifiWpaCtrl *ctrl, const char *ssid) {
    if (!ctrl || !wifi_ssid_valid(ssid)) return -1;
    int id = find_network_id(ctrl, ssid);
    if (id < 0) return -1;
    char cmd[64];
    snprintf(cmd, sizeof(cmd), "REMOVE_NETWORK %d", id);
    wifi_wpa_cmd_ok(ctrl, cmd);
    wifi_wpa_cmd_ok(ctrl, "SAVE_CONFIG");
    char conf[256];
    wifi_wpa_conf_path(conf, sizeof(conf));
    chmod(conf, 0600);
    return 0;
}
