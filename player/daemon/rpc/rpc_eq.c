/* core/rpc_eq.c - the hardware EQ over the control plane (ADR-0098 Phase 2b).
 *
 * The daemon owns the tone RAM; a frontend reads the curve, edits bands and
 * asks for an apply.  Curves are validated by the same eq_model limits the
 * page used, so a client cannot push coefficients the hardware cannot encode.
 */
#define _GNU_SOURCE
#include "daemon/rpc/rpc_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "daemon/core/eq_service.h"
#include "shared/eq_profile.h"
#include "shared/pathcfg.h"

/* The apply error text is a handler-local buffer; keep a stable copy so the
 * RPC layer can still read it after the handler returns. */
static char g_err_msg[192];

/* Single in-flight async RPC operation for eq.apply / eq.restore. */
static int g_eq_op_active;
static unsigned g_eq_op_seq;
static char g_eq_op[40];

static void fail(const char **code, const char **msg, const char *c,
                 const char *m) {
    if (code) *code = c;
    if (msg) *msg = m;
}

static const char *type_name(EqType t) {
    switch (t) {
    case EQ_TYPE_PK: return "peak";
    case EQ_TYPE_LS: return "low_shelf";
    case EQ_TYPE_HS: return "high_shelf";
    case EQ_TYPE_NOTCH: return "notch";
    case EQ_TYPE_AP: return "all_pass";
    default: return "peak";
    }
}

static EqType type_from_name(const char *name) {
    if (name && !strcmp(name, "low_shelf")) return EQ_TYPE_LS;
    if (name && !strcmp(name, "high_shelf")) return EQ_TYPE_HS;
    if (name && !strcmp(name, "notch")) return EQ_TYPE_NOTCH;
    if (name && !strcmp(name, "all_pass")) return EQ_TYPE_AP;
    return EQ_TYPE_PK;
}

static void eq_profile_dir(char *out, size_t cap) {
    const char *env = getenv("MUSICOS_EQ_DIR");
    if (env && env[0]) snprintf(out, cap, "%s", env);
    else snprintf(out, cap, "%s/eq", music_config_dir());
}

static void write_eq_state(JsonWriter *out) {
    EqState st;
    char msg[192] = "";
    char dir[512] = "";
    char active_id[16] = "";
    char active_name[EQ_PROFILE_NAME_MAX + 1] = "";
    core_eq_get_state(&st);
    core_eq_message(msg, sizeof(msg));
    eq_profile_dir(dir, sizeof(dir));
    (void)eq_profile_store_active_load(dir, active_id, sizeof(active_id),
                                       active_name, sizeof(active_name));
    json_obj_open(out, NULL);
    json_bool(out, "available", core_eq_available() != 0);
    json_int(out, "state", core_eq_state());
    json_str(out, "message", msg);
    json_bool(out, "has_stock", core_eq_has_stock() != 0);
    json_num(out, "applied_comp_db", core_eq_applied_comp_db());
    json_int(out, "family", core_eq_family());
    json_int(out, "view", (int)st.view);
    json_int(out, "preamp_auto", st.preamp_auto);
    json_num(out, "preamp_db", st.preamp_manual);
    json_int(out, "dirty", st.dirty);
    json_str(out, "active_profile_id", active_id);
    json_str(out, "active_profile_name", active_name);
    json_arr_open(out, "bands");
    for (int i = 0; i < EQ_BANDS; i++) {
        const EqBand *b = &st.band[i];
        json_obj_open(out, NULL);
        json_int(out, "index", i);
        json_str(out, "type", type_name(b->type));
        json_num(out, "fc", b->fc);
        json_num(out, "q", b->q);
        json_num(out, "gain", b->gain);
        json_int(out, "on", b->on);
        json_obj_close(out);
    }
    json_arr_close(out);
    json_obj_close(out);
}

static void emit_eq_changed(RpcServer *srv) {
    if (!srv) return;
    char buf[1536];
    JsonWriter w;
    json_init(&w, buf, sizeof(buf));
    write_eq_state(&w);
    const char *doc = json_done(&w);
    if (doc) rpc_server_emit(srv, "eq.changed", doc);
}

