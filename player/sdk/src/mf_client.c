/* frontend/src/mf_client.c - handle lifecycle, pump and timers
 * (ADR-0100 D2).
 *
 * The whole engine is single-threaded and owner-bound: no mutex, no static
 * connection state.  mf_open() is the only blocking call (bounded handshake);
 * mf_tick() flushes the send queue, drains inbound frames and runs the
 * heartbeat/resync/op timers without ever waiting for the daemon.
 */
#include "mf_internal.h"

#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

uint32_t mf__now(MfClient *mf) {
    if (mf && mf->cfg.now_ms) {
        uint64_t ms = mf->cfg.now_ms(mf->cfg.now_ctx);
        return (uint32_t)ms;
    }
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint32_t)((uint64_t)ts.tv_sec * 1000u +
                      (uint64_t)ts.tv_nsec / 1000000u);
}

void mf__seterr(MfClient *mf, MfError code, const char *msg) {
    if (!mf) return;
    mf->last_err.code = code;
    mf->last_err.os_errno = 0;
    snprintf(mf->last_err.message, sizeof(mf->last_err.message), "%s",
             msg ? msg : "");
}

void mf__seterrno(MfClient *mf, MfError code, int os_errno, const char *msg) {
    if (!mf) return;
    mf->last_err.code = code;
    mf->last_err.os_errno = os_errno;
    snprintf(mf->last_err.message, sizeof(mf->last_err.message), "%s",
             msg ? msg : (os_errno ? strerror(os_errno) : ""));
}

/* Reset every connection-scoped field before a new handshake. */
void mf__begin_session(MfClient *mf) {
    mf->hello_done = false;
    mf->sync = MF_SYNC_CONNECTING;
    mf->sync_reason = MF_SYNC_REASON_NONE;
    mf->expected_seq = 0;
    mf->max_seen_seq = 0;
    mf->resync_started_ms = 0;
    mf->resync_next_ms = 0;
    mf->resync_req_pending = false;
    mf->handshake_deadline_ms = mf__now(mf) + MF_HANDSHAKE_TIMEOUT_MS;
    mf->next_req_id = 1;
    mf->in_len = 0;
    mf->hello_valid = false;
    memset(&mf->hello, 0, sizeof(mf->hello));
    mf->fetch_active = false;
    mf->fetch_stage = MF_FETCH_NONE;
    mf->fetch_pending = false;
    mf->refresh_pending = false;
    mf->scope.pending = false;
    mf->scope.pending_ms = 0;
    mf->scope.next_ms = mf__now(mf);
    mf->scope.source = MF_SCOPE_AUTO;
    mf->scope.frames = 0;
    mf->scope.read_off = 0;
    for (int i = 0; i < MF_LOUDNESS_CACHE_MAX; i++)
        if (mf->loudness[i].state == 1) mf->loudness[i].state = 0;
    mf__resync_ev_clear(mf);
    mf_tap_close(mf->scope_reader);
    mf->scope_reader = NULL;
    mf__sfx_close(mf);
    mf__free_replica(mf->staging_lib);
    mf->staging_lib = NULL;
    mf__clear_requests(mf);
}

static void wait_readable(MfClient *mf, int timeout_ms) {
    int fd = (mf->tp.poll_fd && mf->tp_open) ? mf->tp.poll_fd(mf->tp.ctx) : -1;
    if (fd >= 0) {
        struct pollfd pf;
        pf.fd = fd;
        pf.events = POLLIN;
        pf.revents = 0;
        (void)poll(&pf, 1, timeout_ms);
        return;
    }
    struct timespec ts;
    ts.tv_sec = 0;
    ts.tv_nsec = 1000 * 1000;   /* 1 ms: unpollable channels answer at once */
    nanosleep(&ts, NULL);
}

