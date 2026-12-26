/* core/rpc_inproc.h - the control plane without a socket (ADR-0100 D2).
 *
 * `rpc_server_open_inproc()` attaches a duplex byte channel to a live
 * RpcServer: the server side occupies a normal client slot, so framing,
 * session_generation validation, the op ledger and the event fan-out run the
 * exact same code as on an accepted AF_UNIX socket.  Unlike the removed
 * rpc_inline.c this is not a method whitelist - every registered method and
 * every event works, and `seq` gaps are observable.
 *
 * Used by `mf-test` and (from Batch 3e) the wasm build; the host-side
 * musicos_inproc_bridge_open() wraps it into a MfTransport later.
 */
#ifndef PLAYER_CORE_RPC_INPROC_H
#define PLAYER_CORE_RPC_INPROC_H

#include <stddef.h>
#include <sys/types.h>

#include "daemon/rpc/rpc.h"

typedef struct RpcInproc RpcInproc;

/* Attach an in-process channel to `srv`.  Fails (NULL) when all client slots
 * are busy. */
RpcInproc *rpc_server_open_inproc(RpcServer *srv);

/* Client -> server.  Feeds the bytes into rpc_client_feed(), which dispatches
 * every complete request line synchronously; responses and the events they
 * trigger are queued for rpc_inproc_read().  Returns 0, or -1 with errno set
 * when the channel was closed by the server. */
int rpc_inproc_write(RpcInproc *ip, const char *buf, size_t len);

/* Server -> client.  Non-blocking: returns the number of bytes copied, or -1
 * with errno == EAGAIN when the ring is empty.  Never returns 0 for a live
 * channel (that would look like EOF to a line reader). */
ssize_t rpc_inproc_read(RpcInproc *ip, char *buf, size_t cap);

/* This transport has no pollable fd; `mf_poll_fd()` returns -1 for it. */
int rpc_inproc_poll_fd(const RpcInproc *ip);

void rpc_inproc_close(RpcInproc *ip);

#endif /* PLAYER_CORE_RPC_INPROC_H */