static int m_eq_get(RpcServer *srv, RpcClient *c, const JsonVal *params,
                    JsonWriter *out, const char **code, const char **msg) {
    (void)srv; (void)c; (void)params; (void)code; (void)msg;
    write_eq_state(out);
    return 0;
}

static int m_eq_set_band(RpcServer *srv, RpcClient *c, const JsonVal *params,
                         JsonWriter *out, const char **code,
                         const char **msg) {
    (void)c;
    long long idx = json_int_or(params ? json_get(params, "index") : NULL, -1);
    if (idx < 0 || idx >= EQ_BANDS) {
        fail(code, msg, "BAD_PARAMS", "index is required");
        return -1;
    }
    EqState st;
    core_eq_get_state(&st);
    EqBand band = st.band[idx];
    const JsonVal *v;
    if ((v = params ? json_get(params, "type") : NULL)) {
        char name[16];
        if (json_str_to(v, name, sizeof(name))) band.type = type_from_name(name);
    }
    if ((v = params ? json_get(params, "fc") : NULL)) band.fc = json_num_or(v, band.fc);
    if ((v = params ? json_get(params, "q") : NULL)) band.q = json_num_or(v, band.q);
    if ((v = params ? json_get(params, "gain") : NULL))
        band.gain = json_num_or(v, band.gain);
    if ((v = params ? json_get(params, "on") : NULL)) {
        if (v->type == JSON_BOOL) band.on = v->bval ? 1 : 0;
        else band.on = (int)json_int_or(v, band.on);
    }
    if (core_eq_set_band((int)idx, &band) != 0) {
        fail(code, msg, "BAD_PARAMS", "band values out of range");
        return -1;
    }
    emit_eq_changed(srv);
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_int(out, "index", idx);
    json_obj_close(out);
    return 0;
}

static int m_eq_set_preamp(RpcServer *srv, RpcClient *c, const JsonVal *params,
                           JsonWriter *out, const char **code,
                           const char **msg) {
    (void)c;
    const JsonVal *av = params ? json_get(params, "preamp_auto") : NULL;
    int auto_gain = av && av->type == JSON_BOOL
                        ? (av->bval ? 1 : 0)
                        : (int)json_int_or(av, 1);
    double db = json_num_or(params ? json_get(params, "preamp_db") : NULL, 0.0);
    if (core_eq_set_preamp(auto_gain, db) != 0) {
        fail(code, msg, "BAD_PARAMS", "preamp value out of range");
        return -1;
    }
    emit_eq_changed(srv);
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_obj_close(out);
    return 0;
}

/* One transaction for the whole curve: applying 5 bands one by one left the
 * daemon on a half-updated state when a request/connection failed mid-way
 * (2026-12-03 fix review P1). */
static int m_eq_set_curve(RpcServer *srv, RpcClient *c, const JsonVal *params,
                          JsonWriter *out, const char **code,
                          const char **msg) {
    (void)c;
    EqState st;
    core_eq_get_state(&st);
    const JsonVal *bands = params ? json_get(params, "bands") : NULL;
    if (bands && bands->type == JSON_ARR) {
        for (const JsonVal *b = bands->child; b; b = b->next) {
            long long idx = json_int_or(json_get(b, "index"), -1);
            if (idx < 0 || idx >= EQ_BANDS) continue;
            EqBand band = st.band[idx];
            const JsonVal *v;
            if ((v = json_get(b, "type"))) {
                char name[16];
                if (json_str_to(v, name, sizeof(name)))
                    band.type = type_from_name(name);
            }
            if ((v = json_get(b, "fc"))) band.fc = json_num_or(v, band.fc);
            if ((v = json_get(b, "q"))) band.q = json_num_or(v, band.q);
            if ((v = json_get(b, "gain"))) band.gain = json_num_or(v, band.gain);
            if ((v = json_get(b, "on"))) {
                if (v->type == JSON_BOOL) band.on = v->bval ? 1 : 0;
                else band.on = (int)json_int_or(v, band.on);
            }
            st.band[idx] = band;
        }
    }
    const JsonVal *av = params ? json_get(params, "preamp_auto") : NULL;
    if (av) {
        st.preamp_auto = av->type == JSON_BOOL
                             ? (av->bval ? 1 : 0)
                             : ((int)json_int_or(av, st.preamp_auto) != 0);
    }
    const JsonVal *pv = params ? json_get(params, "preamp_db") : NULL;
    if (pv) st.preamp_manual = json_num_or(pv, st.preamp_manual);
    const JsonVal *vv = params ? json_get(params, "view") : NULL;
    if (vv) st.view = json_int_or(vv, (int)st.view) ? EQ_VIEW_PRO : EQ_VIEW_SIMPLE;
    if (core_eq_set_curve(&st) != 0) {
        fail(code, msg, "BAD_PARAMS", "band values out of range");
        return -1;
    }
    emit_eq_changed(srv);
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_obj_close(out);
    return 0;
}

