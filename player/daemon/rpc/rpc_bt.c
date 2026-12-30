/* core/rpc_bt.c - Bluetooth adapter/handset control over the control plane.
 *
 * The daemon owns the BlueZ/BlueALSA backend; a frontend renders the snapshot
 * and sends intents (power, scan, pair, connect), never touching D-Bus or
 * BlueALSA itself.  On the desktop build the same API is served by bt/sim.c, so
 * the shell's Bluetooth page can be developed and tested without hardware.
 */
#define _GNU_SOURCE
#include "daemon/rpc/rpc_internal.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "daemon/bt/addon.h"
#include "daemon/bt/backend.h"
#include "daemon/bt/prefs.h"

static void fail(const char **code, const char **msg, const char *c,
                 const char *m) {
    if (code) *code = c;
    if (msg) *msg = m;
}

static void write_snapshot(JsonWriter *out, const BtSnapshot *s) {
    json_obj_open(out, NULL);
    json_str(out, "state", bt_state_name(s->state));
    json_int(out, "powered", s->powered);
    json_int(out, "pairable", s->pairable);
    json_int(out, "discoverable", s->discoverable);
    json_int(out, "discovering", s->discovering);
    json_str(out, "adapter", s->adapter);
    json_str(out, "adapter_name", s->adapter_name);
    json_str(out, "current", s->current);
    json_str(out, "source_addr", s->source_addr);
    json_int(out, "source_connected", s->source_connected);
    json_str(out, "codec", s->codec);
    json_str(out, "available_codecs", s->available_codecs);
    json_str(out, "preferred_codec", bt_prefs_codec());
    json_str(out, "ldac_quality", bt_prefs_ldac_quality());
    json_int(out, "auto_off_s", bt_prefs_auto_off());
    json_int(out, "sample_rate", s->sample_rate);
    json_int(out, "delay_ms", s->delay_ms);
    json_int(out, "volume", s->volume);
    json_int(out, "volume_valid", s->volume_valid);
    json_int(out, "sink_connected", s->sink_connected);
    json_int(out, "sink_running", s->sink_running);
    json_str(out, "sink_addr", s->sink_addr);
    json_str(out, "sink_codec", s->sink_codec);
    json_str(out, "error", s->error);
    BtAddonSnapshot addon;
    bt_addon_snapshot(&addon);
    json_str(out, "addon_pending", bt_addon_action_name(addon.pending));
    json_str(out, "addon_file", addon.file);
    json_int(out, "addon_size", (long long)addon.size);
    json_int(out, "addon_busy", addon.busy);
    json_str(out, "addon_result", addon.result);
    json_int(out, "addon_result_seq", addon.result_seq);
    json_str(out, "addon_error", addon.error);
    json_arr_open(out, "devices");
    for (int i = 0; i < s->device_count && i < BT_MAX_DEVICES; i++) {
        const BtDevice *d = &s->devices[i];
        json_obj_open(out, NULL);
        json_str(out, "address", d->address);
        json_str(out, "name", d->name);
        json_int(out, "paired", d->paired);
        json_int(out, "connected", d->connected);
        json_int(out, "a2dp_sink", d->a2dp_sink);
        json_int(out, "a2dp_source", d->a2dp_source);
        json_int(out, "rssi", d->rssi);
        json_obj_close(out);
    }
    json_arr_close(out);
    json_obj_close(out);
}

static int m_bt_get(RpcServer *srv, RpcClient *c, const JsonVal *params,
                    JsonWriter *out, const char **code, const char **msg) {
    (void)srv; (void)c; (void)params; (void)code; (void)msg;
    BtSnapshot snap;
    bt_backend_snapshot(&snap);
    write_snapshot(out, &snap);
    return 0;
}

/* Address-bearing intents validate the string: the backend would otherwise
 * pass an arbitrary string to BlueZ. */
static int read_addr(const JsonVal *params, char *out, size_t cap) {
    if (!json_str_to(params ? json_get(params, "address") : NULL, out, cap))
        return -1;
    return out[0] ? 0 : -1;
}

