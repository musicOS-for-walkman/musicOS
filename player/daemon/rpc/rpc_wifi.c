/* rpc/rpc_wifi.c - CONSYS Wi-Fi & wireless SSH control over JSON-RPC (ADR-0101).
 *
 * The daemon owns /dev/wmtWifi, wpa_supplicant, udhcpc and musicos-ssh;
 * frontends render WifiSnapshot and send intents without ever touching system
 * sockets or seeing saved PSKs.
 */
#define _GNU_SOURCE
#include "daemon/rpc/rpc_internal.h"
#include "daemon/wifi/backend.h"

#include <stdio.h>
#include <string.h>

static void fail(const char **code, const char **msg, const char *c,
                 const char *m) {
    if (code) *code = c;
    if (msg) *msg = m;
}

static void write_snapshot(JsonWriter *out, const WifiSnapshot *s) {
    json_obj_open(out, NULL);
    json_int(out, "available", s->available);
    json_str(out, "state", wifi_state_name(s->state));
    json_int(out, "powered", s->powered);
    json_int(out, "scanning", s->scanning);
    json_int(out, "connected", s->connected);
    json_int(out, "keep_awake", s->keep_awake);
    json_int(out, "ssh_enabled", s->ssh_enabled);
    json_int(out, "ssh_running", s->ssh_running);
    json_int(out, "ssh_has_keys", s->ssh_has_keys);
    json_str(out, "ssid", s->ssid);
    json_str(out, "bssid", s->bssid);
    json_str(out, "ip", s->ip);
    json_str(out, "mac", s->mac);
    json_int(out, "freq_mhz", s->freq_mhz);
    json_int(out, "rssi", s->rssi);
    json_int(out, "link_speed_mbps", s->link_speed_mbps);
    json_str(out, "error", s->error);

    json_arr_open(out, "networks");
    for (int i = 0; i < s->network_count && i < WIFI_MAX_NETWORKS; i++) {
        const WifiNetwork *n = &s->networks[i];
        json_obj_open(out, NULL);
        json_str(out, "ssid", n->ssid);
        json_str(out, "bssid", n->bssid);
        json_int(out, "freq_mhz", n->freq_mhz);
        json_int(out, "rssi", n->rssi);
        json_str(out, "security", wifi_security_name(n->security));
        json_int(out, "supported", n->supported);
        json_int(out, "saved", n->saved);
        json_int(out, "connected", n->connected);
        json_obj_close(out);
    }
    json_arr_close(out);

    json_arr_open(out, "saved");
    for (int i = 0; i < s->saved_count && i < WIFI_MAX_SAVED; i++) {
        const WifiSavedNetwork *sv = &s->saved[i];
        json_obj_open(out, NULL);
        json_str(out, "ssid", sv->ssid);
        json_str(out, "security", wifi_security_name(sv->security));
        json_int(out, "enabled", sv->enabled);
        json_obj_close(out);
    }
    json_arr_close(out);
    json_obj_close(out);
}

static int m_wifi_get(RpcServer *srv, RpcClient *c, const JsonVal *params,
                      JsonWriter *out, const char **code, const char **msg) {
    (void)srv; (void)c; (void)params; (void)code; (void)msg;
    WifiSnapshot snap;
    memset(&snap, 0, sizeof(snap));
    wifi_backend_snapshot(&snap);
    write_snapshot(out, &snap);
    return 0;
}

static int m_wifi_power(RpcServer *srv, RpcClient *c, const JsonVal *params,
                        JsonWriter *out, const char **code, const char **msg) {
    (void)srv; (void)c;
    const JsonVal *v = params ? json_get(params, "on") : NULL;
    if (!v) {
        fail(code, msg, "BAD_PARAMS", "on is required");
        return -1;
    }
    int on = (int)json_int_or(v, 0) ? 1 : 0;
    if (wifi_backend_start() < 0 || wifi_backend_set_powered(on) < 0) {
        fail(code, msg, "IO_ERROR", "cannot change Wi-Fi power");
        return -1;
    }
    WifiSnapshot snap;
    memset(&snap, 0, sizeof(snap));
    wifi_backend_snapshot(&snap);
    write_snapshot(out, &snap);
    return 0;
}

