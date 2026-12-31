/* daemon/rpc/rpc_dsp.c - Generic DSP provider control over JSON-RPC v2 (RFC-0004).
 *
 * Non-blocking control-plane adapter over daemon/dsp/dsp.h: every handler runs
 * strictly within the <= 25 ms control-loop budget and delegates child startup,
 * IPC, and session management asynchronously to dsp_supervisor.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "daemon/rpc/rpc_internal.h"
#include "daemon/dsp/dsp.h"
#include "daemon/dsp/dsp_addon.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DSP_RPC_DOC_CAP 32768u

static void fail(const char **code, const char **msg, const char *c,
                 const char *m) {
    if (code) *code = c;
    if (msg) *msg = m;
}

static const char *param_type_name(DspParamType t) {
    switch (t) {
    case DSP_PARAM_BOOL:  return "bool";
    case DSP_PARAM_INT:   return "int";
    case DSP_PARAM_FLOAT: return "float";
    case DSP_PARAM_ENUM:  return "enum";
    default:              return "int";
    }
}

static void write_dsp_snapshot(JsonWriter *w, const DspSnapshot *s) {
    json_obj_open(w, NULL);
    json_bool(w, "available", s->available ? 1 : 0);
    json_bool(w, "enabled", s->enabled ? 1 : 0);
    json_str(w, "selected_provider", s->selected_provider);
    json_str(w, "active_provider", s->active_provider);
    json_str(w, "state", dsp_state_name(s->state));
    json_str(w, "bypass_reason", s->bypass_reason);
    json_int(w, "latency_frames", (long long)s->latency_frames);
    double lat_ms = (s->out_rate > 0)
        ? ((double)s->latency_frames * 1000.0 / (double)s->out_rate)
        : 0.0;
    json_num(w, "latency_ms", lat_ms);
    json_int(w, "in_rate", s->in_rate);
    json_int(w, "out_rate", s->out_rate);
    json_int(w, "stream_channels", s->stream_channels);
    json_num(w, "headroom_db", (double)s->headroom_db);
    json_str(w, "error", s->error);

    json_arr_open(w, "providers");
    for (int i = 0; i < s->provider_count && i < DSP_MAX_PROVIDERS; i++) {
        const DspProviderInfo *p = &s->providers[i];
        json_obj_open(w, NULL);
        json_str(w, "id", p->id);
        json_str(w, "name", p->name);
        json_str(w, "version", p->version);
        json_str(w, "vendor", p->vendor);
        json_bool(w, "is_addon", p->is_addon ? 1 : 0);
        json_bool(w, "probed", p->probed ? 1 : 0);

        json_arr_open(w, "effects");
        for (int j = 0; j < p->effect_count && j < DSP_MAX_EFFECTS; j++) {
            const DspEffectItem *e = &p->effects[j];
            json_obj_open(w, NULL);
            json_str(w, "id", e->id);
            json_str(w, "title", e->title);
            json_str(w, "description", e->description);
            json_str(w, "group", e->group);
            json_bool(w, "enabled", e->enabled ? 1 : 0);
            json_bool(w, "default_enabled", e->default_enabled ? 1 : 0);
            json_bool(w, "changes_output_rate", e->changes_output_rate ? 1 : 0);
            json_str(w, "effective_state", e->effective_state);
            json_str(w, "bypass_reason", e->bypass_reason);
            json_num(w, "headroom_db", (double)e->headroom_db);

            json_arr_open(w, "params");
            for (int k = 0; k < e->param_count && k < DSP_MAX_PARAMS; k++) {
                const DspParamItem *pm = &e->params[k];
                json_obj_open(w, NULL);
                json_str(w, "key", pm->key);
                json_str(w, "title", pm->title);
                if (pm->unit[0]) json_str(w, "unit", pm->unit);
                if (pm->group[0]) json_str(w, "group", pm->group);
                json_str(w, "type", param_type_name(pm->type));
                if (pm->type == DSP_PARAM_BOOL) {
                    json_bool(w, "default", pm->default_num != 0.0 ? 1 : 0);
                    json_bool(w, "value", pm->val_num != 0.0 ? 1 : 0);
                } else if (pm->type == DSP_PARAM_INT) {
                    json_int(w, "default", (long long)llround(pm->default_num));
                    json_int(w, "value", (long long)llround(pm->val_num));
                    json_int(w, "min", (long long)llround(pm->min_val));
                    json_int(w, "max", (long long)llround(pm->max_val));
                    json_int(w, "step", (long long)llround(pm->step_val));
                } else if (pm->type == DSP_PARAM_FLOAT) {
                    json_num(w, "default", pm->default_num);
                    json_num(w, "value", pm->val_num);
                    json_num(w, "min", pm->min_val);
                    json_num(w, "max", pm->max_val);
                    json_num(w, "step", pm->step_val);
                } else if (pm->type == DSP_PARAM_ENUM) {
                    json_str(w, "default", pm->default_str);
                    json_str(w, "value", pm->val_str);
                    json_arr_open(w, "values");
                    for (int m = 0; m < pm->enum_count && m < DSP_MAX_ENUM; m++)
                        json_str(w, NULL, pm->enum_values[m]);
                    json_arr_close(w);
                    json_arr_open(w, "labels");
                    for (int m = 0; m < pm->enum_count && m < DSP_MAX_ENUM; m++)
                        json_str(w, NULL, pm->enum_labels[m]);
                    json_arr_close(w);
                }
                json_obj_close(w);
            }
            json_arr_close(w);
            json_obj_close(w);
        }
        json_arr_close(w);
        json_obj_close(w);
    }
    json_arr_close(w);

    json_obj_open(w, "routes");
    json_bool(w, "mix", s->extra_routes.mix ? 1 : 0);
    json_bool(w, "usbdac", s->extra_routes.usbdac ? 1 : 0);
    json_bool(w, "btsink", s->extra_routes.btsink ? 1 : 0);
    json_obj_close(w);

    DspAddonSnapshot as;
    dsp_addon_snapshot(&as);
    json_obj_open(w, "addon");
    json_str(w, "pending", dsp_addon_action_name(as.pending));
    json_str(w, "provider_id", as.provider_id);
    json_str(w, "file", as.file);
    json_int(w, "size", (long long)as.size);
    json_bool(w, "busy", as.busy ? 1 : 0);
    json_str(w, "result", as.result);
    json_int(w, "result_seq", as.result_seq);
    json_str(w, "error", as.error);
    json_obj_close(w);

    json_obj_close(w);
}

void rpc_dsp_emit_changed(RpcServer *srv) {
    if (!srv) return;
    DspSnapshot *snap = calloc(1, sizeof(*snap));
    char *buf = malloc(DSP_RPC_DOC_CAP);
    if (!snap || !buf) {
        free(snap);
        free(buf);
        return;
    }
    dsp_get_snapshot(snap);
    JsonWriter w;
    json_init(&w, buf, DSP_RPC_DOC_CAP);
    write_dsp_snapshot(&w, snap);
    const char *doc = json_done(&w);
    if (doc) rpc_server_emit(srv, "dsp.changed", doc);
    free(buf);
    free(snap);
}

static int reply_snapshot(RpcServer *srv, JsonWriter *out, int emit_changed) {
    DspSnapshot *snap = calloc(1, sizeof(*snap));
    if (!snap) return -1;
    dsp_get_snapshot(snap);
    write_dsp_snapshot(out, snap);
    free(snap);
    if (emit_changed) rpc_dsp_emit_changed(srv);
    return 0;
}

static int m_dsp_get(RpcServer *srv, RpcClient *c, const JsonVal *params,
                     JsonWriter *out, const char **code, const char **msg) {
    (void)c; (void)params;
    if (reply_snapshot(srv, out, 0) != 0) {
        fail(code, msg, "INTERNAL", "out of memory");
        return -1;
    }
    return 0;
}

static int m_dsp_set_enabled(RpcServer *srv, RpcClient *c, const JsonVal *params,
                             JsonWriter *out, const char **code, const char **msg) {
    (void)c;
    const JsonVal *v = params ? json_get(params, "enabled") : NULL;
    if (!v || (v->type != JSON_BOOL && v->type != JSON_NUM)) {
        fail(code, msg, "BAD_PARAMS", "enabled (bool or 0/1) is required");
        return -1;
    }
    int en = (v->type == JSON_BOOL) ? (v->bval ? 1 : 0) : (v->num != 0.0 ? 1 : 0);
    int rc = dsp_set_enabled(en);
    if (rc == -ENOSYS) {
        fail(code, msg, "NOT_SUPPORTED", "DSP providers unavailable on this target");
        return -1;
    }
    if (rc != 0) {
        fail(code, msg, "INTERNAL", "cannot change DSP enabled state");
        return -1;
    }
    return reply_snapshot(srv, out, 1);
}

static int m_dsp_select(RpcServer *srv, RpcClient *c, const JsonVal *params,
                        JsonWriter *out, const char **code, const char **msg) {
    (void)c;
    char pid[48] = { 0 };
    if (!json_str_to(params ? json_get(params, "provider_id") : NULL, pid, sizeof(pid)) ||
        !pid[0]) {
        fail(code, msg, "BAD_PARAMS", "provider_id is required");
        return -1;
    }
    int rc = dsp_select_provider(pid);
    if (rc == -ENOSYS) {
        fail(code, msg, "NOT_SUPPORTED", "DSP providers unavailable on this target");
        return -1;
    }
    if (rc == -EINVAL) {
        fail(code, msg, "BAD_PARAMS", "invalid provider_id");
        return -1;
    }
    if (rc == -ENOENT) {
        fail(code, msg, "NOT_FOUND", "DSP provider not found");
        return -1;
    }
    return reply_snapshot(srv, out, 1);
}

static int serialize_params_obj(const JsonVal *obj, char *buf, size_t cap) {
    if (!obj || obj->type != JSON_OBJ) return -1;
    JsonWriter w;
    json_init(&w, buf, cap);
    json_obj_open(&w, NULL);
    for (const JsonVal *kv = obj->child; kv; kv = kv->next) {
        if (!kv->key || kv->key_len == 0 || kv->key_len >= 49) return -1;
        char k[49];
        memcpy(k, kv->key, kv->key_len);
        k[kv->key_len] = '\0';
        if (kv->type == JSON_BOOL) {
            json_bool(&w, k, kv->bval ? 1 : 0);
        } else if (kv->type == JSON_NUM) {
            json_num(&w, k, kv->num);
        } else if (kv->type == JSON_STR) {
            char sv[128] = { 0 };
            if (!json_str_to(kv, sv, sizeof(sv))) return -1;
            json_str(&w, k, sv);
        } else {
            return -1;
        }
    }
    json_obj_close(&w);
    return json_done(&w) ? 0 : -1;
}

static int m_dsp_set_effect(RpcServer *srv, RpcClient *c, const JsonVal *params,
                            JsonWriter *out, const char **code, const char **msg) {
    (void)c;
    char pid[48] = { 0 }, eid[48] = { 0 };
    if (params) (void)json_str_to(json_get(params, "provider_id"), pid, sizeof(pid));
    if (!json_str_to(params ? json_get(params, "effect_id") : NULL, eid, sizeof(eid)) ||
        !eid[0]) {
        fail(code, msg, "BAD_PARAMS", "effect_id is required");
        return -1;
    }

    int has_en = 0, en = 0;
    const JsonVal *ev = json_get(params, "enabled");
    if (ev) {
        if (ev->type == JSON_BOOL) { has_en = 1; en = ev->bval ? 1 : 0; }
        else if (ev->type == JSON_NUM) { has_en = 1; en = (ev->num != 0.0) ? 1 : 0; }
        else { fail(code, msg, "BAD_PARAMS", "enabled must be bool or 0/1"); return -1; }
    }

    char pbuf[2048] = { 0 };
    const char *pjson = NULL;
    const JsonVal *pv = json_get(params, "params");
    if (pv) {
        if (serialize_params_obj(pv, pbuf, sizeof(pbuf)) != 0) {
            fail(code, msg, "BAD_PARAMS", "params must be a flat object of scalar values");
            return -1;
        }
        pjson = pbuf;
    }
    if (!has_en && !pjson) {
        fail(code, msg, "BAD_PARAMS", "enabled or params is required");
        return -1;
    }

    int rc = dsp_set_effect(pid[0] ? pid : NULL, eid, has_en, en, pjson);
    if (rc == -ENOSYS) {
        fail(code, msg, "NOT_SUPPORTED", "DSP providers unavailable on this target");
        return -1;
    }
    if (rc == -ENOENT) {
        fail(code, msg, "NOT_FOUND", "DSP provider or effect not found");
        return -1;
    }
    if (rc != 0) {
        fail(code, msg, "BAD_PARAMS", "invalid effect parameter key or value");
        return -1;
    }
    return reply_snapshot(srv, out, 1);
}

static int m_dsp_reset(RpcServer *srv, RpcClient *c, const JsonVal *params,
                       JsonWriter *out, const char **code, const char **msg) {
    (void)c;
    char pid[48] = { 0 }, eid[48] = { 0 };
    if (params) {
        (void)json_str_to(json_get(params, "provider_id"), pid, sizeof(pid));
        (void)json_str_to(json_get(params, "effect_id"), eid, sizeof(eid));
    }
    int rc = dsp_reset_provider(pid[0] ? pid : NULL, eid[0] ? eid : NULL);
    if (rc == -ENOSYS) {
        fail(code, msg, "NOT_SUPPORTED", "DSP providers unavailable on this target");
        return -1;
    }
    if (rc == -ENOENT) {
        fail(code, msg, "NOT_FOUND", "DSP provider not found");
        return -1;
    }
    if (rc != 0) {
        fail(code, msg, "BAD_PARAMS", "cannot reset DSP provider");
        return -1;
    }
    return reply_snapshot(srv, out, 1);
}

static char g_dsp_addon_err[160];

static int m_dsp_addon_decide(RpcServer *srv, RpcClient *c, const JsonVal *params,
                              JsonWriter *out, const char **code, const char **msg) {
    if (!c || (c->role != RPC_ROLE_PRIMARY && c->role != RPC_ROLE_CONTROLLER)) {
        fail(code, msg, "ROLE_TAKEN",
             "addon confirmation restricted to primary or controller");
        return -1;
    }
    char pid[48] = "", act_str[16] = "";
    DspAddonAction act = DSP_ADDON_NONE;
    if (!params ||
        !json_str_to(json_get(params, "provider_id"), pid, sizeof(pid)) || !pid[0]) {
        fail(code, msg, "BAD_PARAMS", "provider_id is required");
        return -1;
    }
    if (!json_str_to(json_get(params, "action"), act_str, sizeof(act_str)) ||
        dsp_addon_action_parse(act_str, &act) != 0) {
        fail(code, msg, "BAD_PARAMS", "action must be install or remove");
        return -1;
    }
    const JsonVal *cv = json_get(params, "confirm");
    if (!cv || (cv->type != JSON_BOOL && cv->type != JSON_NUM)) {
        fail(code, msg, "BAD_PARAMS", "confirm boolean is required");
        return -1;
    }
    int confirm = (cv->type == JSON_BOOL ? cv->bval : cv->num != 0.0) ? 1 : 0;

    int rc = dsp_addon_decide(pid, act, confirm, g_dsp_addon_err, sizeof(g_dsp_addon_err));
    if (rc != 0) {
        const char *ec = rc == -EBUSY  ? "BUSY"
                       : rc == -ENOENT ? "NOT_FOUND"
                       : rc == -EINVAL ? "BAD_PARAMS"
                                       : "IO_ERROR";
        fail(code, msg, ec,
             g_dsp_addon_err[0] ? g_dsp_addon_err : "DSP addon decision failed");
        return -1;
    }
    return reply_snapshot(srv, out, 1);
}

static int m_dsp_addon_remove(RpcServer *srv, RpcClient *c, const JsonVal *params,
                              JsonWriter *out, const char **code, const char **msg) {
    if (!c || (c->role != RPC_ROLE_PRIMARY && c->role != RPC_ROLE_CONTROLLER)) {
        fail(code, msg, "ROLE_TAKEN",
             "addon removal restricted to primary or controller");
        return -1;
    }
    char pid[48] = "";
    if (!params ||
        !json_str_to(json_get(params, "provider_id"), pid, sizeof(pid)) || !pid[0]) {
        fail(code, msg, "BAD_PARAMS", "provider_id is required");
        return -1;
    }
    int rc = dsp_addon_remove_installed(pid, g_dsp_addon_err, sizeof(g_dsp_addon_err));
    if (rc != 0) {
        const char *ec = rc == -EBUSY  ? "BUSY"
                       : rc == -ENOENT ? "NOT_FOUND"
                       : rc == -EINVAL ? "BAD_PARAMS"
                                       : "IO_ERROR";
        fail(code, msg, ec,
             g_dsp_addon_err[0] ? g_dsp_addon_err : "DSP addon removal failed");
        return -1;
    }
    return reply_snapshot(srv, out, 1);
}

static int parse_opt_bool(const JsonVal *obj, const char *key, int *has_out, int *val_out) {
    const JsonVal *v = obj ? json_get(obj, key) : NULL;
    if (!v) return 0;
    if (v->type == JSON_BOOL) { *has_out = 1; *val_out = v->bval ? 1 : 0; return 0; }
    if (v->type == JSON_NUM) { *has_out = 1; *val_out = (v->num != 0.0) ? 1 : 0; return 0; }
    return -1;
}

static int m_dsp_set_routes(RpcServer *srv, RpcClient *c, const JsonVal *params,
                            JsonWriter *out, const char **code, const char **msg) {
    (void)c;
    int hm = 0, m = 0, hu = 0, u = 0, hb = 0, b = 0;
    if (!params ||
        parse_opt_bool(params, "mix", &hm, &m) != 0 ||
        parse_opt_bool(params, "usbdac", &hu, &u) != 0 ||
        parse_opt_bool(params, "btsink", &hb, &b) != 0 ||
        (!hm && !hu && !hb)) {
        fail(code, msg, "BAD_PARAMS", "at least one boolean route (mix, usbdac, btsink) is required");
        return -1;
    }
    int rc = dsp_set_extra_routes(hm, m, hu, u, hb, b);
    if (rc == -ENOSYS) {
        fail(code, msg, "NOT_SUPPORTED", "DSP providers unavailable on this target");
        return -1;
    }
    if (rc != 0) {
        fail(code, msg, "BAD_PARAMS", "cannot update DSP extra routes");
        return -1;
    }
    return reply_snapshot(srv, out, 1);
}

const RpcMethod rpc_dsp_methods[] = {
    { "dsp.get",          m_dsp_get },
    { "dsp.set_enabled",  m_dsp_set_enabled },
    { "dsp.select",       m_dsp_select },
    { "dsp.set_effect",   m_dsp_set_effect },
    { "dsp.reset",        m_dsp_reset },
    { "dsp.set_routes",   m_dsp_set_routes },
    { "dsp.addon_decide", m_dsp_addon_decide },
    { "dsp.addon_remove", m_dsp_addon_remove },
    { NULL, NULL },
};
