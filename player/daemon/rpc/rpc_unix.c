/* core/rpc_unix.c - the AF_UNIX transport for the control plane (ADR-0098 D3,
 * ADR-0100 D1).
 *
 * Every socket call of the daemon lives here: bind/listen/accept, the
 * per-client read loop and the poll set.  rpc.c only sees byte buffers, so the
 * same framing/dispatch code drives the in-process ring in rpc_inproc.c and
 * the wasm build.
 */
#define _GNU_SOURCE
#include "daemon/rpc/rpc_internal.h"

#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#include "shared/log.h"

/* ---- low-level socket helpers ---------------------------------------- */

/* Push the whole buffer to a client socket.
 *
 * MSG_NOSIGNAL instead of a bare write(): the peer is a frontend that may exit
 * at any time, and a SIGPIPE here would kill the daemon (the shell would just
 * be gone for the user).  Accepted fds also carry SO_SNDTIMEO (see
 * accept_clients), so a frontend that stops reading cannot park the daemon in
 * this loop forever - the send fails with EAGAIN and the caller drops the
 * connection.  `nonblock` is the event fan-out's path: one EAGAIN is enough to
 * give up on that event instead of waiting. */
static int unix_write(RpcClient *c, const char *buf, size_t len, int nonblock) {
    if (c->fd < 0) {
        errno = EPIPE;
        return -1;
    }
    size_t off = 0;
    int waits = 0;
    while (off < len) {
        int flags = MSG_NOSIGNAL | (nonblock ? MSG_DONTWAIT : 0);
        ssize_t n = send(c->fd, buf + off, len - off, flags);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (nonblock && off > 0 && waits < 5 &&
                (errno == EAGAIN || errno == EWOULDBLOCK)) {
                /* The frame is larger than the socket buffer (a queue event
                 * with tens of thousands of rows).  A live frontend drains it
                 * within a frame or two, so give it a bounded chance. */
                struct pollfd pf = { .fd = c->fd, .events = POLLOUT };
                waits++;
                if (poll(&pf, 1, 200) > 0) continue;
                waits = 5;
                errno = EAGAIN;
            }
            if (nonblock && off > 0 &&
                (errno == EAGAIN || errno == EWOULDBLOCK)) {
                /* A partial frame already entered the socket buffer; leaving
                 * the client open would splice the next event onto it and
                 * corrupt the NDJSON stream.  Fail with EPIPE so the caller
                 * closes the connection cleanly instead of dropping. */
                errno = EPIPE;
            }
            return -1;
        }
        if (n == 0) {
            errno = EPIPE;      /* keep the caller's strerror() honest */
            return -1;
        }
        off += (size_t)n;
    }
    return 0;
}

static void unix_release(RpcClient *c) {
    if (c->fd >= 0) close(c->fd);
}

/* ---- accept / read ---------------------------------------------------- */

static void client_readable(RpcServer *srv, RpcClient *c) {
    if (!c->line) {
        c->line = malloc(RPC_MAX_LINE + 1);
        if (!c->line) {
            rpc_client_close(srv, c);
            return;
        }
        c->line_len = 0;
    }
    for (;;) {
        size_t room = RPC_MAX_LINE - c->line_len;
        if (room == 0) {
            /* A full buffer without a newline is not a frame we can parse. */
            rpc_client_send_error(srv, c, NULL, "TOO_LARGE",
                                  "message exceeds 2 MiB");
            rpc_client_close(srv, c);
            return;
        }
        ssize_t n = read(c->fd, c->line + c->line_len, room);
        if (n < 0) {
            if (errno == EINTR) continue;
            /* SO_RCVTIMEO fired: no more bytes for now.  The partial line
             * stays buffered and the next poll continues it. */
            if (errno == EAGAIN || errno == EWOULDBLOCK) return;
            rpc_client_close(srv, c);
            return;
        }
        if (n == 0) {
            rpc_client_close(srv, c);
            return;
        }
        c->line_len += (size_t)n;
        /* rpc.c owns the framing: it consumes complete lines from the buffer
         * the read above just extended. */
        rpc_client_feed(srv, c, NULL, 0);
        if (!c->used) return;           /* dispatch dropped the client */
        if ((size_t)n < room) return;   /* drained for now */
    }
}

