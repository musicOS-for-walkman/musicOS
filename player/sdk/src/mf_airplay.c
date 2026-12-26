/* frontend/src/mf_airplay.c - AirPlay 2 Sender parser and command wrappers (ADR-0102).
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

void mf__parse_airplay(const JsonVal *root, MfAirplayView *out) {
    if (!root || root->type != JSON_OBJ || !out) return;
    memset(out, 0, sizeof(*out));
    out->present = true;
    out->available = j_bool(root, "available", false);
    mf__json_str(json_get(root, "state"), out->state, sizeof(out->state));
    out->enabled = j_bool(root, "enabled", false);
    out->scanning = j_bool(root, "scanning", false);
    out->connecting = j_bool(root, "connecting", false);
    out->connected = j_bool(root, "connected", false);
    out->streaming = j_bool(root, "streaming", false);
    mf__json_str(json_get(root, "current_id"), out->current_id,
                 sizeof(out->current_id));
    mf__json_str(json_get(root, "current_name"), out->current_name,
                 sizeof(out->current_name));
    mf__json_str(json_get(root, "current_ip"), out->current_ip,
                 sizeof(out->current_ip));
    out->current_port = j_i32(root, "current_port", 0);
    mf__json_str(json_get(root, "codec"), out->codec, sizeof(out->codec));
    out->sample_rate = j_i32(root, "sample_rate", 0);
    out->volume = j_i32(root, "volume", 0);
    mf__json_str(json_get(root, "error"), out->error, sizeof(out->error));

    const JsonVal *devs = json_get(root, "devices");
    if (devs && devs->type == JSON_ARR) {
        int n = 0;
        for (const JsonVal *it = devs->child;
             it && n < MF_MAX_AIRPLAY_DEVICES; it = it->next) {
            if (it->type != JSON_OBJ) continue;
            MfAirplayDevice *dst = &out->devices[n];
            mf__json_str(json_get(it, "id"), dst->id, sizeof(dst->id));
            if (!dst->id[0]) continue;
            mf__json_str(json_get(it, "name"), dst->name, sizeof(dst->name));
            mf__json_str(json_get(it, "ip"), dst->ip, sizeof(dst->ip));
            dst->port = j_i32(it, "port", 7000);
            mf__json_str(json_get(it, "model"), dst->model, sizeof(dst->model));
            dst->acl = j_i32(it, "acl", 0);
            dst->requires_pw = j_bool(it, "requires_pw", false);
            dst->is_airplay2 = j_bool(it, "is_airplay2", true);
            dst->connected = j_bool(it, "connected", false);
            n++;
        }
        out->device_count = n;
    }
}

MfError mf_cmd_airplay_enable(MfClient *mf, bool on, MfOpId *op_out) {
    char extra[32];
    snprintf(extra, sizeof(extra), "{\"on\":%d}", on ? 1 : 0);
    return mf__command(mf, "airplay.enable", extra, op_out);
}

MfError mf_cmd_airplay_scan(MfClient *mf, MfOpId *op_out) {
    return mf__command(mf, "airplay.scan", "{}", op_out);
}

MfError mf_cmd_airplay_connect(MfClient *mf, const char *id, const char *pin,
                               MfOpId *op_out) {
    if (!id || !id[0]) return MF_ERR_INVALID_ARG;
    char extra[256];
    JsonWriter w;
    json_init(&w, extra, sizeof(extra));
    json_obj_open(&w, NULL);
    json_str(&w, "id", id);
    if (pin && pin[0]) json_str(&w, "pin", pin);
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (!doc) {
        memset(extra, 0, sizeof(extra));
        return MF_ERR_PROTOCOL;
    }
    MfError rc = mf__command(mf, "airplay.connect", doc, op_out);
    memset(extra, 0, sizeof(extra));
    return rc;
}

MfError mf_cmd_airplay_disconnect(MfClient *mf, MfOpId *op_out) {
    return mf__command(mf, "airplay.disconnect", "{}", op_out);
}

void mf__apply_airplay_event(MfClient *mf, const JsonVal *data) {
    MfAirplayView *a = &mf->view.airplay;
    a->present = true;
    a->enabled = j_bool(data, "enabled", a->enabled);
    a->connected = j_bool(data, "connected", a->connected);
    a->streaming = j_bool(data, "streaming", a->streaming);
    mf__json_str(json_get(data, "state"), a->state, sizeof(a->state));
    mf__json_str(json_get(data, "current_id"), a->current_id, sizeof(a->current_id));
    mf__json_str(json_get(data, "current_name"), a->current_name, sizeof(a->current_name));
    mf__json_str(json_get(data, "codec"), a->codec, sizeof(a->codec));
    a->sample_rate = j_i32(data, "sample_rate", a->sample_rate);
    mf->view.dirty |= MF_DIRTY_AIRPLAY;
    mf__emit_ext(mf, MF_EXT_AIRPLAY, MF_DIRTY_AIRPLAY);
    mf__request_refresh(mf, MF_REFRESH_AIRPLAY);
}
