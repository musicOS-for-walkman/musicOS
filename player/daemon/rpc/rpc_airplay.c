/* rpc/rpc_airplay.c - AirPlay 2 Sender control over JSON-RPC v2 (ADR-0102).
 *
 * The daemon owns musicos-airplayd supervision and the SOCK_SEQPACKET audio
 * backend; frontends observe AirplaySnapshot and send intents without ever
 * touching airplayd sockets or credentials directly.
 */
#define _GNU_SOURCE
#include "daemon/rpc/rpc_internal.h"
#include "daemon/airplay/backend.h"

#include <stdio.h>
#include <string.h>

static void fail(const char **code, const char **msg, const char *c,
                 const char *m) {
    if (code) *code = c;
    if (msg) *msg = m;
}

static void write_snapshot(JsonWriter *out, const AirplaySnapshot *s) {
    json_obj_open(out, NULL);
    json_int(out, "available", s->available);
    json_str(out, "state", airplay_state_name(s->state));
    json_int(out, "enabled", s->enabled);
    json_int(out, "scanning", s->scanning);
    json_int(out, "connecting", s->connecting);
    json_int(out, "connected", s->connected);
    json_int(out, "streaming", s->streaming);
    json_str(out, "current_id", s->current_id);
    json_str(out, "current_name", s->current_name);
    json_str(out, "current_ip", s->current_ip);
    json_int(out, "current_port", s->current_port);
    json_str(out, "codec", s->codec);
    json_int(out, "sample_rate", s->sample_rate);
    json_int(out, "volume", s->volume);
    json_str(out, "error", s->error);

    json_arr_open(out, "devices");
    for (int i = 0; i < s->device_count && i < AIRPLAY_MAX_PEERS; i++) {
        const AirplayPeer *d = &s->devices[i];
        json_obj_open(out, NULL);
        json_str(out, "id", d->id);
        json_str(out, "name", d->name);
        json_str(out, "ip", d->ip);
        json_int(out, "port", d->port);
        json_str(out, "model", d->model);
        json_int(out, "acl", d->acl);
        json_int(out, "requires_pw", d->requires_pw);
        json_int(out, "is_airplay2", d->is_airplay2);
        json_int(out, "connected", d->connected);
        json_obj_close(out);
    }
    json_arr_close(out);
    json_obj_close(out);
}

static int m_airplay_get(RpcServer *srv, RpcClient *c, const JsonVal *params,
                         JsonWriter *out, const char **code, const char **msg) {
    (void)srv; (void)c; (void)params; (void)code; (void)msg;
    AirplaySnapshot snap;
    memset(&snap, 0, sizeof(snap));
    airplay_backend_snapshot(&snap);
    write_snapshot(out, &snap);
    return 0;
}

static int m_airplay_enable(RpcServer *srv, RpcClient *c, const JsonVal *params,
                            JsonWriter *out, const char **code, const char **msg) {
    (void)srv; (void)c;
    const JsonVal *v = params ? json_get(params, "on") : NULL;
    if (!v) {
        fail(code, msg, "BAD_PARAMS", "on is required");
        return -1;
    }
    int on = (int)json_int_or(v, 0) ? 1 : 0;
    if (airplay_backend_start() < 0 || airplay_backend_set_enabled(on) < 0) {
        fail(code, msg, "IO_ERROR", "cannot change AirPlay state");
        return -1;
    }
    AirplaySnapshot snap;
    memset(&snap, 0, sizeof(snap));
    airplay_backend_snapshot(&snap);
    write_snapshot(out, &snap);
    return 0;
}

static int m_airplay_scan(RpcServer *srv, RpcClient *c, const JsonVal *params,
                          JsonWriter *out, const char **code, const char **msg) {
    (void)srv; (void)c; (void)params;
    if (airplay_backend_request_scan() != 0) {
        fail(code, msg, "BUSY", "AirPlay scan rejected");
        return -1;
    }
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_obj_close(out);
    return 0;
}

static int m_airplay_connect(RpcServer *srv, RpcClient *c, const JsonVal *params,
                             JsonWriter *out, const char **code, const char **msg) {
    (void)srv; (void)c;
    char id[AIRPLAY_ID_LEN];
    char pin[32];
    id[0] = 0;
    pin[0] = 0;
    if (!json_str_to(params ? json_get(params, "id") : NULL, id, sizeof(id)) || !id[0]) {
        fail(code, msg, "BAD_PARAMS", "id is required");
        return -1;
    }
    (void)json_str_to(params ? json_get(params, "pin") : NULL, pin, sizeof(pin));
    int rc = airplay_backend_request_connect(id, pin[0] ? pin : NULL);
    memset(pin, 0, sizeof(pin));
    if (rc != 0) {
        fail(code, msg, "BUSY", "AirPlay connect request rejected");
        return -1;
    }
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_str(out, "id", id);
    json_obj_close(out);
    return 0;
}

static int m_airplay_disconnect(RpcServer *srv, RpcClient *c, const JsonVal *params,
                                JsonWriter *out, const char **code, const char **msg) {
    (void)srv; (void)c; (void)params;
    if (airplay_backend_request_disconnect() != 0) {
        fail(code, msg, "BUSY", "AirPlay disconnect request rejected");
        return -1;
    }
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_obj_close(out);
    return 0;
}

const RpcMethod rpc_airplay_methods[] = {
    { "airplay.get",        m_airplay_get },
    { "airplay.enable",     m_airplay_enable },
    { "airplay.scan",       m_airplay_scan },
    { "airplay.connect",    m_airplay_connect },
    { "airplay.disconnect", m_airplay_disconnect },
    { NULL, NULL },
};