static void accept_clients(RpcServer *srv) {
    for (;;) {
        int fd = accept4(srv->listen_fd, NULL, NULL, SOCK_CLOEXEC);
        if (fd < 0) {
            if (errno == EINTR) continue;
            return;
        }
        int slot = -1;
        for (int i = 0; i < RPC_MAX_CLIENTS; i++) {
            if (!srv->clients[i].used) {
                slot = i;
                break;
            }
        }
        if (slot < 0) {
            close(fd);
            LOG_I("rpc", "connection refused: all %d slots busy\n",
                  RPC_MAX_CLIENTS);
            continue;
        }
        /* A frontend that stops reading its events must not park the daemon:
         * with a send timeout the write fails with EAGAIN and the client is
         * dropped instead of blocking the whole event fan-out. */
        struct timeval tv;
        tv.tv_sec = 0;
        tv.tv_usec = 200 * 1000;
        if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) != 0)
            LOG_I("rpc", "SO_RCVTIMEO failed on client fd %d: %s\n", fd,
                  strerror(errno));
        if (setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv)) != 0)
            LOG_I("rpc", "SO_SNDTIMEO failed on client fd %d: %s\n", fd,
                  strerror(errno));
        RpcClient *c = &srv->clients[slot];
        memset(c, 0, sizeof(*c));
        c->fd = fd;
        c->used = 1;
        c->write_fn = unix_write;
        c->release = unix_release;
#ifdef SO_PEERCRED
        {
            struct ucred cred;
            socklen_t clen = sizeof(cred);
            if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &clen) == 0 &&
                clen == sizeof(cred)) {
                c->has_peer_cred = 1;
                c->peer_uid = (unsigned)cred.uid;
                c->peer_gid = (unsigned)cred.gid;
                c->peer_pid = (int)cred.pid;
            }
        }
#endif
        srv->count++;
        LOG_I("rpc", "client %d connected (slot %d uid=%u)\n", fd, slot,
              c->has_peer_cred ? c->peer_uid : 0u);
    }
}

/* ---- file-descriptor transport ---------------------------------------- */

static int unix_server_close(RpcServer *srv) {
    if (srv && srv->listen_fd >= 0) close(srv->listen_fd);
    return 0;
}

RpcServer *rpc_server_open(PlayerCore *core, const char *path) {
    if (!core || !path) return NULL;
    RpcServer *srv = rpc_server_create(core);
    if (!srv) return NULL;

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    if (strlen(path) >= sizeof(addr.sun_path)) {
        rpc_server_close(srv);
        return NULL;
    }
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", path);
    unlink(path);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) {
        rpc_server_close(srv);
        return NULL;
    }
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 ||
        chmod(path, 0660) != 0 || listen(fd, RPC_MAX_CLIENTS) != 0) {
        LOG_I("rpc", "cannot bind %s: %s\n", path, strerror(errno));
        close(fd);
        unlink(path);
        rpc_server_close(srv);
        return NULL;
    }
    /* Grant musicos-rpc group (GID 3011) access to core.sock so non-root
     * musicos-webd (UID 3020, supplementary GID 3011) can connect (ADR-0103).
     * Best-effort: ignored on unprivileged desktop host runs. */
    if (geteuid() == 0) (void)chown(path, (uid_t)-1, (gid_t)3011);
    srv->listen_fd = fd;
    srv->close_fn = unix_server_close;
    LOG_I("rpc", "listening on %s\n", path);
    return srv;
}

int rpc_server_poll(RpcServer *srv, int timeout_ms) {
    return rpc_server_poll_ex(srv, timeout_ms, NULL, 0, NULL);
}

int rpc_server_poll_ex(RpcServer *srv, int timeout_ms, const int *extra,
                       int nextra, unsigned *ready) {
    if (!srv || srv->listen_fd < 0) return 0;
    if (ready) *ready = 0;
    if (nextra < 0) nextra = 0;
    if (nextra > 16) nextra = 16;
    struct pollfd pf[RPC_MAX_CLIENTS + 1 + 16];
    /* One entry per pollfd: the extra (evdev) descriptors used to write past
     * the end of this array, corrupting the stack and killing the daemon on
     * the first key poll. */
    int idx[RPC_MAX_CLIENTS + 1 + 16];
    int n = 1;
    pf[0].fd = srv->listen_fd;
    pf[0].events = POLLIN;
    idx[0] = -1;
    for (int i = 0; i < RPC_MAX_CLIENTS; i++) {
        if (!srv->clients[i].used || srv->clients[i].fd < 0) continue;
        pf[n].fd = srv->clients[i].fd;
        pf[n].events = POLLIN;
        idx[n] = i;
        n++;
    }
    for (int k = 0; k < nextra; k++) {
        pf[n].fd = extra[k];
        pf[n].events = POLLIN;
        idx[n] = -100 - k;
        n++;
    }
    int pr = poll(pf, (nfds_t)n, timeout_ms);
    if (pr <= 0) return 0;
    if (pf[0].revents & POLLIN) accept_clients(srv);
    for (int k = 1; k < n; k++) {
        if (!(pf[k].revents & (POLLIN | POLLHUP | POLLERR))) continue;
        if (idx[k] < 0) {
            if (ready) *ready |= 1u << (-100 - idx[k]);
            continue;
        }
        RpcClient *c = &srv->clients[idx[k]];
        if (c->used && c->fd >= 0) client_readable(srv, c);
    }
    return 0;
}
