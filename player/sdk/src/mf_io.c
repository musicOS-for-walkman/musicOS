/* frontend/src/mf_io.c - bounded send queue, newline framing and request ids
 * (ADR-0100 D2.3).
 *
 * Outbound messages are full NDJSON lines owned by the queue; a short write
 * leaves the offset in place and mf_tick() resumes it next time.  The queue is
 * a fixed 64-slot ring: there is no unbounded growth path and a full queue
 * fails fast with MF_ERR_BUSY.
 */
#include "mf_internal.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static MfOutMsg *out_slot(MfClient *mf, int index) {
    return &mf->out[(mf->out_head + index) % MF_SEND_QUEUE_DEPTH];
}

MfRequest *mf__req_find(MfClient *mf, uint32_t id) {
    for (int i = 0; i < MF_MAX_REQUESTS; i++)
        if (mf->reqs[i].used && mf->reqs[i].id == id) return &mf->reqs[i];
    return NULL;
}

void mf__req_release(MfClient *mf, MfRequest *req) {
    (void)mf;
    if (!req) return;
    memset(req, 0, sizeof(*req));
    req->used = false;
}

void mf__clear_requests(MfClient *mf) {
    for (int i = 0; i < MF_MAX_REQUESTS; i++)
        memset(&mf->reqs[i], 0, sizeof(mf->reqs[i]));
}

void mf__free_out_queue(MfClient *mf) {
    for (int i = 0; i < MF_SEND_QUEUE_DEPTH; i++) {
        free(mf->out[i].line);
        memset(&mf->out[i], 0, sizeof(mf->out[i]));
    }
    mf->out_head = 0;
    mf->out_count = 0;
}

MfError mf__enqueue(MfClient *mf, MfReqKind kind, MfOpId op,
                    const char *op_str, const char *method,
                    const char *params_json) {
    return mf__enqueue_ex(mf, kind, op, op_str, method, params_json, 0, NULL, false);
}

MfError mf__enqueue_ex(MfClient *mf, MfReqKind kind, MfOpId op,
                       const char *op_str, const char *method,
                       const char *params_json, int aux, const char *path,
                       bool fetch) {
    if (!mf || !mf->tp_open) return MF_ERR_NOT_CONNECTED;
    if (!method || !method[0]) return MF_ERR_INVALID_ARG;
    if (mf->out_count >= MF_SEND_QUEUE_DEPTH) return MF_ERR_BUSY;
    MfRequest *req = NULL;
    for (int i = 0; i < MF_MAX_REQUESTS; i++) {
        if (!mf->reqs[i].used) {
            req = &mf->reqs[i];
            break;
        }
    }
    if (!req) return MF_ERR_BUSY;

    size_t plen = params_json ? strlen(params_json) : 0;
    size_t need = strlen(method) + plen + 64;
    char *line = malloc(need);
    if (!line) return MF_ERR_NOMEM;
    uint32_t id = mf->next_req_id++;
    if (mf->next_req_id == 0) mf->next_req_id = 1;
    int n = snprintf(line, need, "{\"id\":%u,\"method\":\"%s\"%s%s}\n", id,
                     method, (plen && params_json[0]) ? ",\"params\":" : "",
                     (plen && params_json[0]) ? params_json : "");
    if (n <= 0 || (size_t)n >= need) {
        free(line);
        return MF_ERR_PROTOCOL;
    }
    MfOutMsg *msg = out_slot(mf, mf->out_count);
    msg->line = line;
    msg->len = (size_t)n;
    msg->off = 0;
    msg->req_id = id;
    msg->op_id = op;
    mf->out_count++;

    memset(req, 0, sizeof(*req));
    req->used = true;
    req->id = id;
    req->kind = kind;
    req->op = op;
    req->aux = aux;
    req->fetch = fetch;
    if (op_str) snprintf(req->op_str, sizeof(req->op_str), "%s", op_str);
    snprintf(req->method, sizeof(req->method), "%s", method);
    if (path)
        snprintf(req->path, sizeof(req->path), "%s", path);
    return MF_OK;
}