static int m_bt_power(RpcServer *srv, RpcClient *c, const JsonVal *params,
                      JsonWriter *out, const char **code, const char **msg) {
    (void)c;
    const JsonVal *v = params ? json_get(params, "on") : NULL;
    if (!v) {
        fail(code, msg, "BAD_PARAMS", "on is required");
        return -1;
    }
    int on = (int)json_int_or(v, 1);
    /* Start the backend if needed, then drive Adapter1.Powered explicitly.
     * shutdown() used to leave the adapter powered, so an "off" request
     * returned success while the snapshot still said powered=1. */
    if (bt_backend_start() < 0) {
        fail(code, msg, "IO_ERROR", "cannot start the Bluetooth backend");
        return -1;
    }
    if (bt_backend_set_powered(on) < 0) {
        fail(code, msg, "IO_ERROR", "cannot change Adapter1.Powered");
        return -1;
    }
    /* Adapter power transitions can take several seconds (BlueZ + controller
     * init), but this is the single-threaded daemon's control plane: sleeping
     * here for up to 1 s broke the E04 handler budget and stalled every other
     * client.  bt_backend_set_powered() is asynchronous; return the snapshot
     * we have and let bt.changed (1 Hz) deliver the final state.  The UI
     * already shows a short "正在打开" state, so a slow transition must not
     * become an error toast. */
    BtSnapshot snap;
    memset(&snap, 0, sizeof(snap));
    bt_backend_snapshot(&snap);
    (void)srv;
    write_snapshot(out, &snap);
    return 0;
}

static int m_bt_scan(RpcServer *srv, RpcClient *c, const JsonVal *params,
                     JsonWriter *out, const char **code, const char **msg) {
    (void)srv; (void)c;
    const JsonVal *v = params ? json_get(params, "seconds") : NULL;
    int seconds = (int)json_int_or(v, 0);
    int rc = seconds > 0 ? bt_backend_request_scan(seconds)
                         : bt_backend_request_scan_stop();
    if (rc != 0) {
        fail(code, msg, "BUSY", "backend rejected the scan request");
        return -1;
    }
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_int(out, "seconds", seconds);
    json_obj_close(out);
    return 0;
}

static int m_bt_pair(RpcServer *srv, RpcClient *c, const JsonVal *params,
                     JsonWriter *out, const char **code, const char **msg) {
    (void)srv; (void)c;
    char addr[64];
    if (read_addr(params, addr, sizeof(addr)) != 0) {
        fail(code, msg, "BAD_PARAMS", "address is required");
        return -1;
    }
    if (bt_backend_request_pair(addr) != 0) {
        fail(code, msg, "BUSY", "pair request rejected");
        return -1;
    }
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_str(out, "address", addr);
    json_obj_close(out);
    return 0;
}

/* Forget a paired device.  The adapter owns the pairing store; the frontend
 * only names the address (ADR-0100 Phase 3d parity gap: the split shell had no
 * way to remove a stale peer). */
static int m_bt_forget(RpcServer *srv, RpcClient *c, const JsonVal *params,
                       JsonWriter *out, const char **code, const char **msg) {
    (void)srv; (void)c;
    char addr[64];
    if (!json_str_to(params ? json_get(params, "address") : NULL, addr,
                     sizeof(addr)) || !addr[0]) {
        fail(code, msg, "BAD_PARAMS", "address is required");
        return -1;
    }
    if (bt_backend_forget(addr) != 0) {
        fail(code, msg, "BUSY", "forget request rejected");
        return -1;
    }
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_str(out, "address", addr);
    json_obj_close(out);
    return 0;
}

static int m_bt_connect(RpcServer *srv, RpcClient *c, const JsonVal *params,
                        JsonWriter *out, const char **code,
                        const char **msg) {
    (void)srv; (void)c;
    char addr[64];
    int rc;
    if (json_str_to(params ? json_get(params, "address") : NULL, addr,
                    sizeof(addr)) && addr[0])
        rc = bt_backend_request_connect(addr);
    else
        rc = bt_backend_request_disconnect();
    if (rc != 0) {
        fail(code, msg, "BUSY", "connect request rejected");
        return -1;
    }
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_str(out, "address", addr);
    json_obj_close(out);
    return 0;
}

static int m_bt_set_auto_off(RpcServer *srv, RpcClient *c, const JsonVal *params,
                             JsonWriter *out, const char **code,
                             const char **msg) {
    (void)srv; (void)c;
    const JsonVal *v = params ? json_get(params, "seconds") : NULL;
    if (!v || v->type != JSON_NUM) {
        fail(code, msg, "BAD_PARAMS", "seconds is required");
        return -1;
    }
    int seconds = (int)json_int_or(v, -1);
    if (bt_prefs_set_auto_off(seconds) != 0) {
        fail(code, msg, "BAD_PARAMS", "invalid auto_off_s value");
        return -1;
    }
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_int(out, "auto_off_s", bt_prefs_auto_off());
    json_obj_close(out);
    return 0;
}

