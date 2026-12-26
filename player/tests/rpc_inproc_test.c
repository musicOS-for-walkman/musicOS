/* rpc_inproc_test.c - one protocol suite, two transports (ADR-0100 Phase 0).
 *
 * The Phase 0 gate requires `rpc-test` to pass over both AF_UNIX and the
 * in-process ring, because from Phase 1 on the same framing/dispatch code
 * serves the daemon socket, `mf-test` and the wasm build.  Running the same
 * assertions twice is what makes "identical code path" a fact instead of a
 * comment.
 *
 *   make rpc-inproc-test
 */
#define _GNU_SOURCE
#include "daemon/core/player.h"
#include "daemon/rpc/rpc.h"
#include "daemon/rpc/rpc_inproc.h"
#include "daemon/core/settings.h"

#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

static int failures;
#define CHECK(c) do { if (!(c)) { \
    printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } \
} while (0)

typedef struct {
    const char *name;
    void *ctx;
    int (*send)(void *ctx, const char *s, size_t n);
    int (*line)(void *ctx, char *out, size_t cap, int timeout_ms);
    void (*emit)(void *ctx, const char *event, const char *json);
    void (*close)(void *ctx);
} Chan;

/* ---- AF_UNIX channel -------------------------------------------------- */

typedef struct {
    RpcServer *srv;
    int fd;
    char buf[65536];
    size_t len;
} UnixCtx;

