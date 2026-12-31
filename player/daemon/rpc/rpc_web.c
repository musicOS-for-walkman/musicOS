/* daemon/rpc/rpc_web.c - Web/MCP service control, pairing, device confirmation,
 * power lease, and synchronous storage quiesce over JSON-RPC v2 (ADR-0103).
 *
 * Role isolation is strictly two-way:
 *   - User/UI management (`web.set_mode`, `web.set_high_security`,
 *     `web.pair_start/stop`, `web.confirm_decide`, `web.revoke_all`,
 *     `web.sync_request`) is
 *     permitted ONLY for `primary` / `controller` — NEVER `webd`.
 *   - Service callbacks (`web.lease`, `web.confirm_request`, `web.quiesce_ack`,
 *     `web.sync_hosts`) are permitted ONLY for `webd` (verified via SO_PEERCRED).
 */
#define _GNU_SOURCE
#include "daemon/rpc/rpc_internal.h"
#include "daemon/web/backend.h"
#include "daemon/web/sync_hosts.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

static void fail(const char **code, const char **msg, const char *c,
                 const char *m) {
    if (code) *code = c;
    if (msg) *msg = m;
}

static void write_snapshot_obj(JsonWriter *out, const WebSnapshot *s) {
    json_obj_open(out, NULL);
    json_int(out, "available", s->available);
    json_str(out, "mode", web_mode_name(s->mode));
    json_int(out, "running", s->running);
    json_int(out, "high_security", s->high_security);
    json_int(out, "port", s->port);
    json_str(out, "lan_ip", s->lan_ip);
    json_str(out, "hostname", s->hostname);
    json_str(out, "url", s->url);
    json_str(out, "mdns_url", s->mdns_url);
    json_int(out, "pair_active", s->pair_active);
    json_str(out, "pair_code", s->pair_code);
    json_str(out, "pair_url", s->pair_url);
    json_int(out, "pair_remaining_s", s->pair_remaining_s);
    json_int(out, "confirm_pending", s->confirm_pending);
    json_str(out, "confirm_id", s->confirm_id);
    json_str(out, "confirm_kind", s->confirm_kind);
    json_str(out, "confirm_name", s->confirm_name);
    json_str(out, "confirm_scopes", s->confirm_scopes);
    json_str(out, "confirm_code", s->confirm_code);
    json_str(out, "confirm_source", s->confirm_source);
    json_int(out, "confirm_remaining_s", s->confirm_remaining_s);
    json_int(out, "lease_active", s->lease_active);
    json_int(out, "lease_remaining_s", s->lease_remaining_s);
    json_int(out, "quiescing", s->quiescing);
    json_str(out, "error", s->error);
    web_sync_hosts_write(out);
    json_obj_close(out);
}

void rpc_web_emit_changed(RpcServer *srv) {
    if (!srv) return;
    WebSnapshot snap;
    web_backend_snapshot(&snap);
    char doc[6144];             /* eight sync apps with escaped names */
    JsonWriter w;
    json_init(&w, doc, sizeof(doc));
    write_snapshot_obj(&w, &snap);
    if (json_done(&w)) rpc_server_emit(srv, "web.changed", doc);
}

static int require_webd_role(const RpcClient *c, const char **code,
                             const char **msg) {
    if (!c || c->role != RPC_ROLE_WEBD) {
        fail(code, msg, "ROLE_TAKEN", "method restricted to webd role");
        return -1;
    }
    return 0;
}

static int m_web_get(RpcServer *srv, RpcClient *c, const JsonVal *params,
                     JsonWriter *out, const char **code, const char **msg) {
    (void)srv; (void)c; (void)params; (void)code; (void)msg;
    WebSnapshot snap;
    web_backend_snapshot(&snap);
    write_snapshot_obj(out, &snap);
    return 0;
}