static int m_eq_apply(RpcServer *srv, RpcClient *c, const JsonVal *params,
                      JsonWriter *out, const char **code, const char **msg) {
    (void)srv; (void)c; (void)params;
    unsigned seq = 0;
    char err[160] = "";
    if (core_eq_apply(&seq, err, sizeof(err)) != 0) {
        snprintf(g_err_msg, sizeof(g_err_msg), "%s",
                 err[0] ? err : "cannot apply the curve");
        if (code) *code = core_eq_available() ? "IO_ERROR" : "NOT_SUPPORTED";
        if (msg) *msg = g_err_msg;
        return -1;
    }
    json_obj_open(out, NULL);
    json_bool(out, "queued", 1);
    json_int(out, "seq", (long long)seq);
    json_obj_close(out);
    return 0;
}

static int m_eq_restore(RpcServer *srv, RpcClient *c, const JsonVal *params,
                        JsonWriter *out, const char **code, const char **msg) {
    (void)srv; (void)c; (void)params;
    unsigned seq = 0;
    char err[160] = "";
    if (core_eq_restore(&seq, err, sizeof(err)) != 0) {
        snprintf(g_err_msg, sizeof(g_err_msg), "%s",
                 err[0] ? err : "cannot restore the stock table");
        if (code) *code = core_eq_available() ? "IO_ERROR" : "NOT_SUPPORTED";
        if (msg) *msg = g_err_msg;
        return -1;
    }
    json_obj_open(out, NULL);
    json_bool(out, "queued", 1);
    json_int(out, "seq", (long long)seq);
    json_obj_close(out);
    return 0;
}

static int m_eq_apply_result(RpcServer *srv, RpcClient *c,
                             const JsonVal *params, JsonWriter *out,
                             const char **code, const char **msg) {
    (void)srv; (void)c; (void)code; (void)msg;
    long long seq = json_int_or(params ? json_get(params, "seq") : NULL, 0);
    int ok = 0;
    char emsg[192] = "";
    int done = core_eq_apply_result((unsigned)seq, &ok, emsg, sizeof(emsg));
    json_obj_open(out, NULL);
    json_bool(out, "done", done);
    json_bool(out, "ok", done && ok);
    json_str(out, "message", emsg);
    json_obj_close(out);
    return 0;
}

