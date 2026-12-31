/* core/rpc_queue.c - queue replacement (ADR-0098 Phase 2c).
 *
 * The browser builds a list of library indices and asks the daemon to make it
 * the play queue; the daemon owns the order, the shuffle snapshot and the
 * queue origin used by the "back to album" button.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>

#include "daemon/core/playback.h"
#include "daemon/core/queue.h"
#include "daemon/rpc/rpc_internal.h"
#include "daemon/library/library.h"

static void ok_obj(JsonWriter *out, int ok) {
    json_obj_open(out, NULL);
    json_bool(out, "ok", ok);
    json_obj_close(out);
}

static void fail(const char **code, const char **msg, const char *c,
                 const char *m) {
    if (code) *code = c;
    if (msg) *msg = m;
}

/* Read "indices":[...] plus the optional label/origin fields.  The array is
 * capped so a malformed client cannot make the daemon allocate wildly. */
#define QUEUE_MAX_ROWS LIBRARY_MAX_TRACKS

static int collect_indices(const JsonVal *params, int *idx, int cap) {
    const JsonVal *arr = params ? json_get(params, "indices") : NULL;
    if (!arr || arr->type != JSON_ARR) return -1;
    int n = 0;
    for (const JsonVal *it = arr->child; it; it = it->next) {
        if (it->type != JSON_NUM ||
            it->num != (double)(long long)it->num) return -1;
        if (n >= cap) return -1;
        idx[n++] = (int)it->num;
    }
    return n;
}

static void read_origin(const JsonVal *params, QueueOrigin *org) {
    memset(org, 0, sizeof(*org));
    const JsonVal *o = params ? json_get(params, "origin") : NULL;
    if (!o || o->type != JSON_OBJ) return;
    org->kind = (int)json_int_or(json_get(o, "kind"), QUEUE_ORIGIN_NONE);
    json_str_to(json_get(o, "arg"), org->arg, sizeof(org->arg));
    json_str_to(json_get(o, "arg2"), org->arg2, sizeof(org->arg2));
    org->scroll_y = (int)json_int_or(json_get(o, "scroll_y"), 0);
    org->parent_scroll_y =
        (int)json_int_or(json_get(o, "parent_scroll_y"), 0);
    json_str_to(json_get(o, "trail"), org->trail, sizeof(org->trail));
    /* session.queue is line based. */
    if (strpbrk(org->trail, "\r\n")) org->trail[0] = 0;
    org->focus = (int)json_int_or(json_get(o, "focus"), 0);
}

static int queue_replace(RpcServer *srv, const JsonVal *params, int shuffled,
                         JsonWriter *out, const char **code,
                         const char **msg) {
    if (rpc_validate_session(srv, params, code, msg) != 0) return -1;
    static int idx[QUEUE_MAX_ROWS];
    int n = collect_indices(params, idx, QUEUE_MAX_ROWS);
    if (n <= 0) {
        fail(code, msg, "BAD_PARAMS", "indices must be a non-empty array");
        return -1;
    }
    /* Every member must carry its rendered uid; indices alone cannot prove
     * which file the user saw (spec I02). */
    const JsonVal *uids = params ? json_get(params, "uids") : NULL;
    if (!uids || uids->type != JSON_ARR) {
        fail(code, msg, "BAD_PARAMS", "uids array is required");
        return -1;
    }
    const JsonVal *uit = uids->child;
    for (int i = 0; i < n; i++, uit = uit ? uit->next : NULL) {
        char uid[24] = "";
        if (!uit || uit->type != JSON_STR ||
            !json_str_to(uit, uid, sizeof(uid))) {
            fail(code, msg, "BAD_PARAMS", "uids must parallel indices");
            return -1;
        }
        /* The index is almost always right; searching for every row would make
         * a whole-library queue O(N^2). */
        const LibraryTrack *hint = library_get(idx[i]);
        int found = hint && uid[0] && !strcmp(hint->uid, uid)
                        ? idx[i] : library_find_uid(uid);
        if (found < 0) {
            fail(code, msg, "STALE", "a queued track is no longer in the library");
            return -1;
        }
        if (found != idx[i]) {
            fail(code, msg, "STALE", "uid and index disagree");
            return -1;
        }
    }
    if (uit) {
        fail(code, msg, "BAD_PARAMS", "uids and indices differ in length");
        return -1;
    }
    /* queue.set_shuffled picks its own random starting row, so start is
     * optional there; queue.set still requires an in-range start. */
    int start = 0;
    if (!shuffled) {
        const JsonVal *sv = params ? json_get(params, "start") : NULL;
        if (!sv || sv->type != JSON_NUM ||
            sv->num != (double)(long long)sv->num) {
            fail(code, msg, "BAD_PARAMS", "start must be an integer");
            return -1;
        }
        start = (int)sv->num;
        if (start < 0 || start >= n) {
            fail(code, msg, "BAD_PARAMS", "start out of range");
            return -1;
        }
    }
    char label[256] = "";
    json_str_to(params ? json_get(params, "label") : NULL, label, sizeof(label));
    QueueOrigin org;
    read_origin(params, &org);
    PlayerCore *core = srv->core;
    int rc = shuffled
                 ? core_queue_set_shuffled(core, idx, n, label[0] ? label : NULL,
                                           &org)
                 : core_queue_set(core, idx, n, start,
                                  label[0] ? label : NULL, &org);
    if (!rc) {
        fail(code, msg, "BAD_PARAMS", "queue rejected (index out of range?)");
        return -1;
    }
    json_obj_open(out, NULL);
    json_int(out, "count", core->queue.order_count);
    json_int(out, "pos", core->queue.order_pos);
    json_str(out, "label", core->queue.order_label);
    json_obj_close(out);
    return 0;
}

