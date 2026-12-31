/* core/rpc.c - framing, dispatch and error handling for the control plane.
 *
 * Deliberately transport-free (ADR-0100 D1): the socket calls live in
 * rpc_unix.c and the in-process duplex ring in rpc_inproc.c.  Both hand
 * bytes to rpc_client_feed() and both receive bytes through a RpcClient
 * write_fn, so the protocol state machine (framing, session_generation,
 * op ledger, event seq) is literally the same code on every target.
 */
#define _GNU_SOURCE
#include "daemon/rpc/rpc_internal.h"
#include "shared/wire/tap_shm.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "shared/wire/json.h"
#include "shared/log.h"

/* ---- connection lifecycle -------------------------------------------- */

void rpc_client_close(RpcServer *srv, RpcClient *c) {
    /* Idempotent: every slot that got here was handed out by a transport, so
     * this is also the single place a connection is given back - keeping
     * `srv->count` a true count of live connections instead of a growing
     * high-water mark. */
    if (!c || !c->used) return;
    if (c->release) c->release(c);
    free(c->line);
    memset(c, 0, sizeof(*c));
    c->fd = -1;
    if (srv && srv->count > 0) srv->count--;
}

int rpc_client_write(RpcServer *srv, RpcClient *c, const char *buf,
                     size_t len) {
    (void)srv;
    if (!c || !c->used || !c->write_fn || !buf) return -1;
    return c->write_fn(c, buf, len, 0);
}

int rpc_client_write_event(RpcServer *srv, RpcClient *c, const char *buf,
                           size_t len) {
    (void)srv;
    if (!c || !c->used || !c->write_fn || !buf) return -1;
    return c->write_fn(c, buf, len, 1);
}

static void send_error_to(RpcServer *srv, RpcClient *c, const char *id_json,
                          const char *code, const char *msg) {
    if (!c || !c->used) return;
    char buf[512];
    JsonWriter w;
    json_init(&w, buf, sizeof(buf));
    json_obj_open(&w, NULL);
    json_raw(&w, "id", id_json ? id_json : "null");
    json_obj_open(&w, "error");
    json_str(&w, "code", code ? code : "INTERNAL");
    json_str(&w, "message", msg ? msg : "internal error");
    json_obj_close(&w);
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (!doc) return;
    char line[560];
    int n = snprintf(line, sizeof(line), "%s\n", doc);
    if (n <= 0) return;
    /* An undeliverable error means the frontend is gone or not reading; drop
     * it rather than leaving the caller to keep talking to a dead socket. */
    if (rpc_client_write(srv, c, line, (size_t)n) != 0) rpc_client_close(srv, c);
}

/* Copy the request id verbatim so an error response can echo it.
 *
 * The id is attacker-controlled text that we paste straight into the response
 * envelope, so it is re-escaped here: `"` and `\` would otherwise break out of
 * the string and let a frontend inject JSON into its own error reply (bad for
 * any log/relay in between), and raw control bytes are invalid inside a JSON
 * string.  Output is capped at 96 bytes total; truncation keeps the quotes
 * intact so the envelope is still syntactically valid JSON. */
static void capture_id(const JsonVal *root, char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = 0;
    const JsonVal *id = json_get(root, "id");
    if (!id) return;
    if (id->type == JSON_NUM) {
        snprintf(out, cap, "%lld", (long long)id->num);
        return;
    }
    if (id->type != JSON_STR) return;

    char tmp[96];
    if (!json_str_to(id, tmp, sizeof(tmp))) return;

    size_t limit = cap - 1;                 /* reserve the NUL */
    if (limit > 96) limit = 96;             /* cap is 96 bytes total */
    if (limit < 3) return;                  /* cannot even hold "" */
    size_t n = 0;
    out[n++] = '"';
    for (const char *p = tmp; *p; p++) {
        unsigned char ch = (unsigned char)*p;
        char esc[8];
        size_t need;
        if (ch == '"' || ch == '\\') {
            esc[0] = '\\';
            esc[1] = (char)ch;
            need = 2;
        } else if (ch < 0x20) {
            snprintf(esc, sizeof(esc), "\\u%04x", (unsigned)ch);
            need = 6;
        } else {
            esc[0] = (char)ch;
            need = 1;
        }
        if (n + need + 2 > limit) break;    /* + closing quote and NUL */
        memcpy(out + n, esc, need);
        n += need;
    }
    out[n++] = '"';
    out[n] = 0;
}

/* ---- request handling ------------------------------------------------ */