int rpc_eq_dispatch(RpcServer *srv, RpcClient *c, const char *method,
                    const JsonVal *params, const char *id, const char *op) {
    (void)params;
    int is_apply = method && !strcmp(method, "eq.apply");
    int is_restore = method && !strcmp(method, "eq.restore");
    if (!is_apply && !is_restore) return 0;
    if (g_eq_op_active) {
        const char *why = "EQ operation already in progress";
        rpc_op_finish_err(srv, op, "BUSY", why);
        rpc_client_send_error(srv, c, id, "BUSY", why);
        return 1;
    }
    unsigned seq = 0;
    char err[160] = "";
    int rc = is_restore ? core_eq_restore(&seq, err, sizeof(err))
                        : core_eq_apply(&seq, err, sizeof(err));
    if (rc != 0) {
        const char *code = core_eq_available() ? "IO_ERROR" : "NOT_SUPPORTED";
        const char *emsg = err[0] ? err : "EQ operation failed";
        rpc_op_finish_err(srv, op, code, emsg);
        rpc_client_send_error(srv, c, id, code, emsg);
        return 1;
    }
    g_eq_op_active = 1;
    g_eq_op_seq = seq;
    snprintf(g_eq_op, sizeof(g_eq_op), "%s", op ? op : "");
    char body[128];
    snprintf(body, sizeof(body),
             "{\"op_id\":\"%s\",\"pending\":true,\"queued\":true,\"seq\":%u}",
             g_eq_op, seq);
    rpc_send_success(srv, c, id, body);
    return 1;
}

int rpc_eq_async_busy(void) { return g_eq_op_active; }

void rpc_eq_async_tick(RpcServer *srv) {
    int fam_changed = core_eq_service_poll();
    int done_tick = core_eq_service_tick();
    if (g_eq_op_active) {
        int ok = 0;
        char msg[192] = "";
        int ready = core_eq_apply_result(g_eq_op_seq, &ok, msg, sizeof(msg));
        if (!ready) {
            unsigned cur = core_eq_apply_seq();
            if (cur > g_eq_op_seq)
                ready = core_eq_apply_result(cur, &ok, msg, sizeof(msg));
        }
        if (ready) {
            char op[40];
            unsigned seq = g_eq_op_seq;
            snprintf(op, sizeof(op), "%s", g_eq_op);
            g_eq_op_active = 0;
            g_eq_op_seq = 0;
            g_eq_op[0] = 0;
            if (ok) {
                char pdir[512], aid[16] = "", aname[EQ_PROFILE_NAME_MAX + 1] = "", perr[160];
                eq_profile_dir(pdir, sizeof(pdir));
                if (eq_profile_store_active_load(pdir, aid, sizeof(aid), aname, sizeof(aname)) == 0 && aid[0]) {
                    EqState cur_st;
                    core_eq_get_state(&cur_st);
                    (void)eq_profile_store_update(&cur_st, pdir, aid, perr, sizeof(perr));
                }
                char body[320];
                JsonWriter w;
                json_init(&w, body, sizeof(body));
                json_obj_open(&w, NULL);
                json_bool(&w, "ok", 1);
                json_int(&w, "seq", (long long)seq);
                json_num(&w, "applied_comp_db", core_eq_applied_comp_db());
                json_str(&w, "message", msg);
                json_obj_close(&w);
                const char *doc = json_done(&w);
                rpc_op_finish_ok(srv, op, doc ? doc : "{\"ok\":true}");
            } else {
                rpc_op_finish_err(srv, op, "IO_ERROR",
                                  msg[0] ? msg : "EQ apply failed");
            }
            /* Emit eq.changed BEFORE op.finished so the frontend's committed
             * MfEqView (including applied_comp_db and message) is already
             * updated when it observes the op reaching terminal state. */
            emit_eq_changed(srv);
            char ev[320];
            JsonWriter ew;
            json_init(&ew, ev, sizeof(ew));
            json_obj_open(&ew, NULL);
            json_str(&ew, "op_id", op);
            json_str(&ew, "state", ok ? "ok" : "error");
            if (!ok && msg[0]) json_str(&ew, "message", msg);
            json_obj_close(&ew);
            const char *evdoc = json_done(&ew);
            if (evdoc) rpc_server_emit(srv, "op.finished", evdoc);
            return;
        }
    }
    if (fam_changed || done_tick) emit_eq_changed(srv);
}