int rpc_m_queue_set(RpcServer *srv, RpcClient *c, const JsonVal *params,
                    JsonWriter *out, const char **code, const char **msg) {
    (void)c;
    return queue_replace(srv, params, 0, out, code, msg);
}

int rpc_m_queue_set_shuffled(RpcServer *srv, RpcClient *c,
                             const JsonVal *params, JsonWriter *out,
                             const char **code, const char **msg) {
    (void)c;
    return queue_replace(srv, params, 1, out, code, msg);
}

/* ---- queue.* --------------------------------------------------------- */

static int m_queue_get(RpcServer *srv, RpcClient *c, const JsonVal *params,
                       JsonWriter *out, const char **code, const char **msg) {
    (void)c; (void)code; (void)msg;
    PlayerCore *core = srv->core;
    int off = (int)json_int_or(params ? json_get(params, "offset") : NULL, 0);
    int lim = (int)json_int_or(params ? json_get(params, "limit") : NULL, 64);
    if (off < 0) off = 0;
    if (lim <= 0 || lim > 256) lim = 64;
    if (off > core->queue.order_count) off = core->queue.order_count;
    json_obj_open(out, NULL);
    json_int(out, "count", core->queue.order_count);
    json_int(out, "pos", core->queue.order_pos);
    json_int(out, "offset", off);
    json_str(out, "label", core->queue.order_label);
    json_arr_open(out, "rows");
    for (int i = off; i < core->queue.order_count && i < off + lim; i++) {
        int idx = core->queue.order[i];
        const LibraryTrack *t = library_get(idx);
        json_obj_open(out, NULL);
        json_int(out, "row", i);
        json_int(out, "index", idx);
        json_str(out, "path", t ? t->path : "");
        json_str(out, "title", t ? t->title : "");
        json_str(out, "artist", t ? t->artist : "");
        json_obj_close(out);
    }
    json_arr_close(out);
    json_obj_close(out);
    return 0;
}

static int m_queue_play_index(RpcServer *srv, RpcClient *c,
                              const JsonVal *params, JsonWriter *out,
                              const char **code, const char **msg) {
    (void)c;
    if (rpc_validate_session(srv, params, code, msg) != 0) return -1;
    /* A play intent must name the rendered media identity.  bare row, DB id
     * and path-only requests are rejected: none can prove which file the user
     * saw after a rescan or card swap (spec I01/I02). */
    char uid[24] = "";
    char path[512] = "";
    json_str_to(params ? json_get(params, "track_uid") : NULL, uid, sizeof(uid));
    json_str_to(params ? json_get(params, "path") : NULL, path, sizeof(path));
    if (!uid[0] || !path[0]) {
        fail(code, msg, "BAD_PARAMS", "track_uid and path are required");
        return -1;
    }
    int idx = library_find_uid(uid);
    if (idx < 0) {
        fail(code, msg, "STALE", "track_uid is no longer in the library");
        return -1;
    }
    const LibraryTrack *t = library_get(idx);
    if (!t || strcmp(t->path, path) != 0) {
        fail(code, msg, "STALE", "track_uid and path disagree");
        return -1;
    }
    /* The queue row disambiguates duplicate tracks and proves the intent was
     * rendered against this queue generation (spec I01). */
    const JsonVal *rv = params ? json_get(params, "row") : NULL;
    if (!rv || rv->type != JSON_NUM || rv->num != (double)(long long)rv->num) {
        fail(code, msg, "BAD_PARAMS", "row must be an integer");
        return -1;
    }
    long long row = (long long)rv->num;
    if (row < 0 || row >= srv->core->queue.order_count ||
        srv->core->queue.order[row] != idx) {
        fail(code, msg, "STALE", "track is no longer at that queue row");
        return -1;
    }
    core_play_row(srv->core, (int)row);
    ok_obj(out, 1);
    return 0;
}

static int m_queue_set_shuffle(RpcServer *srv, RpcClient *c,
                               const JsonVal *params, JsonWriter *out,
                               const char **code, const char **msg) {
    (void)c; (void)code; (void)msg;
    int on = (int)json_int_or(params ? json_get(params, "on") : NULL, 1);
    core_set_mode(srv->core, on ? MODE_SHUFFLE : MODE_SEQ);
    ok_obj(out, 1);
    return 0;
}

static int m_queue_set_repeat(RpcServer *srv, RpcClient *c,
                              const JsonVal *params, JsonWriter *out,
                              const char **code, const char **msg) {
    (void)c; (void)code; (void)msg;
    int on = (int)json_int_or(params ? json_get(params, "on") : NULL, 1);
    core_set_mode(srv->core, on ? MODE_ONE : MODE_SEQ);
    ok_obj(out, 1);
    return 0;
}


const RpcMethod rpc_queue_methods[] = {
    { "queue.get", m_queue_get },
    { "queue.play_index", m_queue_play_index },
    { "queue.set_shuffle", m_queue_set_shuffle },
    { "queue.set_repeat", m_queue_set_repeat },
    { "queue.set", rpc_m_queue_set },
    { "queue.set_shuffled", rpc_m_queue_set_shuffled },
    { NULL, NULL }
};
