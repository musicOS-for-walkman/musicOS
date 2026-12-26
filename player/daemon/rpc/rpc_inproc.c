/* core/rpc_inproc.c - in-process duplex ring driving the real RpcServer
 * (ADR-0100 D2/D3).
 *
 * The wasm build and the host `mf-test` cannot use AF_UNIX (emscripten has no
 * socketpair, and the single-threaded host loop must not block), so the
 * transport is a pair of byte rings instead:
 *
 *   client write -> rpc_client_feed()  -> dispatch() -> rpc_client_write()
 *                                                   -> s2c ring -> client read
 *
 * Dispatch is synchronous on the caller's thread: a request is fully handled
 * (including the events it emits) before rpc_inproc_write() returns.  The
 * s2c ring is the only buffered direction, which keeps `seq` and the op
 * ledger identical to the socket transport.
 */
#define _GNU_SOURCE
#include "daemon/rpc/rpc_inproc.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "daemon/rpc/rpc_internal.h"

/* One RPC_MAX_LINE frame (256 KiB) plus a burst of events.  A response the
 * client never drains is a programming error, not back pressure: the write
 * returns -1/EAGAIN (events) or -1/EPIPE (replies) and the connection is
 * retired/handles the drop.  Keeping this small is deliberate: the ring has to
 * stay compactable, and 1 MiB covers every real snapshot the daemon sends. */
#define INPROC_S2C_CAP (1024u * 1024u)

struct RpcInproc {
    RpcServer *srv;
    RpcClient *client;      /* the server-side slot (owned by srv) */
    char *s2c;              /* server -> client bytes */
    size_t s2c_cap;
    size_t s2c_head;
    size_t s2c_len;
};

static int inproc_write(RpcClient *c, const char *buf, size_t len,
                        int nonblock) {
    RpcInproc *ip = c->transport;
    if (!ip || !ip->s2c) {
        errno = EPIPE;
        return -1;
    }
    /* Compact before appending.  `s2c_head` is how much of the ring the
     * client already consumed, so the write position is head+len; checking
     * only len against the free tail would write past the allocation as soon
     * as a client read part of the stream.  (Phase 0 review P0-1) */
    if (ip->s2c_head + ip->s2c_len + len > ip->s2c_cap && ip->s2c_head) {
        memmove(ip->s2c, ip->s2c + ip->s2c_head, ip->s2c_len);
        ip->s2c_head = 0;
    }
    if (ip->s2c_head + ip->s2c_len + len > ip->s2c_cap) {
        /* Event fan-out drops the event (the client will see the seq gap and
         * re-pull a snapshot); a reply that does not fit means the client is
         * not draining at all, so fail the connection. */
        errno = nonblock ? EAGAIN : EPIPE;
        return -1;
    }
    memcpy(ip->s2c + ip->s2c_head + ip->s2c_len, buf, len);
    ip->s2c_len += len;
    return 0;
}

static void inproc_release(RpcClient *c) {
    /* The server may retire this slot before rpc_inproc_close() (protocol
     * error, oversized frame, or rpc_server_close()).  Clear the back
     * pointers so the handle cannot reach a freed RpcServer or a slot that a
     * later connection reused.  (Phase 0 review P0-2) */
    RpcInproc *ip = c->transport;
    if (ip) {
        ip->client = NULL;
        ip->srv = NULL;
    }
    c->transport = NULL;
}

RpcInproc *rpc_server_open_inproc(RpcServer *srv) {
    if (!srv) return NULL;
    int slot = -1;
    for (int i = 0; i < RPC_MAX_CLIENTS; i++) {
        if (!srv->clients[i].used) {
            slot = i;
            break;
        }
    }
    if (slot < 0) return NULL;

    RpcInproc *ip = calloc(1, sizeof(*ip));
    if (!ip) return NULL;
    ip->s2c = malloc(INPROC_S2C_CAP);
    if (!ip->s2c) {
        free(ip);
        return NULL;
    }
    ip->srv = srv;
    ip->s2c_cap = INPROC_S2C_CAP;

    RpcClient *c = &srv->clients[slot];
    memset(c, 0, sizeof(*c));
    c->fd = -1;
    c->used = 1;
    c->write_fn = inproc_write;
    c->release = inproc_release;
    c->transport = ip;
    ip->client = c;
    srv->count++;
    return ip;
}

int rpc_inproc_write(RpcInproc *ip, const char *buf, size_t len) {
    if (!ip || !ip->client || !ip->client->used) {
        errno = EPIPE;
        return -1;
    }
    rpc_client_feed(ip->srv, ip->client, buf, len);
    /* The feed can retire the connection itself (oversized frame, protocol
     * error): inproc_release() then clears ip->client, so re-read it through a
     * NULL check instead of dereferencing the pointer captured above. */
    return (ip->client && ip->client->used) ? 0 : -1;
}

ssize_t rpc_inproc_read(RpcInproc *ip, char *buf, size_t cap) {
    if (!ip || !buf || cap == 0) return -1;
    if (ip->s2c_len == 0) {
        /* A closed channel reads as EOF (0), not "would block": callers must
         * be able to tell a dead connection from an idle one. */
        if (!ip->client || !ip->client->used) return 0;
        errno = EAGAIN;
        return -1;
    }
    size_t n = ip->s2c_len < cap ? ip->s2c_len : cap;
    memcpy(buf, ip->s2c + ip->s2c_head, n);
    ip->s2c_head += n;
    ip->s2c_len -= n;
    if (ip->s2c_len == 0) ip->s2c_head = 0;   /* rewind, keep it contiguous */
    return (ssize_t)n;
}

int rpc_inproc_poll_fd(const RpcInproc *ip) {
    (void)ip;
    return -1;
}

void rpc_inproc_close(RpcInproc *ip) {
    if (!ip) return;
    /* After a server-side close, inproc_release() already detached both
     * pointers; only an explicitly closed channel still owns its slot. */
    if (ip->client && ip->srv) rpc_client_close(ip->srv, ip->client);
    free(ip->s2c);
    free(ip);
}
