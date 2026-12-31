/* frontend/src/mf_proto.c - handshake, response/event dispatch and the
 * protocol state machine (ADR-0100 D3).
 *
 * Every line the daemon writes is either a response carrying our request id
 * or an event with `event` + `seq`.  Which one is decided by the JSON parser,
 * never by scanning bytes (a title or path may contain "result":).
 */
#include "mf_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *role_name(MfRole role) {
    switch (role) {
    case MF_ROLE_PRIMARY: return "primary";
    case MF_ROLE_CONTROLLER: return "controller";
    default: return "observer";
    }
}

void mf__emit(MfClient *mf, MfEvent *ev) {
    if (!mf || !mf->cfg.on_event) return;
    mf->cfg.on_event(mf->cfg.user_ctx, ev);
}

MfError mf__start_handshake(MfClient *mf) {
    char params[512];
    JsonWriter w;
    json_init(&w, params, sizeof(params));
    json_obj_open(&w, NULL);
    json_str(&w, "client",
             (mf->cfg.client_name && mf->cfg.client_name[0])
                 ? mf->cfg.client_name
                 : "mf-client");
    json_str(&w, "role", role_name(mf->cfg.role));
    json_int(&w, "protocol_version", MF_PROTOCOL_VERSION);
    json_arr_open(&w, "subscribe");
    json_str(&w, NULL, "*");
    json_arr_close(&w);
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (!doc) {
        mf__seterr(mf, MF_ERR_PROTOCOL, "hello params overflow");
        return MF_ERR_PROTOCOL;
    }
    MfError rc = mf__enqueue(mf, MF_REQ_HELLO, 0, NULL, "session.hello", doc);
    if (rc != MF_OK) mf__seterr(mf, rc, "cannot queue session.hello");
    return rc;
}

void mf__fill_hello(MfClient *mf, const JsonVal *root) {
    if (!mf || !root) return;
    memset(&mf->hello, 0, sizeof(mf->hello));
    mf->hello.protocol_version =
        (int32_t)json_int_or(json_get(root, "protocol_version"), 0);
    mf__json_str(json_get(root, "device"), mf->hello.device,
                 sizeof(mf->hello.device));
    const JsonVal *panel = json_get(root, "panel");
    mf->hello.panel_width =
        (int32_t)json_int_or(json_get(panel, "width"), 0);
    mf->hello.panel_height =
        (int32_t)json_int_or(json_get(panel, "height"), 0);
    mf__json_str(json_get(root, "shm_tap_path"), mf->hello.shm_tap_path,
                 sizeof(mf->hello.shm_tap_path));
    mf__json_str(json_get(root, "shm_scope_path"), mf->hello.shm_scope_path,
                 sizeof(mf->hello.shm_scope_path));
    mf__json_str(json_get(root, "shm_sfx_path"), mf->hello.shm_sfx_path,
                 sizeof(mf->hello.shm_sfx_path));
    mf->hello.sfx_epoch = (uint32_t)json_int_or(json_get(root, "sfx_epoch"), 0);
    const JsonVal *caps = json_get(root, "capabilities");
    if (caps && caps->type == JSON_ARR) {
        for (const JsonVal *v = caps->child; v; v = v->next) {
            char name[32];
            if (!mf__json_str(v, name, sizeof(name))) continue;
            if (!strcmp(name, "bt_source")) mf->hello.capabilities |= MF_CAP_BT_SOURCE;
            else if (!strcmp(name, "bt_sink")) mf->hello.capabilities |= MF_CAP_BT_SINK;
            else if (!strcmp(name, "usbdac")) mf->hello.capabilities |= MF_CAP_USBDAC;
            else if (!strcmp(name, "mix")) mf->hello.capabilities |= MF_CAP_MIX;
            else if (!strcmp(name, "ums")) mf->hello.capabilities |= MF_CAP_UMS;
            else if (!strcmp(name, "hw_peq")) mf->hello.capabilities |= MF_CAP_HW_PEQ;
            else if (!strcmp(name, "dsp")) mf->hello.capabilities |= MF_CAP_DSP;
        }
    }
    const JsonVal *sg = json_get(root, "session_generation");
    mf__json_str(json_get(sg, "daemon_instance"), mf->hello.daemon_instance,
                 sizeof(mf->hello.daemon_instance));
    mf->hello.seq = (uint32_t)json_int_or(json_get(root, "seq"), 0);
    mf->hello_valid = true;
}