static int m_web_set_mode(RpcServer *srv, RpcClient *c, const JsonVal *params,
                          JsonWriter *out, const char **code, const char **msg) {
    (void)c;
    char ms[16] = "";
    if (!json_str_to(params ? json_get(params, "mode") : NULL, ms, sizeof(ms))) {
        fail(code, msg, "BAD_PARAMS", "mode (off|lan|tunnel) is required");
        return -1;
    }
    WebMode mode;
    if (web_mode_parse(ms, &mode) != 0) {
        fail(code, msg, "BAD_PARAMS", "mode must be off, lan, or tunnel");
        return -1;
    }
    (void)web_backend_set_mode(mode);
    rpc_web_emit_changed(srv);
    WebSnapshot snap;
    web_backend_snapshot(&snap);
    write_snapshot_obj(out, &snap);
    return 0;
}

static int m_web_set_high_security(RpcServer *srv, RpcClient *c,
                                   const JsonVal *params, JsonWriter *out,
                                   const char **code, const char **msg) {
    (void)c;
    const JsonVal *v = params ? json_get(params, "on") : NULL;
    if (!v || (v->type != JSON_BOOL && v->type != JSON_NUM)) {
        fail(code, msg, "BAD_PARAMS", "on boolean is required");
        return -1;
    }
    int on = (v->type == JSON_BOOL ? v->bval : v->num != 0.0) ? 1 : 0;
    (void)web_backend_set_high_security(on);
    rpc_web_emit_changed(srv);
    WebSnapshot snap;
    web_backend_snapshot(&snap);
    write_snapshot_obj(out, &snap);
    return 0;
}

static int m_web_pair_start(RpcServer *srv, RpcClient *c, const JsonVal *params,
                            JsonWriter *out, const char **code, const char **msg) {
    (void)c; (void)params;
    if (web_backend_pair_start() != 0) {
        fail(code, msg, "BUSY", "web service must be enabled before pairing");
        return -1;
    }
    rpc_web_emit_changed(srv);
    WebSnapshot snap;
    web_backend_snapshot(&snap);
    write_snapshot_obj(out, &snap);
    return 0;
}

static int m_web_pair_stop(RpcServer *srv, RpcClient *c, const JsonVal *params,
                           JsonWriter *out, const char **code, const char **msg) {
    (void)c; (void)params; (void)code; (void)msg;
    web_backend_pair_stop();
    rpc_web_emit_changed(srv);
    WebSnapshot snap;
    web_backend_snapshot(&snap);
    write_snapshot_obj(out, &snap);
    return 0;
}

static int m_web_confirm_request(RpcServer *srv, RpcClient *c,
                                 const JsonVal *params, JsonWriter *out,
                                 const char **code, const char **msg) {
    if (require_webd_role(c, code, msg) != 0) return -1;
    if (!rpc_server_has_primary(srv)) {
        fail(code, msg, "NOT_SUPPORTED", "no primary UI connected for confirmation");
        return -1;
    }
    char id[48] = "", kind[16] = "agent", name[64] = "", scopes[64] = "";
    char pcode[16] = "", source[64] = "";
    if (!params ||
        !json_str_to(json_get(params, "confirm_id"), id, sizeof(id)) || !id[0] ||
        !json_str_to(json_get(params, "name"), name, sizeof(name)) || !name[0]) {
        fail(code, msg, "BAD_PARAMS", "confirm_id and name are required");
        return -1;
    }
    (void)json_str_to(json_get(params, "kind"), kind, sizeof(kind));
    (void)json_str_to(json_get(params, "scopes"), scopes, sizeof(scopes));
    (void)json_str_to(json_get(params, "code"), pcode, sizeof(pcode));
    (void)json_str_to(json_get(params, "source"), source, sizeof(source));
    int ttl_s = (int)json_int_or(json_get(params, "ttl_s"), 60);

    int rc = web_backend_confirm_request(id, kind, name, scopes, pcode, source,
                                         ttl_s);
    if (rc == -EBUSY) {
        fail(code, msg, "BUSY", "another confirmation is already pending");
        return -1;
    }
    if (rc != 0) {
        fail(code, msg, "BAD_PARAMS", "invalid confirmation request");
        return -1;
    }
    /* Wake the screen so the user sees the modal without interrupting audio. */
    if (srv->pm_touch) srv->pm_touch(srv->pm_ctx);

    char ev[512];
    JsonWriter ew;
    json_init(&ew, ev, sizeof(ev));
    json_obj_open(&ew, NULL);
    json_str(&ew, "confirm_id", id);
    json_str(&ew, "kind", kind);
    json_str(&ew, "name", name);
    json_str(&ew, "scopes", scopes);
    json_str(&ew, "code", pcode);
    json_str(&ew, "source", source);
    json_int(&ew, "ttl_s", ttl_s > 0 && ttl_s <= 120 ? ttl_s : 60);
    json_obj_close(&ew);
    if (json_done(&ew)) rpc_server_emit(srv, "web.confirm", ev);
    rpc_web_emit_changed(srv);

    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_str(out, "confirm_id", id);
    json_obj_close(out);
    return 0;
}

