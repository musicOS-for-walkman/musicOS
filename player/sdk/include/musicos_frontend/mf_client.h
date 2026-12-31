/* mf_client.h - lifecycle, pluggable byte transport and the protocol engine
 * (ADR-0100 D2).
 *
 * One MfClient owns one connection.  Nothing here is a file-level singleton:
 * two clients in one process are independent, and mf_close() releases every
 * allocation the handle owns.
 *
 * Threading contract: a client is bound to the thread that created it.  All
 * entry points (mf_tick, mf_view, mf_cmd_*, mf_ack_*, mf_close, ...) must be
 * called from that owner thread; the SDK needs no lock and takes none.  The
 * event callback runs on the owner thread inside mf_tick() and may enqueue
 * commands, but must not call mf_close().
 *
 * Blocking contract: mf_tick() and every read accessor never wait for the
 * daemon.  mf_open() is the only call that blocks: it waits for the handshake
 * (bounded by MF_HANDSHAKE_TIMEOUT_MS) and then for the initial same-generation
 * library/domain sync (bounded by MF_RESYNC_BUDGET_MS in total).
 *
 * Frozen: ADR-0100 Phase 2b (2026-12-13).  Phase 2a/2b exercised this
 * header from a headless CLI and a non-LVGL reference frontend; no
 * signature change was needed.  Changing it now requires a new ADR.
 *
 * Phase 3 addendum (2026-12-14): MfHelloInfo gained shm_scope_path for the
 * external-input scope SHM ring (ARCH-04); additive only.
 */
#ifndef MUSICOS_FRONTEND_MF_CLIENT_H
#define MUSICOS_FRONTEND_MF_CLIENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "musicos_frontend/mf_events.h"
#include "musicos_frontend/mf_types.h"

/* A pure C99 byte-stream vtable.  The SDK never sees a PlayerCore, an
 * RpcServer or a JSON transport: it only moves "\n"-terminated frames.
 *
 * Non-blocking contract: read() and write() MUST NEVER block the caller
 * (mf_tick() guarantees it never waits for the daemon).  Both built-in
 * transports enforce this via SOCK_NONBLOCK + MSG_DONTWAIT; custom transports
 * must return -1 with errno == EAGAIN/EWOULDBLOCK when no progress is ready.
 *
 * write: append up to len bytes without blocking.  Returns the number accepted
 *        (>= 0), or -1 with errno set; errno == EAGAIN/EWOULDBLOCK means
 *        "retry in the next mf_tick".  A short return is legal and must be
 *        resumed, which is how the fault-injection tests cover half-frame
 *        writes.
 * read:  read up to cap bytes without blocking.  Returns > 0, 0 on EOF, or -1
 *        with errno; EAGAIN/EWOULDBLOCK means "nothing buffered right now".
 * poll_fd:     fd to poll for readability, or -1 for an unpollable channel
 *              (the in-process bridge).
 * reopen:      optional; re-establish a transport whose peer went away (must
 *              stay bounded / non-blocking).  NULL means "not reopenable";
 *              used by mf_reconnect() and the automatic reconnect path.
 * close:       release the ctx; called exactly once by mf_close().
 */
typedef struct MfTransport {
    void *ctx;
    int (*write)(void *ctx, const char *buf, size_t len);
    int (*read)(void *ctx, char *buf, size_t cap);
    int (*poll_fd)(void *ctx);
    int (*reopen)(void *ctx);
    void (*close)(void *ctx);
} MfTransport;

/* Connected AF_UNIX SOCK_STREAM transport.  The SDK owns the fd and closes it
 * in mf_close().  `ctx == NULL` means the connection failed (the constructor
 * cannot return an error code).  `mf_default_sock_path()` resolves the device
 * / desktop default, honouring $MUSICOS_SOCK and $XDG_RUNTIME_DIR. */
MfTransport mf_transport_unix(const char *sock_path);
/* Same, but keeps trying while nothing listens yet.  The daemon opens its
 * socket only after loading the library, which takes seconds when it is large;
 * a frontend that exits meanwhile is counted as a crash by the launcher. */
MfTransport mf_transport_unix_wait(const char *sock_path, int timeout_ms);
void mf_default_sock_path(char *out, size_t cap);

/* Adopt an already-connected stream socket fd (e.g. socketpair(AF_UNIX) in
 * tests).  `take_ownership` makes mf_close() close it.  I/O always uses
 * MSG_DONTWAIT so mf_tick() never blocks even if the fd flags lack O_NONBLOCK,
 * while preserving the fd's existing flags. */
MfTransport mf_transport_fd(int fd, bool take_ownership);

typedef struct MfHelloInfo {
    int32_t protocol_version;
    char device[24];
    int32_t panel_width;
    int32_t panel_height;
    char shm_tap_path[256];
    char shm_scope_path[256];  /* external-input scope ring ("" if none) */
    char shm_sfx_path[256];    /* primary UI SFX ring ("" if none/non-primary) */
    uint32_t sfx_epoch;        /* MusicosSfxShm.session_epoch for this primary */
    MfCapFlags capabilities;
    char daemon_instance[MF_MAX_DAEMON_INSTANCE];
    uint32_t seq;
} MfHelloInfo;

typedef struct MfConfig {
    const char *client_name;      /* "musicos-shell" / "mf-test" / ... */
    MfRole role;
    MfTransport transport;
    MfEventFn on_event;           /* optional */
    void *user_ctx;
    /* Re-open the transport and re-handshake after EOF / heartbeat timeout
     * when the transport supports reopen().  Default false for fd transports,
     * true is recommended for mf_transport_unix. */
    bool auto_reconnect;
    /* Optional clock override for deterministic host tests; NULL means
     * CLOCK_MONOTONIC milliseconds. */
    uint64_t (*now_ms)(void *ctx);
    void *now_ctx;
} MfConfig;

/* Connect + session.hello handshake + initial view commit (snapshot, paginated
 * library replica, playlists/dirs, settings schema and peripheral views).
 * Returns NULL and fills err_out (when provided) on failure.  On success the
 * callback has already seen MF_EV_VIEW_COMMITTED and mf_view() is ONLINE. */
MfClient *mf_open(const MfConfig *cfg, MfErrorInfo *err_out);

/* Close the transport and free every allocation.  Safe on NULL. */
void mf_close(MfClient *mf);

/* The only pump: flush the bounded send queue, drain inbound frames, run the
 * heartbeat/resync/op timers, advance the throttled peripheral refresh and
 * dispatch typed events.  Never blocks. */
MfError mf_tick(MfClient *mf);

/* Pollable fd for an event-driven main loop, or -1. */
int mf_poll_fd(const MfClient *mf);

MfSyncState mf_sync_state(const MfClient *mf);
bool mf_connected(const MfClient *mf);
const MfHelloInfo *mf_hello_info(const MfClient *mf);
MfCommitPoint mf_commit_point(const MfClient *mf);
/* Last synchronous or asynchronous error.  MF_OK when none. */
MfError mf_last_error(const MfClient *mf, MfErrorInfo *err_out);
/* Terminal state of an operation id; MF_OP_UNKNOWN for an id we never saw. */
MfOpState mf_op_state(const MfClient *mf, MfOpId op_id);
/* Human-readable error/status message recorded on an operation id, or "". */
const char *mf_op_message(const MfClient *mf, MfOpId op_id);
/* Force an immediate reconnect attempt (same transport contract).  Returns
 * MF_ERR_UNSUPPORTED when the transport cannot be reopened. */
MfError mf_reconnect(MfClient *mf);

#endif /* MUSICOS_FRONTEND_MF_CLIENT_H */