static bool proto_bool(const JsonVal *v, bool def) {
    if (!v) return def;
    if (v->type == JSON_BOOL) return v->bval;
    if (v->type == JSON_NUM) return v->num != 0;
    return def;
}

static void emit_control_event(MfClient *mf, const JsonVal *root,
                               const char *name) {
    const JsonVal *data = json_get(root, "data");
    MfEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.seq = (uint32_t)json_int_or(json_get(root, "seq"), 0);
    if (!strcmp(name, "power.wake")) {
        ev.kind = MF_EV_POWER_WAKE;
        ev.u.wake.resume = proto_bool(json_get(data, "resume"), false);
        mf__emit(mf, &ev);
    } else if (!strcmp(name, "power.screen_off") ||
               !strcmp(name, "power.screen_on")) {
        ev.kind = MF_EV_SCREEN_TRANSITION;
        ev.u.screen.on = !strcmp(name, "power.screen_off") ? false : true;
        ev.u.screen.resume = proto_bool(json_get(data, "resume"), false);
        ev.u.screen.ack_id = (uint32_t)json_int_or(json_get(data, "ack_id"), 0);
        ev.u.screen.timeout_ms = (int32_t)json_int_or(
            json_get(data, "timeout_ms"), 0);
        snprintf(ev.u.screen.name, sizeof(ev.u.screen.name), "%s", name);
        mf__emit(mf, &ev);
    } else if (!strcmp(name, "power.suspend_resume")) {
        ev.kind = MF_EV_SUSPEND_RESUME;
        ev.u.suspend.ack_id = (uint32_t)json_int_or(json_get(data, "ack_id"), 0);
        mf__emit(mf, &ev);
    } else if (!strcmp(name, "power.dialog")) {
        ev.kind = MF_EV_POWER_DIALOG;
        ev.u.dialog.open = proto_bool(json_get(data, "open"), true);
        mf__emit(mf, &ev);
    } else if (!strcmp(name, "power.dialog_close")) {
        ev.kind = MF_EV_POWER_DIALOG;
        ev.u.dialog.open = false;
        mf__emit(mf, &ev);
    }
}

void mf__resync_ev_clear(MfClient *mf) {
    if (!mf) return;
    for (int i = 0; i < mf->resync_ev_count; i++)
        free(mf->resync_evs[i].line);
    free(mf->resync_evs);
    mf->resync_evs = NULL;
    mf->resync_ev_count = 0;
    mf->resync_ev_cap = 0;
    mf->resync_ev_bytes = 0;
    mf->resync_ev_overflow = false;
}

static void resync_ev_push(MfClient *mf, uint32_t seq, const char *line,
                           size_t len) {
    if (!mf || !mf->fetch_active || seq == 0 || !line || len == 0) return;
    if (seq <= (uint32_t)mf->staging.seq) return;
    if (mf->resync_ev_overflow) return;
    if (mf->resync_ev_count >= MF_RESYNC_EVENT_CAP ||
        mf->resync_ev_bytes + len > MF_RESYNC_EVENT_BYTES) {
        mf->resync_ev_overflow = true;
        return;
    }
    if (mf->resync_ev_count >= mf->resync_ev_cap) {
        int ncap = mf->resync_ev_cap ? mf->resync_ev_cap * 2 : 16;
        if (ncap > MF_RESYNC_EVENT_CAP) ncap = MF_RESYNC_EVENT_CAP;
        MfBufferedEvent *p =
            realloc(mf->resync_evs, (size_t)ncap * sizeof(*p));
        if (!p) {
            mf->resync_ev_overflow = true;
            return;
        }
        mf->resync_evs = p;
        mf->resync_ev_cap = ncap;
    }
    char *copy = malloc(len + 1);
    if (!copy) {
        mf->resync_ev_overflow = true;
        return;
    }
    memcpy(copy, line, len);
    copy[len] = 0;
    MfBufferedEvent *slot = &mf->resync_evs[mf->resync_ev_count++];
    slot->seq = seq;
    slot->line = copy;
    slot->len = len;
    mf->resync_ev_bytes += len;
}

