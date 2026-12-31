/* frontend/src/mf_transport.c - the two built-in byte transports
 * (ADR-0100 D2.2).
 *
 * Both are pure POSIX: an AF_UNIX SOCK_STREAM client and an adopted fd.  The
 * in-process bridge lives in player/app/inproc_bridge.c on purpose: the SDK
 * archive must never see PlayerCore / RpcServer (enforced by A12).
 */
#include "mf_internal.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#define MF_CONNECT_TIMEOUT_MS 500
#define MF_REOPEN_TIMEOUT_MS 20

typedef struct MfStream {
    int fd;
    bool own;
    bool unix_sock;
    char path[sizeof(((struct sockaddr_un *)0)->sun_path)];
} MfStream;

static int set_nonblock(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) return -1;
    if (flags & O_NONBLOCK) return 0;
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0 ? 0 : -1;
}

static int stream_write(void *ctx, const char *buf, size_t len) {
    MfStream *s = ctx;
    if (!s || s->fd < 0 || !buf) {
        errno = EBADF;
        return -1;
    }
    for (;;) {
        ssize_t n = send(s->fd, buf, len, MSG_NOSIGNAL | MSG_DONTWAIT);
        if (n > 0) return (int)n;
        if (n < 0 && errno == EINTR) continue;
        if (n == 0) {
            errno = EPIPE;
            return -1;
        }
        return -1;   /* EAGAIN/EWOULDBLOCK is retried by the caller */
    }
}

static int stream_read(void *ctx, char *buf, size_t cap) {
    MfStream *s = ctx;
    if (!s || s->fd < 0 || !buf || cap == 0) {
        errno = EBADF;
        return -1;
    }
    for (;;) {
        ssize_t n = recv(s->fd, buf, cap, MSG_DONTWAIT);
        if (n >= 0) return (int)n;
        if (errno == EINTR) continue;
        return -1;
    }
}

static int stream_poll_fd(void *ctx) {
    MfStream *s = ctx;
    return (s && s->fd >= 0) ? s->fd : -1;
}

static void stream_close(void *ctx) {
    MfStream *s = ctx;
    if (!s) return;
    if (s->own && s->fd >= 0) close(s->fd);
    free(s);
}

static int unix_connect(MfStream *s, int timeout_ms) {
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    if (!s->path[0] || strlen(s->path) >= sizeof(addr.sun_path)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    memcpy(addr.sun_path, s->path, strlen(s->path) + 1);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) return -1;
    if (set_nonblock(fd) != 0) {
        int e = errno;
        close(fd);
        errno = e;
        return -1;
    }
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        if (errno != EINPROGRESS) {
            int e = errno;
            close(fd);
            errno = e;
            return -1;
        }
        struct pollfd pfd;
        pfd.fd = fd;
        pfd.events = POLLOUT;
        pfd.revents = 0;
        int pr;
        do {
            pr = poll(&pfd, 1, timeout_ms);
        } while (pr < 0 && errno == EINTR);
        int so_err = 0;
        socklen_t slen = sizeof(so_err);
        if (pr <= 0 ||
            getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &slen) != 0 ||
            so_err != 0) {
            int e = pr == 0 ? ETIMEDOUT : (so_err ? so_err : errno);
            close(fd);
            errno = e;
            return -1;
        }
    }
    s->fd = fd;
    s->own = true;
    return 0;
}

static int unix_reopen(void *ctx) {
    MfStream *s = ctx;
    if (!s) {
        errno = EBADF;
        return -1;
    }
    if (s->fd >= 0) {
        close(s->fd);
        s->fd = -1;
    }
    return unix_connect(s, MF_REOPEN_TIMEOUT_MS);
}

MfTransport mf_transport_unix(const char *sock_path) {
    MfTransport tp;
    memset(&tp, 0, sizeof(tp));
    char defpath[sizeof(((struct sockaddr_un *)0)->sun_path)];
    const char *use = sock_path;
    if (!use || !use[0]) {
        mf_default_sock_path(defpath, sizeof(defpath));
        use = defpath;
    }
    MfStream *s = calloc(1, sizeof(*s));
    if (!s) return tp;
    s->fd = -1;
    /* Refuse an over-long path instead of truncating it: a truncated path
     * would connect to the wrong socket and the length guard in
     * unix_connect() would never fire. */
    if (strlen(use) >= sizeof(s->path)) {
        free(s);
        return tp;
    }
    snprintf(s->path, sizeof(s->path), "%s", use);
    s->unix_sock = true;
    if (unix_connect(s, MF_CONNECT_TIMEOUT_MS) != 0) {
        free(s);
        return tp;   /* ctx == NULL: the constructor has no error channel */
    }
    tp.ctx = s;
    tp.write = stream_write;
    tp.read = stream_read;
    tp.poll_fd = stream_poll_fd;
    tp.reopen = unix_reopen;
    tp.close = stream_close;
    return tp;
}

MfTransport mf_transport_unix_wait(const char *sock_path, int timeout_ms) {
    MfTransport t = mf_transport_unix(sock_path);
    for (int waited = 0; !t.ctx && waited < timeout_ms; waited += 50) {
        struct timespec ts = { 0, 50 * 1000000L };
        nanosleep(&ts, NULL);
        t = mf_transport_unix(sock_path);
    }
    return t;
}

MfTransport mf_transport_fd(int fd, bool take_ownership) {
    MfTransport tp;
    memset(&tp, 0, sizeof(tp));
    if (fd < 0) return tp;
    MfStream *s = calloc(1, sizeof(*s));
    if (!s) {
        if (take_ownership) close(fd);
        return tp;
    }
    s->fd = fd;
    s->own = take_ownership;
    s->unix_sock = false;
    tp.ctx = s;
    tp.write = stream_write;
    tp.read = stream_read;
    tp.poll_fd = stream_poll_fd;
    tp.reopen = NULL;   /* an adopted fd has no path to reconnect to */
    tp.close = stream_close;
    return tp;
}

void mf_default_sock_path(char *out, size_t cap) {
    if (!out || cap == 0) return;
    const char *env = getenv("MUSICOS_SOCK");
    if (env && env[0]) {
        snprintf(out, cap, "%s", env);
        return;
    }
    const char *run = getenv("XDG_RUNTIME_DIR");
    if (run && run[0]) {
        snprintf(out, cap, "%s/musicos.sock", run);
        return;
    }
#if defined(MUSICOS_DEVICE)
    snprintf(out, cap, "/run/musicos/core.sock");
#else
    snprintf(out, cap, "/tmp/musicos-%u.sock", (unsigned)getuid());
#endif
}
