/* core/rpc_btsink.c - A2DP sink (receiver) mode over the control plane.
 *
 * Same split as the USB DAC: the daemon owns the transport, a frontend renders
 * the status page and toggles the mode.  Host builds answer from btsink/sim.c.
 */
#define _GNU_SOURCE
#include "daemon/core/btsink_handover.h"
#include "daemon/rpc/rpc_internal.h"

#include <stdio.h>
#include <string.h>

#include "daemon/btsink/backend.h"
#include "shared/btsink_status.h"

static void fail(const char **code, const char **msg, const char *c,
                 const char *m) {
    if (code) *code = c;
    if (msg) *msg = m;
}

static const char *state_name(BtSinkState st) {
    switch (st) {
    case BT_SINK_IDLE: return "idle";
    case BT_SINK_WAITING: return "waiting";
    case BT_SINK_CONNECTING: return "connecting";
    case BT_SINK_STREAMING: return "streaming";
    case BT_SINK_DISCONNECTED: return "disconnected";
    case BT_SINK_ERROR: return "error";
    default: return "unknown";
    }
}

static void write_status(JsonWriter *out, const BtSinkStatus *s) {
    json_obj_open(out, NULL);
    json_bool(out, "available", btsink_backend_available() != 0);
    json_str(out, "state", state_name(s->state));
    json_str(out, "device", s->device);
    json_str(out, "address", s->address);
    json_str(out, "codec", s->codec);
    json_str(out, "title", s->title);
    json_str(out, "artist", s->artist);
    json_str(out, "album", s->album);
    json_str(out, "play_status", s->play_status);
    json_int(out, "position_ms", s->position_ms);
    json_int(out, "duration_ms", s->duration_ms);
    json_int(out, "sample_rate", s->sample_rate);
    json_int(out, "channels", s->channels);
    json_int(out, "buffer_ms", s->buffer_ms);
    json_int(out, "delay_ms", s->delay_ms);
    json_int(out, "dropped", s->dropped);
    json_int(out, "xrun", s->xrun);
    json_int(out, "uptime_s", s->uptime_s);
    json_int(out, "data_mb", s->data_mb);
    json_int(out, "level", s->level);
    json_int(out, "playing", s->playing);
    json_str(out, "error", s->error);
    json_str(out, "adapter_name", s->adapter_name);
    json_int(out, "discoverable", s->discoverable);
    json_int(out, "transport_ready", s->transport_ready);
    json_int(out, "endpoint_ready", s->endpoint_ready);
    json_int(out, "bluealsa_present", s->bluealsa_present);
    json_int(out, "peer_count", s->peer_count);
    json_obj_close(out);
}

static int m_btsink_get(RpcServer *srv, RpcClient *c, const JsonVal *params,
                        JsonWriter *out, const char **code,
                        const char **msg) {
    (void)srv; (void)c; (void)params; (void)code; (void)msg;
    BtSinkStatus st;
    memset(&st, 0, sizeof(st));
    btsink_backend_get_status(&st);
    write_status(out, &st);
    return 0;
}

static int m_btsink_scope(RpcServer *srv, RpcClient *c, const JsonVal *params,
                          JsonWriter *out, const char **code,
                          const char **msg) {
    (void)srv; (void)c; (void)code; (void)msg;
    int max_frames = (int)json_int_or(params ? json_get(params, "frames") : NULL,
                                      512);
    if (max_frames < 64) max_frames = 64;
    if (max_frames > 2048) max_frames = 2048;
    int32_t frames[2048 * 2];
    int rate = 0, channels = 0;
    int n = btsink_backend_read_scope(frames, max_frames, &rate, &channels);
    if (n < 0) n = 0;
    json_obj_open(out, NULL);
    json_int(out, "rate", rate);
    json_int(out, "channels", channels ? channels : 2);
    json_arr_open(out, "frames");
    for (int i = 0; i < n; i++) {
        json_int(out, NULL, frames[i * 2]);
        json_int(out, NULL, frames[i * 2 + 1]);
    }
    json_arr_close(out);
    json_obj_close(out);
    return 0;
}

/* Drop a paired peer from the receiver page (the source-mode bt.forget
 * counterpart; ADR-0100 Phase 3d). */
static int m_btsink_forget(RpcServer *srv, RpcClient *c, const JsonVal *params,
                           JsonWriter *out, const char **code,
                           const char **msg) {
    (void)srv; (void)c;
    char addr[64];
    if (!json_str_to(params ? json_get(params, "address") : NULL, addr,
                     sizeof(addr)) || !addr[0]) {
        fail(code, msg, "BAD_PARAMS", "address is required");
        return -1;
    }
    if (btsink_backend_forget(addr) != 0) {
        fail(code, msg, "BUSY", "forget request rejected");
        return -1;
    }
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_str(out, "address", addr);
    json_obj_close(out);
    return 0;
}

static int m_btsink_set(RpcServer *srv, RpcClient *c, const JsonVal *params,
                        JsonWriter *out, const char **code,
                        const char **msg) {
    (void)c;
    const JsonVal *v = params ? json_get(params, "on") : NULL;
    if (!v) {
        fail(code, msg, "BAD_PARAMS", "on is required");
        return -1;
    }
    int on = (int)json_int_or(v, 1);
    /* The daemon's PlayerCore owns local PCM/volume; the handover stops it
     * (or enters mix) before the sink opens hw:0,0 (P1-08). */
    int rc = on ? btsink_handover_enter(srv->core)
                : btsink_handover_leave(srv->core);
    if (rc < 0) {
        fail(code, msg, "BUSY", "A2DP sink backend rejected the request");
        return -1;
    }
    BtSinkStatus st;
    memset(&st, 0, sizeof(st));
    btsink_backend_get_status(&st);
    write_status(out, &st);
    (void)srv;
    return 0;
}

const RpcMethod rpc_btsink_methods[] = {
    { "btsink.get", m_btsink_get },
    { "btsink.scope", m_btsink_scope },
    { "btsink.set", m_btsink_set },
    { "btsink.forget", m_btsink_forget },
    { NULL, NULL },
};