static int m_web_confirm_decide(RpcServer *srv, RpcClient *c,
                                const JsonVal *params, JsonWriter *out,
                                const char **code, const char **msg) {
    (void)c;
    char id[48] = "";
    const JsonVal *apv = params ? json_get(params, "approved") : NULL;
    if (!apv || (apv->type != JSON_BOOL && apv->type != JSON_NUM)) {
        fail(code, msg, "BAD_PARAMS", "approved boolean is required");
        return -1;
    }
    if (params) (void)json_str_to(json_get(params, "confirm_id"), id, sizeof(id));
    int approved = (apv->type == JSON_BOOL ? apv->bval : apv->num != 0.0) ? 1 : 0;
    char resolved[48] = "";
    if (web_backend_confirm_decide(id, approved, resolved, sizeof(resolved)) != 0) {
        fail(code, msg, "NOT_FOUND", "no matching pending confirmation");
        return -1;
    }
    char ev[160];
    JsonWriter ew;
    json_init(&ew, ev, sizeof(ev));
    json_obj_open(&ew, NULL);
    json_str(&ew, "confirm_id", resolved);
    json_str(&ew, "decision", approved ? "approved" : "denied");
    json_obj_close(&ew);
    if (json_done(&ew)) rpc_server_emit(srv, "web.confirm_result", ev);
    rpc_web_emit_changed(srv);

    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_str(out, "confirm_id", resolved);
    json_str(out, "decision", approved ? "approved" : "denied");
    json_obj_close(out);
    return 0;
}

/* A connected musicos-webd has loaded its approvals and gets every event. */
static int webd_connected(const RpcServer *srv) {
    for (int i = 0; i < RPC_MAX_CLIENTS; i++) {
        const RpcClient *c = &srv->clients[i];
        if (c->used && c->greeted && c->role == RPC_ROLE_WEBD) return 1;
    }
    return 0;
}

static int m_web_revoke_all(RpcServer *srv, RpcClient *c, const JsonVal *params,
                            JsonWriter *out, const char **code, const char **msg) {
    (void)c; (void)params;
    web_backend_pair_stop();
    WebSnapshot snap;
    web_backend_snapshot(&snap);
    int heard = snap.running && webd_connected(srv);
    rpc_server_emit(srv, "web.revoke_all", "{\"reason\":\"device_ui\"}");
    int rc = heard ? 0 : web_backend_revoke_stored();
    rpc_web_emit_changed(srv);
    if (rc != 0) {
        fail(code, msg, "IO_ERROR", "stored approvals could not be deleted");
        return -1;
    }
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_obj_close(out);
    return 0;
}