void mf__resync_ev_replay(MfClient *mf) {
    if (!mf) return;
    bool overflow = mf->resync_ev_overflow;
    MfBufferedEvent *evs = mf->resync_evs;
    int count = mf->resync_ev_count;
    mf->resync_evs = NULL;
    mf->resync_ev_count = 0;
    mf->resync_ev_cap = 0;
    mf->resync_ev_bytes = 0;
    mf->resync_ev_overflow = false;

    for (int i = 0; i < count; i++) {
        if (!mf->tp_open || mf->sync != MF_SYNC_ONLINE) break;
        uint32_t seq = evs[i].seq;
        if (seq == 0 || (mf->expected_seq && seq < mf->expected_seq)) continue;
        if (mf->expected_seq && seq != mf->expected_seq) {
            if (seq > mf->max_seen_seq) mf->max_seen_seq = seq;
            mf__enter_resync(mf, MF_SYNC_REASON_SEQUENCE_GAP,
                             "event sequence gap during resync");
            break;
        }
        JsonVal *root =
            json_parse(evs[i].line, evs[i].len, mf->arena, MF_JSON_NODES);
        if (!root || root->type != JSON_OBJ) {
            mf__enter_resync(mf, MF_SYNC_REASON_SEQUENCE_GAP,
                             "buffered resync event failed to parse");
            break;
        }
        MfCommitPoint ev_cp;
        if (mf__parse_commit_json(json_get(root, "session_generation"), &ev_cp) &&
            (strcmp(ev_cp.daemon_instance, mf->view.commit.daemon_instance) != 0 ||
             ev_cp.library_generation != mf->view.commit.library_generation)) {
            mf__enter_resync(mf, MF_SYNC_REASON_SEQUENCE_GAP,
                             "library generation changed during resync");
            break;
        }
        char name[64];
        if (!mf__json_str(json_get(root, "event"), name, sizeof(name)))
            continue;
        mf->expected_seq = seq + 1;
        if (seq > mf->max_seen_seq) mf->max_seen_seq = seq;
        mf__apply_event(mf, root, name, false);
    }
    if (overflow && mf->tp_open && mf->sync == MF_SYNC_ONLINE) {
        mf__enter_resync(mf, MF_SYNC_REASON_SEQUENCE_GAP,
                         "resync event buffer overflow");
    }
    for (int i = 0; i < count; i++) free(evs[i].line);
    free(evs);
}

void mf__handle_event(MfClient *mf, const JsonVal *root, const char *line,
                      size_t len) {
    char name[64];
    if (!mf__json_str(json_get(root, "event"), name, sizeof(name))) return;
    uint32_t seq = (uint32_t)json_int_or(json_get(root, "seq"), 0);

    if (mf->sync != MF_SYNC_ONLINE) {
        /* Buffer post-snapshot events until the shadow replica commits so
         * state mutations during pagination are applied in order instead of
         * silently dropped.  Control events still fire immediately so panel
         * ACKs never miss their 500 ms deadline. */
        if (seq > mf->max_seen_seq) mf->max_seen_seq = seq;
        resync_ev_push(mf, seq, line, len);
        emit_control_event(mf, root, name);
        return;
    }
    if (seq == 0) return;   /* events always carry a connection sequence */
    if (mf->expected_seq && seq < mf->expected_seq) return;   /* late duplicate */
    if (mf->expected_seq && seq != mf->expected_seq) {
        if (seq > mf->max_seen_seq) mf->max_seen_seq = seq;
        mf__enter_resync(mf, MF_SYNC_REASON_SEQUENCE_GAP,
                         "event sequence gap");
        return;
    }
    mf->expected_seq = seq + 1;
    if (seq > mf->max_seen_seq) mf->max_seen_seq = seq;
    mf__apply_event(mf, root, name, true);
}

static void read_error(const JsonVal *root, MfError *code, char *name,
                       size_t name_cap, char *msg, size_t msg_cap) {
    const JsonVal *e = json_get(root, "error");
    char cbuf[32];
    mf__json_str(json_get(e, "code"), cbuf, sizeof(cbuf));
    mf__json_str(json_get(e, "message"), msg, msg_cap);
    if (!cbuf[0]) snprintf(cbuf, sizeof(cbuf), "INTERNAL");
    *code = mf_error_from_code(cbuf);
    snprintf(name, name_cap, "%s", cbuf);
}

