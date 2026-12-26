/* frontend/src/mf_wifi.c - CONSYS Wi-Fi parser and command wrappers (ADR-0101).
 *
 * Kept separate from mf_domains.c / mf_commands_domains.c to stay well under
 * the A10 line limit and preserve A12 symbol hygiene (`mf_*` / `mf__*` only).
 */
#include "mf_internal.h"

#include <stdio.h>
#include <string.h>

static int32_t j_i32(const JsonVal *o, const char *k, int32_t def) {
    return (int32_t)json_int_or(json_get(o, k), def);
}

static bool j_bool(const JsonVal *o, const char *k, bool def) {
    const JsonVal *v = json_get(o, k);
    if (!v) return def;
    if (v->type == JSON_BOOL) return v->bval != 0;
    if (v->type == JSON_NUM) return v->num != 0.0;
    return def;
}

void mf__parse_wifi(const JsonVal *root, MfWifiView *out) {
    if (!root || root->type != JSON_OBJ || !out) return;
    memset(out, 0, sizeof(*out));
    out->present = true;
    out->available = j_bool(root, "available", false);
    mf__json_str(json_get(root, "state"), out->state, sizeof(out->state));
    out->powered = j_bool(root, "powered", false);
    out->scanning = j_bool(root, "scanning", false);
    out->connected = j_bool(root, "connected", false);
    out->keep_awake = j_bool(root, "keep_awake", false);
    out->ssh_enabled = j_bool(root, "ssh_enabled", false);
    out->ssh_running = j_bool(root, "ssh_running", false);
    out->ssh_has_keys = j_bool(root, "ssh_has_keys", false);
    mf__json_str(json_get(root, "ssid"), out->ssid, sizeof(out->ssid));
    mf__json_str(json_get(root, "bssid"), out->bssid, sizeof(out->bssid));
    mf__json_str(json_get(root, "ip"), out->ip, sizeof(out->ip));
    mf__json_str(json_get(root, "mac"), out->mac, sizeof(out->mac));
    out->freq_mhz = j_i32(root, "freq_mhz", 0);
    out->rssi = j_i32(root, "rssi", 0);
    out->link_speed_mbps = j_i32(root, "link_speed_mbps", 0);
    mf__json_str(json_get(root, "error"), out->error, sizeof(out->error));

    const JsonVal *nets = json_get(root, "networks");
    if (nets && nets->type == JSON_ARR) {
        int n = 0;
        for (const JsonVal *it = nets->child;
             it && n < MF_MAX_WIFI_NETWORKS; it = it->next) {
            if (it->type != JSON_OBJ) continue;
            MfWifiNetwork *dst = &out->networks[n];
            mf__json_str(json_get(it, "ssid"), dst->ssid, sizeof(dst->ssid));
            if (!dst->ssid[0]) continue;
            mf__json_str(json_get(it, "bssid"), dst->bssid, sizeof(dst->bssid));
            dst->freq_mhz = j_i32(it, "freq_mhz", 0);
            dst->rssi = j_i32(it, "rssi", 0);
            mf__json_str(json_get(it, "security"), dst->security,
                         sizeof(dst->security));
            dst->supported = j_bool(it, "supported", true);
            dst->saved = j_bool(it, "saved", false);
            dst->connected = j_bool(it, "connected", false);
            n++;
        }
        out->network_count = n;
    }

    const JsonVal *saved = json_get(root, "saved");
    if (saved && saved->type == JSON_ARR) {
        int n = 0;
        for (const JsonVal *it = saved->child;
             it && n < MF_MAX_WIFI_SAVED; it = it->next) {
            if (it->type != JSON_OBJ) continue;
            MfWifiSaved *dst = &out->saved[n];
            mf__json_str(json_get(it, "ssid"), dst->ssid, sizeof(dst->ssid));
            if (!dst->ssid[0]) continue;
            mf__json_str(json_get(it, "security"), dst->security,
                         sizeof(dst->security));
            dst->enabled = j_bool(it, "enabled", true);
            n++;
        }
        out->saved_count = n;
    }
}

MfError mf_cmd_wifi_power(MfClient *mf, bool on, MfOpId *op_out) {
    char extra[32];
    snprintf(extra, sizeof(extra), "{\"on\":%d}", on ? 1 : 0);
    return mf__command(mf, "wifi.power", extra, op_out);
}

MfError mf_cmd_wifi_scan(MfClient *mf, MfOpId *op_out) {
    return mf__command(mf, "wifi.scan", "{}", op_out);
}

MfError mf_cmd_wifi_connect(MfClient *mf, const char *ssid, const char *psk,
                            MfOpId *op_out) {
    if (!ssid || !ssid[0]) return MF_ERR_INVALID_ARG;
    char extra[384];
    JsonWriter w;
    json_init(&w, extra, sizeof(extra));
    json_obj_open(&w, NULL);
    json_str(&w, "ssid", ssid);
    if (psk && psk[0]) json_str(&w, "psk", psk);
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (!doc) {
        memset(extra, 0, sizeof(extra));
        return MF_ERR_PROTOCOL;
    }
    MfError rc = mf__command(mf, "wifi.connect", doc, op_out);
    memset(extra, 0, sizeof(extra));
    return rc;
}

MfError mf_cmd_wifi_disconnect(MfClient *mf, MfOpId *op_out) {
    return mf__command(mf, "wifi.disconnect", "{}", op_out);
}

MfError mf_cmd_wifi_forget(MfClient *mf, const char *ssid, MfOpId *op_out) {
    if (!ssid || !ssid[0]) return MF_ERR_INVALID_ARG;
    char extra[192];
    JsonWriter w;
    json_init(&w, extra, sizeof(extra));
    json_obj_open(&w, NULL);
    json_str(&w, "ssid", ssid);
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (!doc) return MF_ERR_PROTOCOL;
    return mf__command(mf, "wifi.forget", doc, op_out);
}

MfError mf_cmd_wifi_set_keep_awake(MfClient *mf, bool on, MfOpId *op_out) {
    char extra[48];
    snprintf(extra, sizeof(extra), "{\"keep_awake\":%d}", on ? 1 : 0);
    return mf__command(mf, "wifi.config", extra, op_out);
}

MfError mf_cmd_wifi_set_ssh(MfClient *mf, bool on, MfOpId *op_out) {
    char extra[48];
    snprintf(extra, sizeof(extra), "{\"ssh_enabled\":%d}", on ? 1 : 0);
    return mf__command(mf, "wifi.config", extra, op_out);
}
