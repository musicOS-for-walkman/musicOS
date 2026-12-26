/* shell_inproc.c - see shell_inproc.h. */
#define _GNU_SOURCE
#include "platform/inproc/shell_inproc.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "daemon/rpc/rpc_inproc.h"
#include "shared/wire/json.h"

struct ShellInproc {
    MusicosDaemon *daemon;
    RpcInproc *ip;
};

static ShellInproc *g_current;

static int inproc_write(void *ctx, const char *buf, size_t len) {
    RpcInproc *ip = ctx;
    if (!ip || !buf) {
        errno = EBADF;
        return -1;
    }
    if (rpc_inproc_write(ip, buf, len) != 0) return -1;
    return (int)len;
}

static int inproc_read(void *ctx, char *buf, size_t cap) {
    RpcInproc *ip = ctx;
    return (int)rpc_inproc_read(ip, buf, cap);
}

static int inproc_poll_fd(void *ctx) {
    (void)ctx;
    return -1;
}

static void inproc_close(void *ctx) { (void)ctx; }

ShellInproc *shell_inproc_start(MfTransport *out_tp) {
    if (!out_tp) return NULL;
    memset(out_tp, 0, sizeof(*out_tp));
    ShellInproc *rt = calloc(1, sizeof(*rt));
    if (!rt) return NULL;
    DaemonOptions opt;
    memset(&opt, 0, sizeof(opt));
    opt.inproc = 1;
    rt->daemon = daemon_start(&opt);
    if (!rt->daemon) {
        free(rt);
        return NULL;
    }
    rt->ip = daemon_inproc_channel(rt->daemon);
    if (!rt->ip) {
        daemon_stop(rt->daemon);
        free(rt);
        return NULL;
    }
    out_tp->ctx = rt->ip;
    out_tp->write = inproc_write;
    out_tp->read = inproc_read;
    out_tp->poll_fd = inproc_poll_fd;
    out_tp->reopen = NULL;
    out_tp->close = inproc_close;
    g_current = rt;
    return rt;
}

void shell_inproc_poll(ShellInproc *rt) {
    if (!rt || !rt->daemon) return;
    daemon_poll(rt->daemon, 0);
}

void shell_inproc_stop(ShellInproc *rt) {
    if (!rt) return;
    if (g_current == rt) g_current = NULL;
    if (rt->daemon) daemon_stop(rt->daemon);
    free(rt);
}

void shell_inproc_pump(void) {
    if (g_current) daemon_poll(g_current->daemon, 0);
}