static void handle_hello(MfClient *mf, const JsonVal *root,
                         const JsonVal *errv) {
    if (errv) {
        MfError code;
        char name[32], msg[MF_MAX_MESSAGE];
        read_error(root, &code, name, sizeof(name), msg, sizeof(msg));
        /* A rejected handshake leaves the connection unusable (the daemon
         * may even keep the socket open).  Retire it now so the reconnect
         * path can retry instead of parking in MF_SYNC_CONNECTING. */
        mf__drop_connection(mf, MF_SYNC_REASON_IO, code, msg);
        return;
    }
    const JsonVal *res = json_get(root, "result");
    if (!res || !mf__parse_view(mf, res, &mf->staging)) {
        mf__drop_connection(mf, MF_SYNC_REASON_IO, MF_ERR_PROTOCOL,
                            "hello snapshot is not a complete generation");
        return;
    }
    mf__fill_hello(mf, res);
    mf->hello_done = true;
    mf__op_on_hello(mf);
    uint32_t seq = (uint32_t)mf->staging.seq;
    mf__start_fetch(mf, true, seq);
}

static void handle_snapshot(MfClient *mf, const JsonVal *root,
                            const JsonVal *errv) {
    uint32_t now = mf__now(mf);
    if (errv) {
        MfError code;
        char name[32], msg[MF_MAX_MESSAGE];
        read_error(root, &code, name, sizeof(name), msg, sizeof(msg));
        mf->resync_req_pending = false;
        mf->resync_next_ms = now + MF_RESYNC_INTERVAL_MS;
        mf__seterr(mf, code, msg);
        return;
    }
    const JsonVal *res = json_get(root, "result");
    if (!res || !mf__parse_view(mf, res, &mf->staging)) {
        mf->resync_req_pending = false;
        mf->resync_next_ms = now + MF_RESYNC_INTERVAL_MS;
        mf__seterr(mf, MF_ERR_PROTOCOL, "resync snapshot is not a complete generation");
        return;
    }
    mf->resync_req_pending = false;
    uint32_t seq = (uint32_t)mf->staging.seq;
    mf__start_fetch(mf, false, seq);
}

static void handle_op_result(MfClient *mf, const char *op_str,
                             const JsonVal *root, const JsonVal *errv) {
    MfOpSlot *slot = mf__op_find_str(mf, op_str);
    if (!slot) return;
    if (errv) {
        MfError code;
        char name[32], msg[MF_MAX_MESSAGE];
        read_error(root, &code, name, sizeof(name), msg, sizeof(msg));
        if (code == MF_ERR_NOT_FOUND)
            mf__op_set(mf, slot, MF_OP_OUTCOME_UNKNOWN,
                       MF_ERR_OUTCOME_UNKNOWN, "OUTCOME_UNKNOWN",
                       "operation is no longer in the daemon ledger");
        else
            mf__op_set(mf, slot, MF_OP_REJECTED, code, name, msg);
        return;
    }
    const JsonVal *res = json_get(root, "result");
    char state[24] = "";
    mf__json_str(json_get(res, "state"), state, sizeof(state));
    if (!strcmp(state, "pending")) {
        slot->state = MF_OP_PENDING;
        slot->poll_armed = true;
        slot->next_poll_ms = mf__now(mf) + MF_OP_POLL_INTERVAL_MS;
        return;
    }
    if (!strcmp(state, "ok")) {
        mf__op_set(mf, slot, MF_OP_APPLIED, MF_OK, NULL, NULL);
        return;
    }
    if (!strcmp(state, "error")) {
        char cname[32] = "INTERNAL", msg[MF_MAX_MESSAGE] = "";
        mf__json_str(json_get(res, "code"), cname, sizeof(cname));
        mf__json_str(json_get(res, "message"), msg, sizeof(msg));
        mf__op_set(mf, slot, MF_OP_REJECTED, mf_error_from_code(cname), cname,
                   msg);
        return;
    }
    mf__op_set(mf, slot, MF_OP_OUTCOME_UNKNOWN, MF_ERR_OUTCOME_UNKNOWN,
               "OUTCOME_UNKNOWN", "operation result is not interpretable");
}