/* Which methods count as user activity for the idle policy.
 *
 * This is an allowlist of *user intent* on purpose.  Read-only reads and
 * protocol replies must not refresh the screen/idle timers: the shell polls
 * power.battery every 5 s to paint the gauge, the daemon walks
 * state.snapshot once a second, and the frontend answers frontend.ack.  Any
 * of those reaching the state machine wakes the panel out of SCREEN_OFF and
 * keeps the autosleep gate closed (ZX300A, 2026-12-03: the screen came back on
 * a few seconds after a power-key off because of the battery poll).
 *
 * Forgetting a *read* here only stops it from moving the idle window; a new
 * user action must be added here or the idle timers ignore it.  Keep this in
 * sync when a user-facing method is added to the tables in rpc_methods.c. */
static int rpc_method_counts_as_activity(const char *method) {
    static const char *const intent[] = {
        /* transport / power */
        "power.poke",        "power.set",         "power.set_config",
        "power.set_screen",
        /* playback + queue */
        "playback.play",     "playback.pause",    "playback.toggle",
        "playback.stop",     "playback.next",     "playback.prev",
        "playback.seek",     "playback.set_mode",
        "queue.set",         "queue.play_index",  "queue.set_repeat",
        "queue.set_shuffle", "queue.set_shuffled",
        /* knobs */
        "volume.set",        "volume.step",       "volume.set_loudness",
        "eq.set_band",       "eq.set_preamp",     "eq.set_curve",
        "eq.apply",          "eq.restore",
        "eq.profile_load",   "eq.profile_save",   "eq.profile_rename",
        "eq.profile_delete",
        "route.set_mix",     "settings.set",      "display.set",
        "dsp.set_enabled",   "dsp.select",        "dsp.set_effect",
        "dsp.reset",         "dsp.set_routes",    "dsp.addon_decide",
        "dsp.addon_remove",  "frontend.prefs_set",
        /* device / session */
        "session.set",       "bt.connect",        "bt.pair",
        "bt.scan",           "bt.power",          "bt.addon_decide",
        "btsink.set",
        "wifi.power",        "wifi.scan",         "wifi.connect",
        "wifi.disconnect",   "wifi.forget",       "wifi.config",
        "airplay.enable",    "airplay.scan",      "airplay.connect",
        "airplay.disconnect",
        "web.set_mode",      "web.set_high_security", "web.pair_start",
        "web.pair_stop",     "web.confirm_decide", "web.revoke_all",
        "usbdac.set",        "storage.mount",     "storage.unmount",
        "storage.ums",       "storage.set_auto_mount",
        "system.enter_ums",  "system.shutdown",   "system.switch_frontend",
        "system.opt_reset",
        /* library */
        "library.scan",      "library.set_dir_ignored",
        NULL,
    };
    for (int i = 0; intent[i]; i++)
        if (!strcmp(intent[i], method)) return 1;
    return 0;
}

/* Explicit method allowlist for the SO_PEERCRED-verified `webd` role
 * (ADR-0103 D1).  Everything outside this list is denied even if `musicos-webd`
 * is compromised: no shutdown, no Wi-Fi/SSH changes, no UMS/storage writes, no
 * frontend switching, and no self-approval of device confirmations. */
static int rpc_method_allowed_for_webd(const char *method) {
    static const char *const allow[] = {
        "session.hello",      "session.ping",        "session.subscribe",
        "state.snapshot",     "system.info",         "system.op_result",
        "library.stats",      "library.list",        "library.dirs",
        "library.playlists",  "library.playlist_tracks",
        "library.scan_status", "library.scan",       "library.playlist_refresh",
        "storage.get",        "wifi.get",            "power.battery",
        "artwork.resolve",    "web.get",             "web.pair_stop",
        "web.lease",          "web.confirm_request", "web.quiesce_ack",
        /* Device tuning & configuration (PEQ, audio/playback settings, power, display). */
        "eq.get",             "eq.set_band",         "eq.set_preamp",
        "eq.set_curve",       "eq.apply",            "eq.restore",
        "eq.apply_result",    "eq.profile_list",     "eq.profile_load",
        "eq.profile_save",    "eq.profile_rename",   "eq.profile_delete",
        "settings.schema",    "settings.get",        "settings.set",
        "power.get",          "power.set_config",
        "display.get",        "display.set",
        "region.get",         "region.set",
        "dsp.get",            "dsp.set_enabled",     "dsp.select",
        "dsp.set_effect",     "dsp.reset",           "dsp.set_routes",
        "frontend.prefs_get", "frontend.prefs_set",
        NULL,
    };
    for (int i = 0; allow[i]; i++)
        if (!strcmp(allow[i], method)) return 1;
    return 0;
}