static void timer_tick(MfClient *mf, uint32_t now) {
    if (!mf->tp_open) {
        mf__op_tick(mf, now);
        mf__maybe_reconnect(mf, now);
        return;
    }
    if (!mf->hello_done) {
        mf__op_tick(mf, now);
        /* A reconnect whose handshake never completes must not stay in
         * MF_SYNC_CONNECTING forever: the deadline is extended by every
         * inbound byte (mf__drain) and firing it retires the connection. */
        if ((int32_t)(now - mf->handshake_deadline_ms) >= 0) {
            mf__drop_connection(mf, MF_SYNC_REASON_TIMEOUT, MF_ERR_TIMEOUT,
                                "session.hello timed out");
            mf__maybe_reconnect(mf, now);
        }
        return;
    }
    if ((uint32_t)(now - mf->last_rx_ms) >= MF_HEARTBEAT_TIMEOUT_MS) {
        mf__drop_connection(mf, MF_SYNC_REASON_TIMEOUT, MF_ERR_TIMEOUT,
                            "heartbeat timeout");
        mf__maybe_reconnect(mf, now);
        return;
    }
    if (mf->sync == MF_SYNC_RESYNCING) {
        mf__resync_tick(mf, now);
    } else if (mf->sync == MF_SYNC_SYNCING) {
        mf__fetch_tick(mf, now);
    } else if (mf->sync == MF_SYNC_ONLINE) {
        mf__fetch_tick(mf, now);   /* no-op when idle; commits a finished fetch */
        mf__refresh_tick(mf, now);
    }
    mf__op_tick(mf, now);
}

MfClient *mf_open(const MfConfig *cfg, MfErrorInfo *err_out) {
    if (!cfg || !cfg->transport.ctx || !cfg->transport.write ||
        !cfg->transport.read || !cfg->transport.close) {
        if (err_out) {
            err_out->code = MF_ERR_INVALID_ARG;
            err_out->os_errno = 0;
            snprintf(err_out->message, sizeof(err_out->message),
                     "MfConfig needs a transport with write/read/close");
        }
        return NULL;
    }
    MfClient *mf = calloc(1, sizeof(*mf));
    if (!mf) {
        if (err_out) {
            err_out->code = MF_ERR_NOMEM;
            err_out->os_errno = 0;
            snprintf(err_out->message, sizeof(err_out->message), "out of memory");
        }
        return NULL;
    }
    mf->cfg = *cfg;
    mf->tp = cfg->transport;
    mf->tp_open = true;
    mf->arena = calloc(MF_JSON_NODES, sizeof(JsonVal));
    mf->in = malloc(MF_INBUF_INITIAL);
    if (!mf->arena || !mf->in) {
        mf->tp.close(mf->tp.ctx);
        free(mf->arena);
        free(mf->in);
        free(mf);
        if (err_out) {
            err_out->code = MF_ERR_NOMEM;
            err_out->os_errno = 0;
            snprintf(err_out->message, sizeof(err_out->message), "out of memory");
        }
        return NULL;
    }
    mf->in_cap = MF_INBUF_INITIAL;
    mf->last_rx_ms = mf__now(mf);
    mf->op_salt = ((uint64_t)mf->last_rx_ms << 31) ^
                  (uint64_t)(uintptr_t)mf ^ ((uint64_t)getpid() << 17);
    mf__view_defaults(&mf->view);
    mf__view_defaults(&mf->staging);
    mf__begin_session(mf);
    mf__seterr(mf, MF_OK, "");

    MfError rc = mf__start_handshake(mf);
    uint32_t hs_deadline = mf->last_rx_ms + MF_HANDSHAKE_TIMEOUT_MS;
    uint32_t sync_deadline = mf->last_rx_ms + MF_RESYNC_BUDGET_MS;
    while (rc == MF_OK && mf->sync != MF_SYNC_ONLINE &&
           mf->sync != MF_SYNC_OFFLINE) {
        uint32_t now = mf__now(mf);
        if (!mf->tp_open) break;
        if (!mf->hello_done && (int32_t)(now - hs_deadline) >= 0) {
            mf__seterr(mf, MF_ERR_TIMEOUT, "session.hello timed out");
            break;
        }
        if ((int32_t)(now - sync_deadline) >= 0) {
            mf__seterr(mf, MF_ERR_TIMEOUT, "initial library sync timed out");
            break;
        }
        (void)mf_tick(mf);
        if (!mf->tp_open) break;
        wait_readable(mf, 5);
        if (mf->last_err.code != MF_OK && mf->sync != MF_SYNC_ONLINE) break;
    }
    if (!mf->hello_done || mf->sync != MF_SYNC_ONLINE) {
        if (mf->last_err.code == MF_OK)
            mf__seterr(mf, MF_ERR_TIMEOUT, "initial sync did not complete");
        if (err_out) *err_out = mf->last_err;
        mf__resync_ev_clear(mf);
        mf_tap_close(mf->scope_reader);
        mf__sfx_close(mf);
        mf__prefs_free(mf);
        mf__dsp_free(mf);
        mf__free_replica(mf->staging_lib);
        mf__free_replica(mf->lib);
        mf__free_out_queue(mf);
        mf->tp.close(mf->tp.ctx);
        free(mf->arena);
        free(mf->in);
        free(mf);
        return NULL;
    }
    mf__seterr(mf, MF_OK, "");
    return mf;
}