static int m_wifi_scan(RpcServer *srv, RpcClient *c, const JsonVal *params,
                       JsonWriter *out, const char **code, const char **msg) {
    (void)srv; (void)c; (void)params;
    if (wifi_backend_request_scan() != 0) {
        fail(code, msg, "BUSY", "Wi-Fi scan rejected");
        return -1;
    }
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_obj_close(out);
    return 0;
}

static int m_wifi_connect(RpcServer *srv, RpcClient *c, const JsonVal *params,
                          JsonWriter *out, const char **code,
                          const char **msg) {
    (void)srv; (void)c;
    char ssid[WIFI_SSID_LEN];
    char psk[128];
    ssid[0] = '\0';
    psk[0] = '\0';
    if (!json_str_to(params ? json_get(params, "ssid") : NULL, ssid,
                     sizeof(ssid)) || !ssid[0]) {
        fail(code, msg, "BAD_PARAMS", "ssid is required");
        return -1;
    }
    (void)json_str_to(params ? json_get(params, "psk") : NULL, psk,
                      sizeof(psk));
    int rc = wifi_backend_request_connect(ssid, psk[0] ? psk : NULL);
    memset(psk, 0, sizeof(psk));
    if (rc != 0) {
        fail(code, msg, "BAD_PARAMS", "connect request rejected");
        return -1;
    }
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_str(out, "ssid", ssid);
    json_obj_close(out);
    return 0;
}

static int m_wifi_disconnect(RpcServer *srv, RpcClient *c,
                             const JsonVal *params, JsonWriter *out,
                             const char **code, const char **msg) {
    (void)srv; (void)c; (void)params;
    if (wifi_backend_request_disconnect() != 0) {
        fail(code, msg, "BUSY", "disconnect request rejected");
        return -1;
    }
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_obj_close(out);
    return 0;
}

static int m_wifi_forget(RpcServer *srv, RpcClient *c, const JsonVal *params,
                         JsonWriter *out, const char **code, const char **msg) {
    (void)srv; (void)c;
    char ssid[WIFI_SSID_LEN];
    if (!json_str_to(params ? json_get(params, "ssid") : NULL, ssid,
                     sizeof(ssid)) || !ssid[0]) {
        fail(code, msg, "BAD_PARAMS", "ssid is required");
        return -1;
    }
    if (wifi_backend_forget(ssid) != 0) {
        fail(code, msg, "BAD_PARAMS", "forget request rejected");
        return -1;
    }
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_str(out, "ssid", ssid);
    json_obj_close(out);
    return 0;
}

static int m_wifi_config(RpcServer *srv, RpcClient *c, const JsonVal *params,
                         JsonWriter *out, const char **code, const char **msg) {
    (void)srv; (void)c;
    if (!params) {
        fail(code, msg, "BAD_PARAMS", "keep_awake or ssh_enabled is required");
        return -1;
    }
    const JsonVal *ka = json_get(params, "keep_awake");
    const JsonVal *ssh = json_get(params, "ssh_enabled");
    if (!ka && !ssh) {
        fail(code, msg, "BAD_PARAMS", "keep_awake or ssh_enabled is required");
        return -1;
    }
    if (ka) (void)wifi_backend_set_keep_awake((int)json_int_or(ka, 0));
    if (ssh) (void)wifi_backend_set_ssh((int)json_int_or(ssh, 0));
    WifiSnapshot snap;
    memset(&snap, 0, sizeof(snap));
    wifi_backend_snapshot(&snap);
    write_snapshot(out, &snap);
    return 0;
}

const RpcMethod rpc_wifi_methods[] = {
    { "wifi.get",        m_wifi_get },
    { "wifi.power",      m_wifi_power },
    { "wifi.scan",       m_wifi_scan },
    { "wifi.connect",    m_wifi_connect },
    { "wifi.disconnect", m_wifi_disconnect },
    { "wifi.forget",     m_wifi_forget },
    { "wifi.config",     m_wifi_config },
    { NULL, NULL },
};