/* Dispatch one decoded request.  Split out so handle_line stays readable. */
static void dispatch(RpcServer *srv, RpcClient *c, const char *line, size_t len) {
    static JsonVal nodes[RPC_MAX_NODES];
    char idbuf[112];
    if (!c->used) return;       /* a failed send already dropped this client */
    JsonVal *root = json_parse(line, len, nodes, RPC_MAX_NODES);
    if (!root || root->type != JSON_OBJ) {
        send_error_to(srv, c, NULL, "BAD_REQUEST", "malformed JSON object");
        return;
    }
    capture_id(root, idbuf, sizeof(idbuf));

    char method[64];
    const JsonVal *mv = json_get(root, "method");
    if (!mv || !json_str_to(mv, method, sizeof(method))) {
        send_error_to(srv, c, idbuf[0] ? idbuf : NULL, "BAD_REQUEST",
                      "missing method");
        return;
    }
    if (!c->greeted && strcmp(method, "session.hello") != 0) {
        send_error_to(srv, c, idbuf[0] ? idbuf : NULL, "NOT_HELLO",
                      "session.hello must be the first request");
        return;
    }
    if (c->greeted && strcmp(method, "session.hello") == 0) {
        send_error_to(srv, c, idbuf[0] ? idbuf : NULL, "BAD_REQUEST",
                      "session.hello already completed on this connection");
        return;
    }

    const RpcMethod *m = rpc_find_method(method);
    if (!m) {
        send_error_to(srv, c, idbuf[0] ? idbuf : NULL, "METHOD_NOT_FOUND",
                      method);
        return;
    }
    if (c->greeted && c->role == RPC_ROLE_OBSERVER &&
        (rpc_method_is_mutating(method) || !strcmp(method, "frontend.ack"))) {
        send_error_to(srv, c, idbuf[0] ? idbuf : NULL, "ROLE_TAKEN",
                      "observer role is read-only");
        return;
    }
    if (c->greeted && c->role == RPC_ROLE_WEBD &&
        !rpc_method_allowed_for_webd(method)) {
        send_error_to(srv, c, idbuf[0] ? idbuf : NULL, "ROLE_TAKEN",
                      "webd role does not permit this method");
        return;
    }

    /* Only user intent wakes the panel.  The frontend polls route.get/bt.get/
     * storage.get/state.snapshot once a second to keep its caches fresh; if
     * those counted as activity the idle policy could never dim (and a
     * screen-off would be undone by the next poll). */
    if (rpc_method_counts_as_activity(method)) srv->request_seq++;

    /* The result is written into a growable scratch buffer: snapshots and
     * queue pages can be large. */
    char *result = malloc(RPC_MAX_LINE);
    if (!result) {
        send_error_to(srv, c, idbuf[0] ? idbuf : NULL, "INTERNAL",
                      "out of memory");
        return;
    }
    JsonWriter w;
    json_init(&w, result, RPC_MAX_LINE);
    const char *err_code = NULL;
    const char *err_msg = NULL;
    const JsonVal *params = json_get(root, "params");
    char op_id[40] = "";
    json_str_to(params ? json_get(params, "op_id") : NULL, op_id, sizeof(op_id));
    if (rpc_method_is_mutating(method) && !op_id[0]) {
        send_error_to(srv, c, idbuf[0] ? idbuf : NULL, "BAD_PARAMS",
                      "op_id is required for mutating requests");
        free(result);
        return;
    }
    /* Replay an already-recorded op_id before session_generation validation so
     * retries of epoch-advancing ops (e.g. queue.set) return their stored
     * outcome instead of a spurious STALE. */
    if (rpc_op_check_replay(srv, c, method, params,
                            idbuf[0] ? idbuf : NULL)) {
        free(result);
        return;
    }
    if (rpc_session_gate(srv, c, method, params,
                         idbuf[0] ? idbuf : NULL)) {
        free(result);
        return;
    }
    if (rpc_op_replay(srv, c, method, params, idbuf[0] ? idbuf : NULL)) {
        free(result);
        return;
    }
    if (rpc_media_dispatch(srv, c, method, params,
                           idbuf[0] ? idbuf : NULL, op_id)) {
        free(result);
        return;
    }
    if (rpc_eq_dispatch(srv, c, method, params,
                        idbuf[0] ? idbuf : NULL, op_id)) {
        free(result);
        return;
    }
    int rc = m->fn(srv, c, params, &w, &err_code, &err_msg);
    if (rc != 0) {
        /* A handler may have built its message in a local buffer (the settings
         * key, for example), so copy both strings before the frame is gone:
         * send_error_to() can emit events and close a client, which re-enters
         * the loop. */
        char codebuf[64];
        char msgbuf[256];
        snprintf(codebuf, sizeof(codebuf), "%s",
                 err_code ? err_code : "INTERNAL");
        snprintf(msgbuf, sizeof(msgbuf), "%s", err_msg ? err_msg : "failed");
        if (op_id[0]) rpc_op_finish_err(srv, op_id, codebuf, msgbuf);
        send_error_to(srv, c, idbuf[0] ? idbuf : NULL, codebuf, msgbuf);
        free(result);
        return;
    }
    const char *body = json_done(&w);
    if (!body) {
        send_error_to(srv, c, idbuf[0] ? idbuf : NULL, "INTERNAL",
                      "result does not fit");
        free(result);
        return;
    }

    if (op_id[0] && rpc_method_is_mutating(method))
        rpc_op_finish_ok(srv, op_id, body);
    rpc_send_success(srv, c, idbuf[0] ? idbuf : NULL, body);
    free(result);
}