void mf_close(MfClient *mf) {
    if (!mf) return;
    mf__resync_ev_clear(mf);
    mf__free_out_queue(mf);
    mf_tap_close(mf->scope_reader);
    mf__sfx_close(mf);
    mf__prefs_free(mf);
    mf__dsp_free(mf);
    mf__free_replica(mf->staging_lib);
    mf__free_replica(mf->lib);
    if (mf->tp.close) mf->tp.close(mf->tp.ctx);
    mf->tp_open = false;
    free(mf->arena);
    free(mf->in);
    free(mf);
}

MfError mf_tick(MfClient *mf) {
    if (!mf) return MF_ERR_INVALID_ARG;
    uint32_t now = mf__now(mf);
    if (!mf->tp_open) {
        mf__op_tick(mf, now);
        mf__maybe_reconnect(mf, now);
    }
    if (!mf->tp_open) return MF_OK;
    timer_tick(mf, now);
    if (!mf->tp_open) return MF_OK;
    /* Flush before reading: a command queued while an epoch-changing event is
     * still unread must reach the server with the commit point the caller
     * actually saw.  The server then answers STALE, which is exactly the
     * recovery path the spec wants (V02/E01). */
    (void)mf__flush(mf);
    if (mf->tp_open) (void)mf__drain(mf);
    if (mf->tp_open) {
        timer_tick(mf, mf__now(mf));
        (void)mf__flush(mf);
        (void)mf__drain(mf);
    }
    return MF_OK;
}

int mf_poll_fd(const MfClient *mf) {
    if (!mf || !mf->tp_open || !mf->tp.poll_fd) return -1;
    return mf->tp.poll_fd(mf->tp.ctx);
}

MfSyncState mf_sync_state(const MfClient *mf) {
    return mf ? mf->sync : MF_SYNC_OFFLINE;
}

bool mf_connected(const MfClient *mf) {
    return mf && mf->tp_open && mf->hello_done;
}

const MfHelloInfo *mf_hello_info(const MfClient *mf) {
    return mf ? &mf->hello : NULL;
}

MfCommitPoint mf_commit_point(const MfClient *mf) {
    MfCommitPoint cp;
    memset(&cp, 0, sizeof(cp));
    if (mf) cp = mf->view.commit;
    return cp;
}

MfError mf_last_error(const MfClient *mf, MfErrorInfo *err_out) {
    if (!mf) return MF_ERR_INVALID_ARG;
    if (err_out) *err_out = mf->last_err;
    return mf->last_err.code;
}

MfOpState mf_op_state(const MfClient *mf, MfOpId op_id) {
    if (!mf || op_id == 0) return MF_OP_UNKNOWN;
    for (int i = 0; i < MF_MAX_OPS; i++)
        if (mf->ops[i].used && mf->ops[i].id == op_id)
            return mf->ops[i].state;
    return MF_OP_UNKNOWN;
}

const char *mf_op_message(const MfClient *mf, MfOpId op_id) {
    if (!mf || op_id == 0) return "";
    for (int i = 0; i < MF_MAX_OPS; i++)
        if (mf->ops[i].used && mf->ops[i].id == op_id)
            return mf->ops[i].message;
    return "";
}

MfError mf_reconnect(MfClient *mf) {
    if (!mf) return MF_ERR_INVALID_ARG;
    if (!mf->tp.reopen) return MF_ERR_UNSUPPORTED;
    /* Explicit reconnect is a user action: it must not depend on the
     * auto_reconnect policy that only governs automatic recovery. */
    mf__drop_connection(mf, MF_SYNC_REASON_LOCAL, MF_ERR_IO,
                        "reconnect requested");
    return mf__reconnect_now(mf);
}