static void handle_call(MfClient *mf, MfOpId op, const JsonVal *root,
                        const JsonVal *errv) {
    MfOpSlot *slot = op ? mf__op_find(mf, op) : NULL;
    if (errv) {
        MfError code;
        char name[32], msg[MF_MAX_MESSAGE];
        read_error(root, &code, name, sizeof(name), msg, sizeof(msg));
        if (slot) {
            MfOpState st = code == MF_ERR_STALE ? MF_OP_STALE : MF_OP_REJECTED;
            mf__op_set(mf, slot, st, code, name, msg);
        }
        mf__seterr(mf, code, msg);
        if (code == MF_ERR_STALE && slot)
            mf__enter_resync(mf, MF_SYNC_REASON_STALE,
                             "daemon rejected a stale commit point");
        return;
    }
    if (!slot) return;   /* read-only call (ACK, library read, ...) */
    const JsonVal *res = json_get(root, "result");
    const JsonVal *pend = res ? json_get(res, "pending") : NULL;
    int is_pending = 0;
    if (pend && pend->type == JSON_BOOL) is_pending = pend->bval;
    else if (pend && pend->type == JSON_NUM) is_pending = pend->num != 0;
    if (is_pending) {
        slot->state = MF_OP_PENDING;
        slot->poll_armed = true;
        slot->next_poll_ms = mf__now(mf) + MF_OP_POLL_INTERVAL_MS;
        return;
    }
    mf__op_set(mf, slot, MF_OP_APPLIED, MF_OK, NULL, NULL);
}

static void handle_library_summary(MfClient *mf, const JsonVal *root,
                                    const JsonVal *errv) {
    mf->refresh_pending = false;
    if (errv || !root || root->type != JSON_OBJ) return;
    char inst[MF_MAX_DAEMON_INSTANCE] = "";
    mf__json_str(json_get(root, "daemon_instance"), inst, sizeof(inst));
    long long gen = json_int_or(json_get(root, "generation"), -1);
    if (strcmp(inst, mf->view.commit.daemon_instance) != 0 ||
        gen < 0 || (uint32_t)gen != mf->view.commit.library_generation) {
        mf__enter_resync(mf, MF_SYNC_REASON_SEQUENCE_GAP,
                         "library generation changed");
        return;
    }
    mf->view.library.tracks =
        json_int_or(json_get(root, "total"), mf->view.library.tracks);
    mf->view.library.visible =
        json_int_or(json_get(root, "visible"), mf->view.library.visible);
    const JsonVal *scan = json_get(root, "scanning");
    if (scan)
        mf->view.library.scanning =
            scan->type == JSON_BOOL ? scan->bval : scan->num != 0;
    mf->view.library.scan_done =
        (int32_t)json_int_or(json_get(root, "scan_done"),
                             mf->view.library.scan_done);
    mf->view.library.scan_total =
        (int32_t)json_int_or(json_get(root, "scan_total"),
                             mf->view.library.scan_total);
    mf->view.dirty |= MF_DIRTY_LIBRARY;
    mf__emit_ext(mf, MF_EXT_LIBRARY, MF_DIRTY_LIBRARY);
}

static void handle_artwork(MfClient *mf, const MfRequest *req,
                           const JsonVal *root, const JsonVal *errv) {
    MfEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = MF_EV_ARTWORK_READY;
    ev.seq = mf->view.seq;
    snprintf(ev.u.artwork.source_path, sizeof(ev.u.artwork.source_path), "%s",
             req->path);
    /* Key the answer by the requested edge, not the decoded image width: a
     * small source may answer a 448 request with 300px, and the UI still
     * needs to cache it under the size it asked for. */
    ev.u.artwork.side = req->aux > 0 ? req->aux : 0;
    if (errv) {
        MfError code;
        char name[32], msg[MF_MAX_MESSAGE];
        read_error(root, &code, name, sizeof(name), msg, sizeof(msg));
        mf__seterr(mf, code, msg);
        snprintf(ev.u.artwork.path, sizeof(ev.u.artwork.path), "%s",
                 req->path);
        ev.u.artwork.ready = false;
        mf__emit(mf, &ev);
        return;
    }
    const JsonVal *res = json_get(root, "result");
    const JsonVal *pend = res ? json_get(res, "pending") : NULL;
    int is_pending = 0;
    if (pend && pend->type == JSON_BOOL) is_pending = pend->bval;
    else if (pend && pend->type == JSON_NUM) is_pending = pend->num != 0;
    if (is_pending) return;   /* artwork.ready will follow */
    char file[MF_MAX_PATH] = "";
    mf__json_str(json_get(res, "path"), file, sizeof(file));
    if (!file[0]) {
        ev.u.artwork.ready = false;
        snprintf(ev.u.artwork.path, sizeof(ev.u.artwork.path), "%s",
                 req->path);
        mf__emit(mf, &ev);
        return;
    }
    snprintf(ev.u.artwork.path, sizeof(ev.u.artwork.path), "%s", file);
    ev.u.artwork.width = (int32_t)json_int_or(json_get(res, "width"), 0);
    ev.u.artwork.height = (int32_t)json_int_or(json_get(res, "height"), 0);
    if (ev.u.artwork.side <= 0) ev.u.artwork.side = ev.u.artwork.width;
    ev.u.artwork.ready = true;
    mf__emit(mf, &ev);
}