/* Split the client buffer on newlines and dispatch every complete line. */
static void consume_lines(RpcServer *srv, RpcClient *c) {
    size_t start = 0;
    for (size_t i = 0; i < c->line_len; i++) {
        if (c->line[i] != '\n') continue;
        size_t len = i - start;
        while (len && (c->line[start + len - 1] == '\r')) len--;
        if (len > 0) dispatch(srv, c, c->line + start, len);
        /* dispatch() drops the connection when a reply cannot be delivered;
         * its buffers are gone, so stop splitting lines and leave the
         * remaining bytes for the transport to notice. */
        if (!c->used) return;
        start = i + 1;
    }
    if (start > 0) {
        memmove(c->line, c->line + start, c->line_len - start);
        c->line_len -= start;
    }
}

void rpc_client_feed(RpcServer *srv, RpcClient *c, const char *bytes,
                     size_t len) {
    if (!c || !c->used) return;
    if (!bytes || len == 0) {
        /* The AF_UNIX reader appends straight into c->line (no frame-sized stack
         * bounce); a NULL feed means "consume what is already buffered". */
        if (c->line) consume_lines(srv, c);
        return;
    }
    size_t off = 0;
    while (off < len) {
        if (!c->line) {
            c->line = malloc(RPC_MAX_LINE + 1);
            if (!c->line) {
                rpc_client_close(srv, c);
                return;
            }
            c->line_len = 0;
        }
        size_t room = RPC_MAX_LINE - c->line_len;
        size_t take = len - off;
        if (take > room) take = room;
        memcpy(c->line + c->line_len, bytes + off, take);
        c->line_len += take;
        off += take;
        consume_lines(srv, c);
        if (!c->used) return;
        /* A full buffer without a newline is not a frame we can ever parse. */
        if (c->line_len == RPC_MAX_LINE) {
            send_error_to(srv, c, NULL, "TOO_LARGE", "message exceeds 2 MiB");
            rpc_client_close(srv, c);
            return;
        }
    }
}

/* ---- public API ------------------------------------------------------ */

RpcServer *rpc_server_create(PlayerCore *core) {
    if (!core) return NULL;
    RpcServer *srv = calloc(1, sizeof(*srv));
    if (!srv) return NULL;
    srv->listen_fd = -1;
    srv->core = core;
    for (int i = 0; i < RPC_MAX_CLIENTS; i++) srv->clients[i].fd = -1;
    srv->started_ms = core_now_ms();
    snprintf(srv->shm_tap_path, sizeof(srv->shm_tap_path), "%s",
             MUSICOS_TAP_PATH);
    snprintf(srv->shm_scope_path, sizeof(srv->shm_scope_path), "%s-scope",
             MUSICOS_TAP_PATH);
    /* Instance identity: monotonic milliseconds, pid and the heap address are
     * enough to tell two daemon lifetimes apart and need no CLOCK_BOOTTIME
     * (which the wasm target does not provide). */
    srv->instance_id = ((uint64_t)core_now_ms() << 32) ^
                       ((uint64_t)getpid() << 16) ^
                       (uint64_t)(uintptr_t)srv;
    return srv;
}

void rpc_server_close(RpcServer *srv) {
    if (!srv) return;
    for (int i = 0; i < RPC_MAX_CLIENTS; i++)
        rpc_client_close(srv, &srv->clients[i]);
    if (srv->close_fn) srv->close_fn(srv);
    rpc_op_free(srv);
    free(srv);
}

