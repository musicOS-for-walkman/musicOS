/* core/rpc_ack.c - the frontend acknowledgement handshake.
 *
 * Kept out of rpc.c for the 600-line ratchet.  Every request carries a
 * transition id; only a matching (event,id) from the primary frontend
 * completes it (2026-12-03 final review P1-10).
 */
#define _GNU_SOURCE
#include "daemon/rpc/rpc_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void send_line(RpcServer *srv, RpcClient *c, const char *buf,
                      size_t n) {
    if (!srv || !c || !c->used) return;
    (void)rpc_client_write(srv, c, buf, n);
}

int rpc_validate_session(RpcServer *srv, const JsonVal *params,
                         const char **code, const char **msg);

int rpc_method_is_mutating(const char *method);

unsigned rpc_server_request_ack(RpcServer *srv, const char *event,
                                const char *data_json, int timeout_ms) {
    if (!srv || !event) return 0;
    unsigned id = ++srv->ack_seq;
    snprintf(srv->ack_event, sizeof(srv->ack_event), "%s", event);
    srv->ack_id = id;
    srv->ack_pending = 1;
    srv->ack_received = 0;
    srv->ack_deadline_ms = core_now_ms() + (uint32_t)(timeout_ms > 0 ? timeout_ms : 0);
    /* Append the transition id to the event payload (it is always an object). */
    const char *in = data_json && data_json[0] ? data_json : "{}";
    size_t n = strlen(in);
    char buf[512];
    if (n == 2 && in[0] == '{' && in[1] == '}')
        snprintf(buf, sizeof(buf), "{\"ack_id\":%u}", id);
    else if (n > 0 && in[n - 1] == '}')
        snprintf(buf, sizeof(buf), "%.*s,\"ack_id\":%u}", (int)(n - 1), in, id);
    else
        snprintf(buf, sizeof(buf), "{\"ack_id\":%u}", id);
    rpc_server_emit(srv, event, buf);
    return id;
}

int rpc_server_ack(RpcServer *srv, const char *event, unsigned id) {
    if (!srv || !srv->ack_pending || !event) return 0;
    if (strcmp(srv->ack_event, event) != 0) return 0;
    if (id == 0 || id != srv->ack_id) return 0;
    /* A late ACK must not complete a newer transition (spec E06). */
    if ((int32_t)(core_now_ms() - srv->ack_deadline_ms) > 0) return 0;
    srv->ack_received = 1;
    return 1;
}

static void ack_finish(RpcServer *srv, int acked) {
    char buf[96];
    snprintf(buf, sizeof(buf),
             "{\"event\":\"%s\",\"ack_id\":%u,\"acked\":%d}",
             srv->ack_event, srv->ack_id, acked ? 1 : 0);
    srv->ack_pending = 0;
    srv->ack_received = 0;
    rpc_server_emit(srv, "power.screen_applied", buf);
}

int rpc_server_ack_tick(RpcServer *srv, int *acked) {
    if (!srv || !srv->ack_pending) return 0;
    if (srv->ack_received) {
        if (acked) *acked = 1;
        ack_finish(srv, 1);
        return 1;
    }
    int32_t left = (int32_t)(srv->ack_deadline_ms - core_now_ms());
    if (left > 0) return 0;
    if (acked) *acked = 0;
    ack_finish(srv, 0);
    return 1;
}

int rpc_method_is_mutating(const char *method) {
    static const char *reads[] = {
        "power.get", "power.battery", "volume.get", "settings.get",
        "settings.schema", "eq.get", "display.get", "region.get", "bt.get", "wifi.get",
        "airplay.get", "web.get",
        "state.snapshot", "system.info", "system.opt_usage", "queue.get", "storage.get",
        "usbdac.get", "usbdac.scope", "btsink.get", "btsink.scope",
        "route.get", "artwork.resolve",
        "loudness.get", "library.stats", "library.scan_status",
        "eq.apply_result", "eq.profile_list", "frontend.prefs_get", "dsp.get",
        NULL
    };
    for (int i = 0; reads[i]; i++)
        if (!strcmp(method, reads[i])) return 0;
    /* ACK and webd service lifecycle hooks are keyed by transition/confirm/
     * quiesce IDs rather than media commit points; role checks enforce access. */
    if (!strcmp(method, "frontend.ack") ||
        !strcmp(method, "web.lease") ||
        !strcmp(method, "web.confirm_request") ||
        !strcmp(method, "web.quiesce_ack") ||
        !strcmp(method, "web.sync_hosts"))
        return 0;
    return !strncmp(method, "playback.", 9) ||
           !strncmp(method, "queue.", 6) ||
           !strncmp(method, "volume.", 7) ||
           !strncmp(method, "settings.", 9) ||
           !strncmp(method, "power.", 6) ||
           !strncmp(method, "storage.", 8) ||
           !strncmp(method, "usb.", 4) ||
           !strncmp(method, "eq.", 3) ||
           !strncmp(method, "dsp.", 4) ||
           !strncmp(method, "route.", 6) ||
           !strncmp(method, "btsink.", 7) ||
           !strncmp(method, "usbdac.", 7) ||
           !strncmp(method, "artwork.", 8) ||
           !strncmp(method, "display.", 8) ||
           !strncmp(method, "region.", 7) ||
           !strncmp(method, "audio.", 6) ||
           !strcmp(method, "library.playlist_refresh") ||
           !strcmp(method, "session.set") ||
           !strncmp(method, "bt.", 3) ||
           !strncmp(method, "wifi.", 5) ||
           !strncmp(method, "airplay.", 8) ||
           !strncmp(method, "web.", 4) ||
           !strcmp(method, "frontend.settings_register") ||
           !strcmp(method, "frontend.prefs_set") ||
           !strcmp(method, "frontend.ack") ||
           !strcmp(method, "library.scan") ||
           !strcmp(method, "library.rebuild") ||
           !strcmp(method, "library.set_dir_ignored") ||
           !strcmp(method, "loudness.request") ||
           !strcmp(method, "system.switch_frontend") ||
           !strcmp(method, "system.opt_reset") ||
           !strncmp(method, "system.shutdown", 15) ||
           !strncmp(method, "system.enter_ums", 16);
}