static int m_web_lease(RpcServer *srv, RpcClient *c, const JsonVal *params,
                       JsonWriter *out, const char **code, const char **msg) {
    if (require_webd_role(c, code, msg) != 0) return -1;
    int ttl_s = (int)json_int_or(params ? json_get(params, "ttl_s") : NULL, 0);
    (void)web_backend_set_lease(ttl_s);
    WebSnapshot snap;
    web_backend_snapshot(&snap);
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_int(out, "lease_active", snap.lease_active);
    json_int(out, "lease_remaining_s", snap.lease_remaining_s);
    json_obj_close(out);
    return 0;
}

static int m_web_quiesce_ack(RpcServer *srv, RpcClient *c,
                             const JsonVal *params, JsonWriter *out,
                             const char **code, const char **msg) {
    (void)srv;
    if (require_webd_role(c, code, msg) != 0) return -1;
    unsigned qid = (unsigned)json_int_or(
        params ? json_get(params, "quiesce_id") : NULL, 0);
    web_backend_quiesce_ack(qid);
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_int(out, "quiesce_id", (long long)qid);
    json_obj_close(out);
    return 0;
}

/* The apps that wait for a request, from musicos-webd (RFC-0008). */
static int m_web_sync_hosts(RpcServer *srv, RpcClient *c, const JsonVal *params,
                            JsonWriter *out, const char **code, const char **msg) {
    if (require_webd_role(c, code, msg) != 0) return -1;
    if (web_sync_hosts_update(params) != 0) {
        fail(code, msg, "BAD_PARAMS", "invalid sync host list");
        return -1;
    }
    rpc_web_emit_changed(srv);
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_obj_close(out);
    return 0;
}

/* Sync or Cancel, pressed on the device: musicos-webd passes it on. */
static int m_web_sync_request(RpcServer *srv, RpcClient *c, const JsonVal *params,
                              JsonWriter *out, const char **code, const char **msg) {
    (void)c;
    char action[16] = "", host[32] = "";
    (void)json_str_to(params ? json_get(params, "action") : NULL, action, sizeof(action));
    (void)json_str_to(params ? json_get(params, "host_id") : NULL, host, sizeof(host));
    int start = !strcmp(action, "start");
    if (!start && strcmp(action, "cancel") != 0) {
        fail(code, msg, "BAD_PARAMS", "action must be start or cancel");
        return -1;
    }
    WebSnapshot snap;
    web_backend_snapshot(&snap);
    if (start) {
        if (!snap.running || snap.quiescing) {
            fail(code, msg, "BUSY", "web service is not running");
            return -1;
        }
        int rc = web_sync_hosts_start(host);
        if (rc == -EBUSY) {
            fail(code, msg, "BUSY", "another sync request is active");
            return -1;
        }
        if (rc != 0) {
            fail(code, msg, "BAD_PARAMS", "unknown sync app, or its approval expired");
            return -1;
        }
    }
    char ev[96];
    JsonWriter ew;
    json_init(&ew, ev, sizeof(ev));
    json_obj_open(&ew, NULL);
    json_str(&ew, "action", action);
    if (start) json_str(&ew, "host_id", host);
    json_obj_close(&ew);
    if (json_done(&ew)) rpc_server_emit(srv, "web.sync_request", ev);
    rpc_web_emit_changed(srv);
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_obj_close(out);
    return 0;
}

const RpcMethod rpc_web_methods[] = {
    { "web.get",               m_web_get },
    { "web.set_mode",          m_web_set_mode },
    { "web.set_high_security", m_web_set_high_security },
    { "web.pair_start",        m_web_pair_start },
    { "web.pair_stop",         m_web_pair_stop },
    { "web.confirm_request",   m_web_confirm_request },
    { "web.confirm_decide",    m_web_confirm_decide },
    { "web.revoke_all",        m_web_revoke_all },
    { "web.lease",             m_web_lease },
    { "web.quiesce_ack",       m_web_quiesce_ack },
    { "web.sync_hosts",        m_web_sync_hosts },
    { "web.sync_request",      m_web_sync_request },
    { NULL, NULL },
};