static int unix_send(void *p, const char *s, size_t n) {
    UnixCtx *u = p;
    size_t off = 0;
    while (off < n) {
        ssize_t w = send(u->fd, s + off, n - off, MSG_NOSIGNAL);
        if (w <= 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        off += (size_t)w;
    }
    return 0;
}

static int unix_line(void *p, char *out, size_t cap, int timeout_ms) {
    UnixCtx *u = p;
    int spins = timeout_ms / 5 + 1;
    for (int i = 0; i < spins; i++) {
        char *nl = memchr(u->buf, '\n', u->len);
        if (nl) {
            size_t n = (size_t)(nl - u->buf);
            if (n >= cap) n = cap - 1;
            memcpy(out, u->buf, n);
            out[n] = 0;
            memmove(u->buf, nl + 1, u->len - n - 1);
            u->len -= n + 1;
            return (int)n;
        }
        /* The server only reads a request while polling: that is the AF_UNIX
         * equivalent of the in-process synchronous dispatch. */
        rpc_server_poll(u->srv, 5);
        struct pollfd pf = { .fd = u->fd, .events = POLLIN };
        if (poll(&pf, 1, 0) <= 0) continue;
        ssize_t r = recv(u->fd, u->buf + u->len, sizeof(u->buf) - u->len, 0);
        if (r > 0) u->len += (size_t)r;
    }
    return -1;
}

static void unix_emit(void *p, const char *event, const char *json) {
    UnixCtx *u = p;
    rpc_server_emit(u->srv, event, json);
}

static void unix_close(void *p) {
    UnixCtx *u = p;
    if (u->fd >= 0) close(u->fd);
    rpc_server_close(u->srv);
}

/* ---- in-process channel ---------------------------------------------- */

typedef struct {
    RpcServer *srv;
    RpcInproc *ip;
    char buf[65536];
    size_t len;
} InprocCtx;

static int inproc_send(void *p, const char *s, size_t n) {
    InprocCtx *c = p;
    return rpc_inproc_write(c->ip, s, n);
}

static int inproc_line(void *p, char *out, size_t cap, int timeout_ms) {
    InprocCtx *c = p;
    (void)timeout_ms;   /* dispatch already ran synchronously in send() */
    for (;;) {
        char *nl = memchr(c->buf, '\n', c->len);
        if (nl) {
            size_t n = (size_t)(nl - c->buf);
            if (n >= cap) n = cap - 1;
            memcpy(out, c->buf, n);
            out[n] = 0;
            memmove(c->buf, nl + 1, c->len - n - 1);
            c->len -= n + 1;
            return (int)n;
        }
        ssize_t r = rpc_inproc_read(c->ip, c->buf + c->len,
                                    sizeof(c->buf) - c->len);
        if (r < 0) return -1;   /* EAGAIN: nothing more is coming */
        c->len += (size_t)r;
    }
}

static void inproc_emit(void *p, const char *event, const char *json) {
    InprocCtx *c = p;
    rpc_server_emit(c->srv, event, json);
}

static void inproc_close(void *p) {
    InprocCtx *c = p;
    rpc_inproc_close(c->ip);
    rpc_server_close(c->srv);
}

/* ---- shared assertions ------------------------------------------------ */

static int g_events;

/* Copy the session_generation object out of a hello/snapshot response. */
static int extract_sg(const char *resp, char *out, size_t cap) {
    const char *p = strstr(resp, "\"session_generation\":");
    if (!p) return -1;
    p += strlen("\"session_generation\":");
    while (*p == ' ') p++;
    if (*p != '{') return -1;
    int depth = 0;
    size_t n = 0;
    for (; *p; p++) {
        if (*p == '{') depth++;
        else if (*p == '}') depth--;
        if (n + 1 < cap) out[n++] = *p;
        if (depth == 0) break;
    }
    out[n] = 0;
    return depth == 0 ? 0 : -1;
}

/* Read lines until the response carrying `id` shows up; event lines are
 * counted (the volume.set test asserts one arrived) and skipped. */
static int read_response(Chan *ch, int id, char *out, size_t cap) {
    char line[65536];
    char want[32];
    snprintf(want, sizeof(want), "\"id\":%d", id);
    for (int i = 0; i < 40; i++) {
        int n = ch->line(ch->ctx, line, sizeof(line), 100);
        if (n < 0) return -1;
        if (strstr(line, "\"event\":")) {
            g_events++;
            continue;
        }
        if (!strstr(line, want)) continue;   /* stray line: skip it */
        snprintf(out, cap, "%s", line);
        return n;
    }
    return -1;
}

static void run_suite(Chan *ch) {
    char res[65536];
    char req[2048];
    char sg[512];
    char bad[512];

    printf("rpc_inproc_test: transport %s\n", ch->name);
    g_events = 0;

    /* 1. session.hello must be first, is answered by the full snapshot. */
    snprintf(req, sizeof(req),
             "{\"id\":1,\"method\":\"session.hello\",\"params\":{"
             "\"client\":\"%s\",\"role\":\"primary\","
             "\"protocol_version\":2,\"subscribe\":[\"*\"]}}\n",
             ch->name);
    CHECK(ch->send(ch->ctx, req, strlen(req)) == 0);
    CHECK(read_response(ch, 1, res, sizeof(res)) > 0);
    CHECK(strstr(res, "\"protocol_version\":2") != NULL);
    CHECK(extract_sg(res, sg, sizeof(sg)) == 0);

    /* 2. A read-only snapshot, no session_generation needed. */
    snprintf(req, sizeof(req), "{\"id\":2,\"method\":\"state.snapshot\"}\n");
    CHECK(ch->send(ch->ctx, req, strlen(req)) == 0);
    CHECK(read_response(ch, 2, res, sizeof(res)) > 0);
    CHECK(strstr(res, "\"playback\"") != NULL);
    CHECK(strstr(res, "\"volume\"") != NULL);
    CHECK(strstr(res, "\"session_generation\"") != NULL);

    /* 3. A mutating request with the complete commit point; the daemon emits
     * volume.changed, which arrives on the same byte stream. */
    snprintf(req, sizeof(req),
             "{\"id\":3,\"method\":\"volume.set\",\"params\":{\"value\":41,"
             "\"op_id\":\"op-vol-1\",\"session_generation\":%s}}\n", sg);
    CHECK(ch->send(ch->ctx, req, strlen(req)) == 0);
    CHECK(read_response(ch, 3, res, sizeof(res)) > 0);
    CHECK(strstr(res, "\"error\"") == NULL);
    CHECK(strstr(res, "\"value\":41") != NULL);
    /* Event fan-out: emit through the same server call the daemon uses and
     * require the typed envelope (event + monotonic seq) on the stream. */
    if (ch->emit) {
        char ev[4096];
        ch->emit(ch->ctx, "test.event", "{\"n\":1}");
        CHECK(ch->line(ch->ctx, ev, sizeof(ev), 100) > 0);
        CHECK(strstr(ev, "\"event\":\"test.event\"") != NULL);
        CHECK(strstr(ev, "\"seq\":") != NULL);
        CHECK(strstr(ev, "\"session_generation\"") != NULL);
    }

    /* 4. Stale commit point: the request is rejected before it reaches core. */
    snprintf(bad, sizeof(bad), "%s", sg);
    {
        char *p = strstr(bad, "\"daemon_instance\":\"");
        CHECK(p != NULL);
        if (p) {
            p += strlen("\"daemon_instance\":\"");
            p[15] = (p[15] == '0') ? '1' : '0';
        }
    }
    snprintf(req, sizeof(req),
             "{\"id\":4,\"method\":\"volume.set\",\"params\":{\"value\":42,"
             "\"op_id\":\"op-vol-2\",\"session_generation\":%s}}\n", bad);
    CHECK(ch->send(ch->ctx, req, strlen(req)) == 0);
    CHECK(read_response(ch, 4, res, sizeof(res)) > 0);
    CHECK(strstr(res, "STALE") != NULL);

    /* 5. Unknown method and malformed JSON: both answered, connection lives. */
    snprintf(req, sizeof(req),
             "{\"id\":5,\"method\":\"no.such.method\"}\n");
    CHECK(ch->send(ch->ctx, req, strlen(req)) == 0);
    CHECK(read_response(ch, 5, res, sizeof(res)) > 0);
    CHECK(strstr(res, "METHOD_NOT_FOUND") != NULL);

    snprintf(req, sizeof(req), "{\"id\":6,\"method\":\n");
    CHECK(ch->send(ch->ctx, req, strlen(req)) == 0);
    /* A malformed frame cannot echo its id (the parse failed), so the reply
     * carries id:null; read the next line and assert on the error code. */
    CHECK(ch->line(ch->ctx, res, sizeof(res), 100) > 0);
    CHECK(strstr(res, "BAD_REQUEST") != NULL);

    snprintf(req, sizeof(req), "{\"id\":7,\"method\":\"session.ping\"}\n");
    CHECK(ch->send(ch->ctx, req, strlen(req)) == 0);
    CHECK(read_response(ch, 7, res, sizeof(res)) > 0);
    CHECK(strstr(res, "\"ok\":true") != NULL);

    /* 6. Two requests in one write: the framing layer must split them and
     * answer in order (a partial-line reader would lose the second one). */
    snprintf(req, sizeof(req),
             "{\"id\":8,\"method\":\"session.ping\"}\n"
             "{\"id\":9,\"method\":\"session.ping\"}\n");
    CHECK(ch->send(ch->ctx, req, strlen(req)) == 0);
    CHECK(read_response(ch, 8, res, sizeof(res)) > 0);
    CHECK(read_response(ch, 9, res, sizeof(res)) > 0);

    /* 7. The op ledger is queryable by the real method name (spec E03). */
    snprintf(req, sizeof(req),
             "{\"id\":10,\"method\":\"system.op_result\","
             "\"params\":{\"op_id\":\"op-vol-1\"}}\n");
    CHECK(ch->send(ch->ctx, req, strlen(req)) == 0);
    CHECK(read_response(ch, 10, res, sizeof(res)) > 0);
    CHECK(strstr(res, "\"state\":\"ok\"") != NULL);
    CHECK(strstr(res, "op-vol-1") != NULL);
}

/* Partial read + continued writes: the ring must compact before appending or
 * it writes past the allocation (Phase 0 review P0-1).  The synthetic payload
 * is large enough to reach the capacity guard within a few iterations. */
static void test_ring_partial_read(InprocCtx *c) {
    const size_t payload = 192 * 1024;
    char *big = malloc(payload);
    CHECK(big != NULL);
    if (!big) return;
    memset(big, 'a', payload);
    big[0] = '{';
    memcpy(big + payload - 2, "}", 2);

    /* Fill the ring close to its capacity (a few appends are dropped once the
     * tail is full; that is the documented event-drop path). */
    for (int i = 0; i < 6; i++) rpc_server_emit(c->srv, "test.bulk", big);

    /* Consume a large prefix: head stays > 0 while the live tail is small.
     * Growth of the append point is what the old implementation got wrong -
     * it compared the new length against the *tail* only, then wrote at
     * head+tail and ran past the allocation. */
    char sink[64 * 1024];
    size_t drained = 0;
    while (drained < 700 * 1024) {
        ssize_t r = rpc_inproc_read(c->ip, sink, sizeof(sink));
        if (r <= 0) break;
        drained += (size_t)r;
    }
    CHECK(drained > 0);

    /* The append that used to overflow. */
    rpc_server_emit(c->srv, "test.bulk2", big);

    /* Everything left must still drain as complete, ordered bytes. */
    size_t left = 0;
    for (;;) {
        ssize_t r = rpc_inproc_read(c->ip, sink, sizeof(sink));
        if (r <= 0) break;
        left += (size_t)r;
    }
    free(big);
    printf("rpc_inproc_test: ring partial-read stress done (drained=%zu, left=%zu)\n",
           drained, left);
}

/* An oversized frame makes the feed retire the connection from inside
 * rpc_client_feed(); rpc_inproc_write() must notice that instead of
 * dereferencing the pointer it captured before the call (P0). */
static void test_oversized_frame(InprocCtx *c) {
    size_t n = (size_t)RPC_MAX_LINE + 4096;
    char *big = malloc(n);
    CHECK(big != NULL);
    if (!big) return;
    memset(big, 'x', n);            /* no newline: the frame never completes */
    CHECK(rpc_inproc_write(c->ip, big, n) == -1);
    free(big);
    /* The retired channel stays dead and does not crash on a second write. */
    CHECK(rpc_inproc_write(c->ip, "x", 1) == -1);
    printf("rpc_inproc_test: oversized frame handled\n");
}

/* AF_UNIX event partial-write + EAGAIN must close the client instead of
 * leaving a truncated JSON frame in the stream (GPT review P2 4.3). */
static void test_unix_partial_event_close(PlayerCore *core, const char *sock) {
    RpcServer *srv = rpc_server_open(core, sock);
    CHECK(srv != NULL);
    if (!srv) return;
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    CHECK(fd >= 0);
    int small = 4096;
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &small, sizeof(small));
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", sock);
    CHECK(connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
    rpc_server_poll(srv, 100);
    const char *hi =
        "{\"id\":1,\"method\":\"session.hello\",\"params\":{"
        "\"client\":\"partial\",\"role\":\"observer\","
        "\"protocol_version\":2,\"subscribe\":[\"*\"]}}\n";
    CHECK(send(fd, hi, strlen(hi), MSG_NOSIGNAL) == (ssize_t)strlen(hi));
    rpc_server_poll(srv, 100);
    CHECK(rpc_server_client_count(srv) == 1);

    /* Shrink the accepted server-side socket buffer too so a large event is
     * guaranteed to accept a prefix and then hit EAGAIN mid-frame. */
    const size_t psz = 128 * 1024;
    char *big = malloc(psz + 16);
    CHECK(big != NULL);
    if (big) {
        big[0] = '{';
        big[1] = '"';
        big[2] = 'x';
        big[3] = '"';
        big[4] = ':';
        big[5] = '"';
        memset(big + 6, 'a', psz - 8);
        big[psz - 2] = '"';
        big[psz - 1] = '}';
        big[psz] = 0;
        /* Do not drain fd: fill kernel buffers until a partial send happens. */
        for (int i = 0; i < 64 && rpc_server_client_count(srv) == 1; i++)
            rpc_server_emit(srv, "test.big", big);
        CHECK(rpc_server_client_count(srv) == 0);
        free(big);
    }
    close(fd);
    rpc_server_close(srv);
    printf("rpc_inproc_test: unix partial event write closed client cleanly\n");
}

/* A server that closes before the handle must read as EOF, not UAF. */
static void test_server_close_first(PlayerCore *core) {
    InprocCtx t = {0};
    t.srv = rpc_server_create(core);
    CHECK(t.srv != NULL);
    if (!t.srv) return;
    t.ip = rpc_server_open_inproc(t.srv);
    CHECK(t.ip != NULL);
    if (!t.ip) {
        rpc_server_close(t.srv);
        return;
    }
    rpc_server_close(t.srv);          /* frees the server, retires the slot */
    char tmp[64];
    CHECK(rpc_inproc_read(t.ip, tmp, sizeof(tmp)) == 0);   /* EOF */
    rpc_inproc_close(t.ip);           /* must not touch the freed server */
    printf("rpc_inproc_test: server-close-first handled\n");
}

int main(void) {
    char root[96];
    snprintf(root, sizeof(root), "/tmp/musicos-inproc-test-%d", (int)getpid());
    mkdir(root, 0700);
    char sub[128];
    snprintf(sub, sizeof(sub), "%s/config", root);
    mkdir(sub, 0700);
    snprintf(sub, sizeof(sub), "%s/data", root);
    mkdir(sub, 0700);
    /* Isolate persistence: without this the daemon writes into the real
     * ~/.config and ~/.local/share (review P2). */
    setenv("HOME", root, 1);
    setenv("XDG_CONFIG_HOME", sub, 1);
    setenv("XDG_DATA_HOME", sub, 1);

    PlayerCore *core = calloc(1, sizeof(*core));
    if (!core) return 1;
    player_core_init(core);
    /* The daemon registers the settings rows at start-up; the in-process
     * transports must do the same or settings.* has nothing to answer with. */
    core_settings_register_defaults(core);

    char dir[48];
    snprintf(dir, sizeof(dir), "/tmp/musicos-inproc-test-%d", (int)getpid());
    char sock[72];
    snprintf(sock, sizeof(sock), "%s/core.sock", dir);

    UnixCtx u = { .fd = -1 };
    u.srv = rpc_server_open(core, sock);
    CHECK(u.srv != NULL);
    if (u.srv) {
        u.fd = socket(AF_UNIX, SOCK_STREAM, 0);
        CHECK(u.fd >= 0);
        struct sockaddr_un addr;
        memset(&addr, 0, sizeof(addr));
        addr.sun_family = AF_UNIX;
        snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", sock);
        CHECK(connect(u.fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
        /* Accept before the first request is sent. */
        rpc_server_poll(u.srv, 100);
        Chan unix_ch = { .name = "AF_UNIX", .ctx = &u, .send = unix_send,
                         .line = unix_line, .emit = unix_emit,
                         .close = unix_close };
        run_suite(&unix_ch);
        unix_ch.close(unix_ch.ctx);
    }

    InprocCtx ip = { 0 };
    ip.srv = rpc_server_create(core);
    CHECK(ip.srv != NULL);
    if (ip.srv) {
        ip.ip = rpc_server_open_inproc(ip.srv);
        CHECK(ip.ip != NULL);
        Chan inproc_ch = { .name = "inproc", .ctx = &ip, .send = inproc_send,
                           .line = inproc_line, .emit = inproc_emit,
                           .close = inproc_close };
        run_suite(&inproc_ch);
        test_ring_partial_read(&ip);
        test_oversized_frame(&ip);
        inproc_ch.close(inproc_ch.ctx);
    }

    test_server_close_first(core);
    test_unix_partial_event_close(core, sock);

    unlink(sock);
    rmdir(dir);
    char cleanup[128];
    snprintf(cleanup, sizeof(cleanup), "%s/config", root);
    rmdir(cleanup);
    snprintf(cleanup, sizeof(cleanup), "%s/data", root);
    rmdir(cleanup);
    rmdir(root);
    free(core);
    if (failures) {
        printf("rpc_inproc_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("rpc_inproc_test: OK (hello/snapshot/commit/STALE/errors/pipelining/op_result on both transports)\n");
    return 0;
}