MfError mf__flush(MfClient *mf) {
    int guard = 0;
    while (mf->out_count > 0 && mf->tp_open) {
        if (++guard > 4 * MF_SEND_QUEUE_DEPTH) break;
        MfOutMsg *msg = out_slot(mf, 0);
        if (!msg->line) {
            /* Should not happen; drop the slot rather than spin. */
            mf->out_head = (mf->out_head + 1) % MF_SEND_QUEUE_DEPTH;
            mf->out_count--;
            continue;
        }
        int n = mf->tp.write(mf->tp.ctx, msg->line + msg->off,
                             msg->len - msg->off);
        if (n > 0) {
            if (msg->op_id) {
                MfOpSlot *slot = mf__op_find(mf, msg->op_id);
                if (slot) slot->wire_sent = true;
            }
            msg->off += (size_t)n;
            if (msg->off >= msg->len) {
                free(msg->line);
                memset(msg, 0, sizeof(*msg));
                mf->out_head = (mf->out_head + 1) % MF_SEND_QUEUE_DEPTH;
                mf->out_count--;
            }
            continue;
        }
        int e = errno;
        if (e == EINTR) continue;
        if (e == EAGAIN || e == EWOULDBLOCK) {
            /* Back pressure: keep the offset, retry on the next tick. */
            return MF_OK;
        }
        mf__drop_connection(mf, MF_SYNC_REASON_IO, MF_ERR_IO,
                            "transport write failed");
        return mf->last_err.code;
    }
    return MF_OK;
}

/* Consume every complete '\n'-terminated line already in the buffer. */
static void consume_lines(MfClient *mf) {
    size_t start = 0;
    while (start < mf->in_len && mf->tp_open) {
        char *nl = memchr(mf->in + start, '\n', mf->in_len - start);
        if (!nl) break;
        size_t len = (size_t)(nl - (mf->in + start));
        while (len > 0 && mf->in[start + len - 1] == '\r') len--;
        size_t next = (size_t)(nl - mf->in) + 1;
        if (len > 0) mf__handle_line(mf, mf->in + start, len);
        start = next;
    }
    if (start > 0) {
        /* A dispatch may have dropped the connection and reset in_len (for
         * example a malformed frame or a protocol error).  Clamping here
         * keeps the compaction from underflowing. */
        if (start >= mf->in_len) {
            mf->in_len = 0;
        } else {
            memmove(mf->in, mf->in + start, mf->in_len - start);
            mf->in_len -= start;
        }
    }
}

static bool grow_inbuf(MfClient *mf) {
    if (mf->in_len + 4096 <= mf->in_cap) return true;
    size_t cap = mf->in_cap * 2;
    if (cap > (size_t)MF_LINE_MAX + 4096) cap = (size_t)MF_LINE_MAX + 4096;
    if (cap <= mf->in_len) return false;
    char *p = realloc(mf->in, cap);
    if (!p) return false;
    mf->in = p;
    mf->in_cap = cap;
    return true;
}

MfError mf__drain(MfClient *mf) {
    size_t drained = 0;
    for (;;) {
        if (!mf->tp_open) return MF_OK;
        if (!grow_inbuf(mf)) {
            mf__drop_connection(mf, MF_SYNC_REASON_IO, MF_ERR_PROTOCOL,
                                "inbound frame exceeds 512 KiB");
            return mf->last_err.code;
        }
        size_t room = mf->in_cap - mf->in_len;
        int n = mf->tp.read(mf->tp.ctx, mf->in + mf->in_len, room);
        if (n > 0) {
            mf->in_len += (size_t)n;
            drained += (size_t)n;
            mf->last_rx_ms = mf__now(mf);
            if (!mf->hello_done)
                mf->handshake_deadline_ms =
                    mf->last_rx_ms + MF_HANDSHAKE_TIMEOUT_MS;
            consume_lines(mf);
            if (mf->in_len > (size_t)MF_LINE_MAX) {
                mf__drop_connection(mf, MF_SYNC_REASON_IO, MF_ERR_PROTOCOL,
                                    "inbound frame exceeds 512 KiB");
                return mf->last_err.code;
            }
            if (drained >= MF_DRAIN_BUDGET_BYTES) return MF_OK;
            continue;
        }
        if (n == 0) {
            mf__drop_connection(mf, MF_SYNC_REASON_IO, MF_ERR_IO,
                                "daemon closed the connection");
            return mf->last_err.code;
        }
        int e = errno;
        if (e == EINTR) continue;
        if (e == EAGAIN || e == EWOULDBLOCK) return MF_OK;
        mf__drop_connection(mf, MF_SYNC_REASON_IO, MF_ERR_IO,
                            "transport read failed");
        return mf->last_err.code;
    }
}
