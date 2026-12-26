/* app/inproc_bridge.c - see inproc_bridge.h. */
#define _GNU_SOURCE
#include "platform/inproc/inproc_bridge.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "daemon/rpc/rpc_inproc.h"
#include "daemon/rpc/rpc_internal.h"
#include "shared/wire/json.h"

struct MusicosInprocBridge {
    PlayerCore *core;
    RpcServer *srv;
    RpcInproc *ip;
    PlayerCoreHooks saved_hooks;
};

static int bridge_write(void *ctx, const char *buf, size_t len) {
    RpcInproc *ip = ctx;
    if (!ip || !buf) {
        errno = EBADF;
        return -1;
    }
    if (rpc_inproc_write(ip, buf, len) != 0) return -1;
    /* rpc_inproc_write dispatches every complete line synchronously, so the
     * whole frame is accepted here; a short return would lie about that. */
    return (int)len;
}

static int bridge_read(void *ctx, char *buf, size_t cap) {
    RpcInproc *ip = ctx;
    ssize_t n = rpc_inproc_read(ip, buf, cap);
    return (int)n;   /* 0 == EOF, -1 with errno == EAGAIN when empty */
}

static int bridge_poll_fd(void *ctx) {
    (void)ctx;
    return -1;       /* unpollable: mf_tick() drains it, never poll() */
}

static void bridge_close(void *ctx) {
    (void)ctx;       /* owned by musicos_inproc_bridge_close() */
}

static void bridge_changed(void *ctx, unsigned dirty) {
    MusicosInprocBridge *b = ctx;
    if (b && b->srv) rpc_server_notify_dirty(b->srv, dirty);
}

static void bridge_toast(void *ctx, const char *text) {
    MusicosInprocBridge *b = ctx;
    if (!b || !b->srv) return;
    char buf[512];
    JsonWriter w;
    json_init(&w, buf, sizeof(buf));
    json_obj_open(&w, NULL);
    json_str(&w, "level", "info");
    json_str(&w, "message", text ? text : "");
    json_obj_close(&w);
    const char *doc = json_done(&w);
    rpc_server_emit(b->srv, "toast", doc ? doc : "{}");
}

MusicosInprocBridge *musicos_inproc_bridge_open(PlayerCore *core,
                                                RpcServer **out_srv,
                                                MfTransport *out_tp) {
    if (!core || !out_srv || !out_tp) return NULL;
    *out_srv = NULL;
    memset(out_tp, 0, sizeof(*out_tp));
    MusicosInprocBridge *b = calloc(1, sizeof(*b));
    if (!b) return NULL;
    b->core = core;
    b->srv = rpc_server_create(core);
    if (!b->srv) {
        free(b);
        return NULL;
    }
    b->ip = rpc_server_open_inproc(b->srv);
    if (!b->ip) {
        rpc_server_close(b->srv);
        free(b);
        return NULL;
    }
    b->saved_hooks = core->hooks;
    const PlayerCoreHooks hooks = {
        .changed = bridge_changed,
        .toast = bridge_toast,
        .ctx = b,
    };
    core_set_hooks(core, &hooks);
    out_tp->ctx = b->ip;
    out_tp->write = bridge_write;
    out_tp->read = bridge_read;
    out_tp->poll_fd = bridge_poll_fd;
    out_tp->reopen = NULL;
    out_tp->close = bridge_close;
    *out_srv = b->srv;
    return b;
}

void musicos_inproc_bridge_close(MusicosInprocBridge *b) {
    if (!b) return;
    if (b->core) core_set_hooks(b->core, &b->saved_hooks);
    if (b->ip) rpc_inproc_close(b->ip);
    if (b->srv) rpc_server_close(b->srv);
    free(b);
}

void musicos_inproc_bridge_pump(MusicosInprocBridge *b) {
    if (!b || !b->srv) return;
    int acked = 0;
    (void)rpc_server_ack_tick(b->srv, &acked);
#ifndef MUSICOS_WASM
    /* The in-process transport has no socket to poll; rpc_unix.c owns the
     * socket loop and is not linked into the wasm build. */
    (void)rpc_server_poll(b->srv, 0);
#endif
}