void mf__handle_response(MfClient *mf, MfRequest *req, const JsonVal *root) {
    MfReqKind kind = req->kind;
    MfOpId op = req->op;
    int aux = req->aux;
    bool is_fetch = req->fetch;
    char op_str[MF_OP_ID_LEN];
    char path[MF_MAX_PATH];
    snprintf(op_str, sizeof(op_str), "%s", req->op_str);
    snprintf(path, sizeof(path), "%s", req->path);
    MfRequest saved = *req;
    saved.path[0] = 0;
    snprintf(saved.path, sizeof(saved.path), "%s", path);
    const JsonVal *errv = json_get(root, "error");
    const JsonVal *res = json_get(root, "result");
    mf__req_release(mf, req);

    switch (kind) {
    case MF_REQ_HELLO:
        handle_hello(mf, root, errv);
        break;
    case MF_REQ_SNAPSHOT:
        handle_snapshot(mf, root, errv);
        break;
    case MF_REQ_OP_RESULT:
        handle_op_result(mf, op_str, root, errv);
        break;
    case MF_REQ_LIB_PAGE:
    case MF_REQ_DIRS:
    case MF_REQ_PLAYLISTS:
    case MF_REQ_SETTINGS:
    case MF_REQ_ROUTE:
    case MF_REQ_STORAGE:
    case MF_REQ_BT:
    case MF_REQ_WIFI:
    case MF_REQ_AIRPLAY:
    case MF_REQ_WEB:
    case MF_REQ_BTSINK:
    case MF_REQ_USBDAC:
    case MF_REQ_EQ:
    case MF_REQ_DISPLAY:
    case MF_REQ_REGION:
    case MF_REQ_POWER_CONFIG:
        if (is_fetch) {
            if (mf->fetch_active)
                mf__fetch_response(mf, kind, aux, res ? res : root, errv);
        } else {
            mf->refresh_pending = false;
            /* A refresh issued before a resync must not overwrite the new
             * staging view with data from the old generation. */
            if (mf->sync != MF_SYNC_ONLINE) break;
            const JsonVal *body = res ? res : root;
            if (kind == MF_REQ_SETTINGS)
                mf__apply_settings(mf, body);
            else
                mf__apply_domain(mf, kind, body, errv);
        }
        break;
    case MF_REQ_LIB_SUMMARY:
        handle_library_summary(mf, res ? res : root, errv);
        break;
    case MF_REQ_ARTWORK:
        handle_artwork(mf, &saved, root, errv);
        break;
    case MF_REQ_SCOPE:
        mf->scope.pending = false;
        mf__handle_scope_response(mf, aux, res ? res : root, errv);
        break;
    case MF_REQ_LOUDNESS:
        mf__handle_loudness_response(mf, path, res ? res : root, errv);
        break;
    case MF_REQ_PLAYLIST_TRACKS:
        mf__apply_playlist_tracks(mf, path, res ? res : root, errv);
        break;
    case MF_REQ_FRONTEND_PREFS:
        mf__handle_prefs_response(mf, op, root, errv);
        break;
    case MF_REQ_DSP:
        mf__handle_dsp_response(mf, op, root, errv);
        break;
    case MF_REQ_OPT_USAGE:
        if (mf->sync == MF_SYNC_ONLINE)
            mf__apply_domain(mf, kind, res ? res : root, errv);
        break;
    case MF_REQ_CALL:
    default:
        handle_call(mf, op, root, errv);
        break;
    }
}

void mf__handle_line(MfClient *mf, char *line, size_t len) {
    JsonVal *root = json_parse(line, len, mf->arena, MF_JSON_NODES);
    if (!root || root->type != JSON_OBJ) {
        mf__drop_connection(mf, MF_SYNC_REASON_IO, MF_ERR_PROTOCOL,
                            "malformed frame from the daemon");
        return;
    }
    if (json_get(root, "event")) {
        mf__handle_event(mf, root, line, len);
        return;
    }
    long long id = json_int_or(json_get(root, "id"), -1);
    if (id <= 0 || id > 0xffffffffLL) return;   /* stray or null-id frame */
    MfRequest *req = mf__req_find(mf, (uint32_t)id);
    if (!req) return;                            /* late/unknown response */
    mf__handle_response(mf, req, root);
}