static int m_eq_profile_list(RpcServer *srv, RpcClient *c,
                             const JsonVal *params, JsonWriter *out,
                             const char **code, const char **msg) {
    (void)srv; (void)c; (void)params;
    char dir[512], err[160] = "";
    eq_profile_dir(dir, sizeof(dir));
    EqProfileInfo items[EQ_PROFILE_MAX];
    int count = 0;
    if (eq_profile_store_list(dir, items, EQ_PROFILE_MAX, &count, err,
                              sizeof(err)) != 0) {
        snprintf(g_err_msg, sizeof(g_err_msg), "%s",
                 err[0] ? err : "cannot list EQ profiles");
        fail(code, msg, "IO_ERROR", g_err_msg);
        return -1;
    }
    char active_id[16] = "", active_name[EQ_PROFILE_NAME_MAX + 1] = "";
    (void)eq_profile_store_active_load(dir, active_id, sizeof(active_id),
                                       active_name, sizeof(active_name));
    json_obj_open(out, NULL);
    json_str(out, "active_id", active_id);
    json_str(out, "active_name", active_name);
    json_arr_open(out, "profiles");
    for (int i = 0; i < count; i++) {
        json_obj_open(out, NULL);
        json_str(out, "id", items[i].id);
        json_str(out, "name", items[i].name);
        json_int(out, "enabled", items[i].enabled);
        json_obj_close(out);
    }
    json_arr_close(out);
    json_obj_close(out);
    return 0;
}

static int m_eq_profile_load(RpcServer *srv, RpcClient *c,
                             const JsonVal *params, JsonWriter *out,
                             const char **code, const char **msg) {
    (void)c;
    char id[16] = "", dir[512], err[160] = "";
    if (!json_str_to(params ? json_get(params, "id") : NULL, id, sizeof(id)) ||
        !id[0]) {
        fail(code, msg, "BAD_PARAMS", "id is required");
        return -1;
    }
    eq_profile_dir(dir, sizeof(dir));
    EqState loaded;
    int rc = eq_profile_store_load(&loaded, dir, id, err, sizeof(err));
    if (rc == 1) {
        fail(code, msg, "NOT_FOUND", "profile not found");
        return -1;
    }
    if (rc != 0) {
        snprintf(g_err_msg, sizeof(g_err_msg), "%s",
                 err[0] ? err : "invalid EQ profile");
        fail(code, msg, "IO_ERROR", g_err_msg);
        return -1;
    }
    /* Find display name from store list to update active.conf. */
    EqProfileInfo items[EQ_PROFILE_MAX];
    int count = 0;
    char name[EQ_PROFILE_NAME_MAX + 1] = "";
    if (eq_profile_store_list(dir, items, EQ_PROFILE_MAX, &count, err,
                              sizeof(err)) == 0) {
        for (int i = 0; i < count; i++) {
            if (!strcmp(items[i].id, id)) {
                snprintf(name, sizeof(name), "%s", items[i].name);
                break;
            }
        }
    }
    if (core_eq_set_curve(&loaded) != 0) {
        fail(code, msg, "BAD_PARAMS", "profile band values out of range");
        return -1;
    }
    (void)eq_profile_store_active_set(dir, id, name, err, sizeof(err));
    const JsonVal *av = params ? json_get(params, "apply") : NULL;
    int do_apply = !av ? 1 : (av->type == JSON_BOOL ? av->bval : (int)json_int_or(av, 1));
    unsigned seq = 0;
    int queued = 0;
    if (do_apply && core_eq_available()) {
        if (core_eq_apply(&seq, err, sizeof(err)) == 0) queued = 1;
    }
    emit_eq_changed(srv);
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_str(out, "id", id);
    json_str(out, "name", name);
    json_bool(out, "queued", queued);
    json_int(out, "seq", (long long)seq);
    json_obj_close(out);
    return 0;
}