int rpc_validate_session(RpcServer *srv, const JsonVal *params,
                         const char **code, const char **msg) {
    const JsonVal *sg = params ? json_get(params, "session_generation") : NULL;
    if (!sg || sg->type != JSON_OBJ) {
        if (code) *code = "BAD_PARAMS";
        if (msg) *msg = "session_generation is required";
        return -1;
    }
    char id[24] = "";
    json_str_to(json_get(sg, "daemon_instance"), id, sizeof(id));
    const JsonVal *lv = json_get(sg, "library_generation");
    const JsonVal *qv = json_get(sg, "queue_epoch");
    if (!lv || lv->type != JSON_NUM || !qv || qv->type != JSON_NUM ||
        lv->num != (double)(long long)lv->num ||
        qv->num != (double)(long long)qv->num) {
        if (code) *code = "BAD_PARAMS";
        if (msg) *msg = "generation fields must be integers";
        return -1;
    }
    int lib = (int)lv->num;
    int qe = (int)qv->num;
    if (!id[0] || lib < 0 || qe < 0) {
        if (code) *code = "BAD_PARAMS";
        if (msg) *msg = "incomplete session_generation";
        return -1;
    }
    char want[24];
    snprintf(want, sizeof(want), "%016llx",
             (unsigned long long)srv->instance_id);
    if (strcmp(id, want) != 0 ||
        (unsigned)lib != library_generation() ||
        (unsigned)qe != srv->core->queue.queue_epoch) {
        if (code) *code = "STALE";
        if (msg) *msg = "session_generation no longer matches";
        return -1;
    }
    return 0;
}

void rpc_client_send_error(RpcServer *srv, RpcClient *c, const char *id,
                           const char *code, const char *msg) {
    /* Error text can carry a handler-provided string (a settings key, a
     * storage/BlueZ message).  Build the envelope with the JSON writer so
     * quotes/backslashes/control bytes cannot break the NDJSON frame. */
    char buf[1024];
    JsonWriter w;
    json_init(&w, buf, sizeof(buf));
    json_obj_open(&w, NULL);
    json_raw(&w, "id", id ? id : "null");
    json_obj_open(&w, "error");
    json_str(&w, "code", code ? code : "INTERNAL");
    json_str(&w, "message", msg ? msg : "failed");
    json_obj_close(&w);
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (!doc) return;      /* oversized message: dropping beats a torn frame */
    char line[1088];
    int n = snprintf(line, sizeof(line), "%s\n", doc);
    if (n > 0) send_line(srv, c, line, (size_t)n);
}

void rpc_client_send_result(RpcServer *srv, RpcClient *c, const char *id,
                            const char *body) {
    size_t need = strlen(body ? body : "{}") + (id ? strlen(id) : 0) + 32;
    char *env = malloc(need);
    if (!env) return;
    int n = snprintf(env, need, "{\"id\":%s,\"result\":%s}\n",
                     id ? id : "null", body ? body : "{}");
    if (n > 0) send_line(srv, c, env, (size_t)n);
    free(env);
}

int rpc_session_gate(RpcServer *srv, RpcClient *c, const char *method,
                     const JsonVal *params, const char *id) {
    if (!rpc_method_is_mutating(method)) return 0;
    const char *code = NULL, *msg = NULL;
    if (rpc_validate_session(srv, params, &code, &msg) == 0) return 0;
    rpc_client_send_error(srv, c, id, code ? code : "BAD_PARAMS",
                          msg ? msg : "session_generation required");
    return 1;
}