void rpc_server_set_pm(RpcServer *srv, void *ctx, void (*touch)(void *ctx),
                       int (*battery)(void *ctx, PowerBattery *out),
                       void (*apply)(void *ctx, const PowerConfig *cfg)) {
    if (!srv) return;
    srv->pm_ctx = ctx;
    srv->pm_touch = touch;
    srv->pm_battery = battery;
    srv->pm_apply = apply;
}

void rpc_server_set_usbdac(RpcServer *srv, void *ctx, int (*enter)(void *ctx),
                           int (*leave)(void *ctx)) {
    if (!srv) return;
    srv->ud_ctx = ctx;
    srv->ud_enter = enter;
    srv->ud_leave = leave;
}

static int client_wants_event(const RpcClient *c, const char *event) {
    if (!c || !c->used || !c->greeted || !event) return 0;
    if (c->subscribe_all) return 1;
    for (int i = 0; i < c->sub_count; i++)
        if (!strcmp(c->subs[i], event)) return 1;
    return 0;
}

void rpc_send_event(RpcServer *srv, RpcClient *c, const char *event,
                    unsigned seq, const char *data_json) {
    if (!client_wants_event(c, event)) return;
    char gen[192];
    snprintf(gen, sizeof(gen),
             "{\"daemon_instance\":\"%016llx\",\"library_generation\":%lld,"
             "\"queue_epoch\":%lld}",
             (unsigned long long)srv->instance_id,
             (long long)library_generation(),
             (long long)srv->core->queue.queue_epoch);
    char head[384];
    int hn = snprintf(head, sizeof(head),
                      "{\"event\":\"%s\",\"seq\":%u,\"session_generation\":%s,"
                      "\"data\":", event, seq, gen);
    if (hn <= 0 || hn >= (int)sizeof(head)) return;

    /* Build head+payload+"}\n" in one buffer and send it once: a short write
     * in the middle of an event used to leave half a JSON line in the stream,
     * which desynchronises every later event on that connection.  The payload
     * is bounded by the snapshot builders, so the extra heap block is small
     * next to the line we are already sending. */
    size_t dlen = strlen(data_json);
    size_t total = (size_t)hn + dlen + 2;
    char *line = malloc(total);
    if (!line) return;      /* skip this event; the stream stays well formed */
    memcpy(line, head, (size_t)hn);
    memcpy(line + hn, data_json, dlen);
    line[hn + dlen] = '}';
    line[hn + dlen + 1] = '\n';

    /* Never park the daemon on one slow reader.  A connection that is simply
     * full only loses this event (the client detects the seq gap and re-pulls
     * a snapshot); only a partial write corrupts the stream and forces a
     * close.  (final review P0-05) */
    int rc = rpc_client_write_event(srv, c, line, total);
    int err = errno;
    free(line);
    if (rc != 0) {
        if (err == EAGAIN || err == EWOULDBLOCK) {
            LOG_I("rpc", "client %d busy: dropped %s\n", c->fd, event);
            return;
        }
        LOG_I("rpc", "client %d dropped: send failed (%s)\n", c->fd,
              strerror(err));
        rpc_client_close(srv, c);
    }
}

void rpc_server_emit(RpcServer *srv, const char *event, const char *data_json) {
    if (!srv || !event) return;
    ++srv->seq;
    /* Sequence numbers are connection-scoped (docs/frontend-protocol.md §6):
     * advance per-client seq only for events matching that client's filter so
     * filtered subscribers receive contiguous sequences without false gaps. */
    for (int i = 0; i < RPC_MAX_CLIENTS; i++) {
        RpcClient *c = &srv->clients[i];
        if (!client_wants_event(c, event)) continue;
        unsigned seq = ++c->event_seq;
        rpc_send_event(srv, c, event, seq, data_json ? data_json : "{}");
    }
}

unsigned rpc_server_touch_pokes(RpcServer *srv) {
    return srv ? srv->touch_pokes : 0;
}

uint64_t rpc_server_instance_id(RpcServer *srv) { return srv ? srv->instance_id : 0; }

unsigned rpc_server_request_seq(RpcServer *srv) {
    return srv ? srv->request_seq : 0;
}

int rpc_server_has_primary(RpcServer *srv) {
    if (!srv) return 0;
    for (int i = 0; i < RPC_MAX_CLIENTS; i++)
        if (srv->clients[i].used && srv->clients[i].is_primary) return 1;
    return 0;
}

int rpc_server_client_count(RpcServer *srv) {
    return srv ? srv->count : 0;
}