static int m_eq_profile_save(RpcServer *srv, RpcClient *c,
                             const JsonVal *params, JsonWriter *out,
                             const char **code, const char **msg) {
    (void)c;
    char id[16] = "", name[64] = "", dir[512], err[160] = "";
    if (params) {
        (void)json_str_to(json_get(params, "id"), id, sizeof(id));
        (void)json_str_to(json_get(params, "name"), name, sizeof(name));
    }
    eq_profile_dir(dir, sizeof(dir));
    EqState st;
    core_eq_get_state(&st);
    if (id[0]) {
        if (eq_profile_store_update(&st, dir, id, err, sizeof(err)) != 0) {
            snprintf(g_err_msg, sizeof(g_err_msg), "%s",
                     err[0] ? err : "failed to update profile");
            fail(code, msg, "BAD_PARAMS", g_err_msg);
            return -1;
        }
        emit_eq_changed(srv);
        json_obj_open(out, NULL);
        json_bool(out, "ok", 1);
        json_str(out, "id", id);
        json_obj_close(out);
        return 0;
    }
    if (!name[0]) {
        fail(code, msg, "BAD_PARAMS", "id or name is required");
        return -1;
    }
    char new_id[16] = "";
    if (eq_profile_store_save_as(&st, dir, name, new_id, sizeof(new_id), err,
                                 sizeof(err)) != 0) {
        snprintf(g_err_msg, sizeof(g_err_msg), "%s",
                 err[0] ? err : "failed to save profile");
        fail(code, msg, "BAD_PARAMS", g_err_msg);
        return -1;
    }
    emit_eq_changed(srv);
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_str(out, "id", new_id);
    json_str(out, "name", name);
    json_obj_close(out);
    return 0;
}

static int m_eq_profile_rename(RpcServer *srv, RpcClient *c,
                               const JsonVal *params, JsonWriter *out,
                               const char **code, const char **msg) {
    (void)c;
    char id[16] = "", name[64] = "", dir[512], err[160] = "";
    if (!json_str_to(params ? json_get(params, "id") : NULL, id, sizeof(id)) ||
        !id[0] ||
        !json_str_to(params ? json_get(params, "name") : NULL, name,
                     sizeof(name)) || !name[0]) {
        fail(code, msg, "BAD_PARAMS", "id and name are required");
        return -1;
    }
    eq_profile_dir(dir, sizeof(dir));
    if (eq_profile_store_rename(dir, id, name, err, sizeof(err)) != 0) {
        snprintf(g_err_msg, sizeof(g_err_msg), "%s",
                 err[0] ? err : "failed to rename profile");
        fail(code, msg, "BAD_PARAMS", g_err_msg);
        return -1;
    }
    emit_eq_changed(srv);
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_str(out, "id", id);
    json_str(out, "name", name);
    json_obj_close(out);
    return 0;
}

static int m_eq_profile_delete(RpcServer *srv, RpcClient *c,
                               const JsonVal *params, JsonWriter *out,
                               const char **code, const char **msg) {
    (void)c;
    char id[16] = "", dir[512], err[160] = "";
    if (!json_str_to(params ? json_get(params, "id") : NULL, id, sizeof(id)) ||
        !id[0]) {
        fail(code, msg, "BAD_PARAMS", "id is required");
        return -1;
    }
    eq_profile_dir(dir, sizeof(dir));
    if (eq_profile_store_delete(dir, id, err, sizeof(err)) != 0) {
        snprintf(g_err_msg, sizeof(g_err_msg), "%s",
                 err[0] ? err : "failed to delete profile");
        fail(code, msg, "BAD_PARAMS", g_err_msg);
        return -1;
    }
    emit_eq_changed(srv);
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_str(out, "id", id);
    json_obj_close(out);
    return 0;
}

const RpcMethod rpc_eq_methods[] = {
    { "eq.get", m_eq_get },
    { "eq.set_band", m_eq_set_band },
    { "eq.set_preamp", m_eq_set_preamp },
    { "eq.set_curve", m_eq_set_curve },
    { "eq.apply", m_eq_apply },
    { "eq.restore", m_eq_restore },
    { "eq.apply_result", m_eq_apply_result },
    { "eq.profile_list", m_eq_profile_list },
    { "eq.profile_load", m_eq_profile_load },
    { "eq.profile_save", m_eq_profile_save },
    { "eq.profile_rename", m_eq_profile_rename },
    { "eq.profile_delete", m_eq_profile_delete },
    { NULL, NULL },
};