static int m_bt_set_codec(RpcServer *srv, RpcClient *c, const JsonVal *params,
                          JsonWriter *out, const char **code,
                          const char **msg) {
    (void)srv; (void)c;
    char codec[16] = "";
    char ldac_q[16] = "";
    int has_codec = json_str_to(params ? json_get(params, "codec") : NULL,
                                codec, sizeof(codec)) && codec[0];
    int has_ldac = json_str_to(params ? json_get(params, "ldac_quality") : NULL,
                               ldac_q, sizeof(ldac_q)) && ldac_q[0];
    if (!has_codec && !has_ldac) {
        fail(code, msg, "BAD_PARAMS", "codec or ldac_quality is required");
        return -1;
    }
    if (has_codec && bt_prefs_set_codec(codec) != 0) {
        fail(code, msg, "BAD_PARAMS",
             "codec must be auto/LDAC/aptX-HD/aptX/AAC/SBC");
        return -1;
    }
    if (has_ldac && bt_prefs_set_ldac_quality(ldac_q) != 0) {
        fail(code, msg, "BAD_PARAMS", "ldac_quality must be abr/hq/sq/mq");
        return -1;
    }
    int applied = 0;
    if (has_codec) applied = (bt_backend_set_codec(codec) == 0);
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_str(out, "preferred_codec", bt_prefs_codec());
    json_str(out, "ldac_quality", bt_prefs_ldac_quality());
    json_bool(out, "applied", applied);
    json_obj_close(out);
    return 0;
}

static char g_addon_err[160];

static int m_bt_addon_decide(RpcServer *srv, RpcClient *c,
                             const JsonVal *params, JsonWriter *out,
                             const char **code, const char **msg) {
    if (!c || (c->role != RPC_ROLE_PRIMARY && c->role != RPC_ROLE_CONTROLLER)) {
        fail(code, msg, "ROLE_TAKEN",
             "addon confirmation restricted to primary or controller");
        return -1;
    }
    char act_str[16] = "";
    BtAddonAction act = BT_ADDON_NONE;
    if (!params ||
        !json_str_to(json_get(params, "action"), act_str, sizeof(act_str)) ||
        bt_addon_action_parse(act_str, &act) != 0) {
        fail(code, msg, "BAD_PARAMS", "action must be install or remove");
        return -1;
    }
    const JsonVal *cv = json_get(params, "confirm");
    if (!cv || (cv->type != JSON_BOOL && cv->type != JSON_NUM)) {
        fail(code, msg, "BAD_PARAMS", "confirm boolean is required");
        return -1;
    }
    int confirm = (cv->type == JSON_BOOL ? cv->bval : cv->num != 0.0) ? 1 : 0;

    int rc = bt_addon_decide(act, confirm, g_addon_err, sizeof(g_addon_err));
    if (rc != 0) {
        const char *ec = rc == -EBUSY  ? "BUSY"
                       : rc == -ENOENT ? "NOT_FOUND"
                       : rc == -EINVAL ? "BAD_PARAMS"
                                       : "IO_ERROR";
        fail(code, msg, ec, g_addon_err[0] ? g_addon_err : "addon decision failed");
        return -1;
    }

    BtSnapshot bs;
    memset(&bs, 0, sizeof(bs));
    bt_backend_snapshot(&bs);
    int on = bs.powered && bs.state != BT_STATE_OFF;
    int active = bs.current[0] || bs.sink_connected;
    char ev[64];
    snprintf(ev, sizeof(ev), "{\"on\":%d,\"active\":%d}",
             on ? 1 : 0, active ? 1 : 0);
    rpc_server_emit(srv, "bt.changed", ev);

    BtAddonSnapshot as;
    bt_addon_snapshot(&as);
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_str(out, "action", bt_addon_action_name(act));
    json_bool(out, "confirm", confirm);
    json_int(out, "busy", as.busy);
    json_str(out, "result", as.result);
    json_int(out, "result_seq", as.result_seq);
    json_obj_close(out);
    return 0;
}

const RpcMethod rpc_bt_methods[] = {
    { "bt.get", m_bt_get },
    { "bt.power", m_bt_power },
    { "bt.scan", m_bt_scan },
    { "bt.pair", m_bt_pair },
    { "bt.connect", m_bt_connect },
    { "bt.forget", m_bt_forget },
    { "bt.set_auto_off", m_bt_set_auto_off },
    { "bt.set_codec", m_bt_set_codec },
    { "bt.addon_decide", m_bt_addon_decide },
    { NULL, NULL },
};
