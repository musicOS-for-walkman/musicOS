/* app/ctl_raw.c - raw NDJSON session for `musicos-ctl` (see ctl_raw.h).
 *
 * This is the debug escape hatch, not a frontend: no state machine, no
 * resync, no launcher handshake.  It reproduces the exact behaviours the old
 * client/musicos_client.c provided for the CLI contract:
 *
 *   - `session.hello` before anything else;
 *   - `session_generation` injection into mutating requests (params that
 *     already carry both session_generation and op_id are left untouched);
 *   - event lines fanned out to the callback even while a call is in flight;
 *   - `pending` results polled to a terminal state through system.op_result.
 *
 * Everything is layered on the SDK's MfTransport plus wire/json, so the CLI
 * keeps zero daemon-private headers and zero core archive dependency.
 */
#include "ctl_raw.h"

#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <wire/json.h>
#include <wire/json_scan.h>

/* Same bound as the old client: the daemon never writes a longer line. */
#define CTL_LINE_MAX (512 * 1024)
#define CTL_CALL_TIMEOUT_MS 5000
#define CTL_PENDING_POLLS 1200
/* A hello result is the whole initial snapshot; the parser needs the same
 * arena size the old client used or it would reject legal lines. */
#define CTL_ARENA_NODES (50000 + 8192)

struct CtlRaw {
    MfTransport tp;
    char *line;          /* inbound buffer, partial line kept across pumps */
    size_t len;
    char *work;          /* one complete line, NUL terminated */
    char *data;          /* raw `data` member handed to the event callback */
    JsonVal *arena;
    size_t arena_cap;
    int next_id;
    char sg[192];
    CtlRawEventFn cb;
    void *ctx;
};

static void set_err(char *err, size_t cap, const char *msg) {
    if (err && cap) snprintf(err, cap, "%s", msg ? msg : "");
}

/* Poll the transport fd; returns poll()'s value, or -1 when un-pollable. */
static int wait_fd(const CtlRaw *r, int timeout_ms, short events) {
    int fd = (r->tp.poll_fd && r->tp.ctx) ? r->tp.poll_fd(r->tp.ctx) : -1;
    if (fd < 0) return -1;
    struct pollfd pf;
    pf.fd = fd;
    pf.events = events;
    pf.revents = 0;
    for (;;) {
        int pr = poll(&pf, 1, timeout_ms);
        if (pr < 0 && errno == EINTR) continue;
        return pr;
    }
}

/* Write a whole frame, resuming short writes and EAGAIN back pressure. */
static int write_frame(CtlRaw *r, const char *buf, size_t len) {
    size_t off = 0;
    int spins = 0;
    while (off < len) {
        int n = r->tp.write(r->tp.ctx, buf + off, len - off);
        if (n > 0) {
            off += (size_t)n;
            spins = 0;
            continue;
        }
        if (n == 0) return -1;
        if (errno == EINTR) continue;
        if (errno != EAGAIN && errno != EWOULDBLOCK) return -1;
        /* The unix transport is non-blocking; give the peer a bounded window
         * to drain (5 s of 10 ms polls) before declaring the call dead. */
        if (++spins > 500) return -1;
        if (wait_fd(r, 10, POLLOUT) < 0) return -1;
    }
    return 0;
}

/* Read more bytes into r->line.  Returns 1 on progress, 0 on timeout (no
 * complete line yet), -1 on EOF/error/desync. */
static int fill_line(CtlRaw *r, int timeout_ms) {
    if (memchr(r->line, '\n', r->len)) return 1;
    if (r->len >= CTL_LINE_MAX) return -1;   /* line too long: desynchronised */
    int fd = (r->tp.poll_fd && r->tp.ctx) ? r->tp.poll_fd(r->tp.ctx) : -1;
    if (fd >= 0) {
        int pr = wait_fd(r, timeout_ms, POLLIN);
        if (pr == 0) return 0;
        if (pr < 0) return -1;
    }
    int n = r->tp.read(r->tp.ctx, r->line + r->len, CTL_LINE_MAX - r->len);
    if (n > 0) {
        r->len += (size_t)n;
        return 1;
    }
    if (n == 0) return -1;
    if (errno == EINTR) return 1;            /* retry immediately */
    if (errno == EAGAIN || errno == EWOULDBLOCK) return fd >= 0 ? 1 : 0;
    return -1;
}

/* Copy one complete line out of the inbound buffer (with its trailing newline
 * removed).  Returns 0 when the buffer holds no complete line. */
static int take_line(CtlRaw *r, char *out, size_t cap) {
    char *nl = memchr(r->line, '\n', r->len);
    if (!nl) return 0;
    size_t n = (size_t)(nl - r->line);
    if (n + 1 > cap) return 0;
    memcpy(out, r->line, n);
    out[n] = 0;
    memmove(r->line, nl + 1, r->len - n - 1);
    r->len -= n + 1;
    return 1;
}

static int id_matches(const JsonVal *root, int want) {
    const JsonVal *idv = json_get(root, "id");
    if (!idv) return 0;
    if (idv->type == JSON_NUM) {
        if (idv->num != (double)(long long)idv->num) return 0;
        return (long long)idv->num == (long long)want;
    }
    if (idv->type == JSON_STR) {
        char buf[32];
        if (!json_str_to(idv, buf, sizeof(buf))) return 0;
        char *end = NULL;
        long long v = strtoll(buf, &end, 10);
        if (!end || *end) return 0;
        return v == (long long)want;
    }
    return 0;
}

static void dispatch_event(CtlRaw *r, const JsonVal *root, const char *line) {
    if (!r->cb) return;
    char ev[128] = "";
    json_str_to(json_get(root, "event"), ev, sizeof(ev));
    if (!json_scan_copy_member_raw(root, line, "data", r->data,
                                   CTL_LINE_MAX + 1))
        snprintf(r->data, CTL_LINE_MAX + 1, "{}");
    r->cb(r->ctx, ev, r->data);
}

/* One request/response exchange with no pending-op handling. */
/* Monotonic milliseconds, used only for the per-call deadline. */
static uint32_t mono_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint32_t)((uint64_t)ts.tv_sec * 1000u +
                      (uint64_t)ts.tv_nsec / 1000000u);
}

static int request(CtlRaw *r, const char *method, const char *params_json,
                   char *result, size_t result_cap, char *err, size_t err_cap) {
    int id = ++r->next_id;
    char *merged = NULL;
    /* Inject the session generation and an op_id into mutating requests; the
     * old client did this for every non-hello call whose params did not
     * already carry both fields. */
    if (strcmp(method, "session.hello") != 0 &&
        (!params_json || !strstr(params_json, "session_generation") ||
         !strstr(params_json, "op_id")))
        merged = json_session_merge(params_json, r->sg);
    if (merged) params_json = merged;

    size_t need = strlen(method) + (params_json ? strlen(params_json) : 0) + 160;
    char *msg = malloc(need);
    if (!msg) {
        free(merged);
        set_err(err, err_cap, "out of memory");
        return -1;
    }
    int n = snprintf(msg, need, "{\"id\":%d,\"method\":\"%s\"%s%s}\n", id,
                     method, params_json ? ",\"params\":" : "",
                     params_json ? params_json : "");
    free(merged);
    if (n <= 0 || (size_t)n >= need || write_frame(r, msg, (size_t)n) != 0) {
        free(msg);
        set_err(err, err_cap, "send failed");
        return -1;
    }
    free(msg);

    int rc = -1;
    /* One budget for the whole wait, not per event frame: a chatty daemon
     * must not be able to extend this call by resetting the 5 s timeout on
     * every event line. */
    const uint32_t deadline = mono_ms() + CTL_CALL_TIMEOUT_MS;
    for (;;) {
        int32_t left = (int32_t)(deadline - mono_ms());
        if (left <= 0) {
            set_err(err, err_cap, "timeout");
            goto out;
        }
        int got = fill_line(r, left);
        if (got == 0) {
            set_err(err, err_cap, "timeout");
            goto out;
        }
        if (got < 0) {
            set_err(err, err_cap, "daemon closed");
            goto out;
        }
        if (!take_line(r, r->work, CTL_LINE_MAX + 1)) continue;
        json_session_extract(r->work, r->sg, sizeof(r->sg));
        JsonVal *root = json_parse(r->work, strlen(r->work), r->arena,
                                   r->arena_cap);
        if (!root) {
            set_err(err, err_cap, "malformed response");
            goto out;
        }
        /* Events arrive on the daemon's schedule, between a request and its
         * response; they are dispatched, never matched against the id. */
        if (json_get(root, "event")) {
            dispatch_event(r, root, r->work);
            continue;
        }
        if (!id_matches(root, id)) continue;
        const JsonVal *eobj = json_get(root, "error");
        if (eobj) {
            char buf[256];
            json_scan_format_error(eobj, buf, sizeof(buf));
            set_err(err, err_cap, buf);
            rc = 0;
        } else if (result && result_cap) {
            if (!json_scan_copy_member_raw(root, r->work, "result", result,
                                           result_cap)) {
                set_err(err, err_cap, "malformed response");
                rc = 0;
            } else {
                rc = 1;
            }
        } else {
            rc = 1;
        }
        break;
    }
out:
    return rc;
}

/* Poll a `pending` envelope to a terminal state (protocol spec E03). */
static int resolve_pending(CtlRaw *r, char *result, size_t result_cap,
                           char *err, size_t err_cap) {
    JsonVal *root = json_parse(result, strlen(result), r->arena, r->arena_cap);
    if (!root) return 1;
    const JsonVal *p = json_get(root, "pending");
    int pending = p && ((p->type == JSON_BOOL && p->bval) ||
                        (p->type == JSON_NUM && p->num != 0));
    if (!pending) return 1;
    char op[64];
    if (!json_str_to(json_get(root, "op_id"), op, sizeof(op))) return 1;

    char q[96];
    snprintf(q, sizeof(q), "{\"op_id\":\"%s\"}", op);
    for (int i = 0; i < CTL_PENDING_POLLS; i++) {
        char rbuf[8192], e[192];
        int rc = request(r, "system.op_result", q, rbuf, sizeof(rbuf), e,
                         sizeof(e));
        if (rc != 1) {
            set_err(err, err_cap, e[0] ? e : "op_result failed");
            return 0;
        }
        JsonVal *rr = json_parse(rbuf, strlen(rbuf), r->arena, r->arena_cap);
        char state[16] = "";
        if (rr) json_str_to(json_get(rr, "state"), state, sizeof(state));
        if (!strcmp(state, "pending")) {
            struct timespec ts;
            ts.tv_sec = 0;
            ts.tv_nsec = 50 * 1000 * 1000L;
            nanosleep(&ts, NULL);
            continue;
        }
        if (!strcmp(state, "ok")) {
            /* A result without a body keeps the envelope, as before. */
            if (rr) (void)json_scan_copy_member_raw(rr, rbuf, "result",
                                                   result, result_cap);
            return 1;
        }
        char code[32] = "ERROR", msg[128] = "operation failed";
        if (rr) {
            json_str_to(json_get(rr, "code"), code, sizeof(code));
            json_str_to(json_get(rr, "message"), msg, sizeof(msg));
        }
        char line[192];
        snprintf(line, sizeof(line), "%s: %s", code, msg);
        set_err(err, err_cap, line);
        return 0;
    }
    set_err(err, err_cap, "operation still pending");
    return 0;
}

CtlRaw *ctl_raw_open(const char *sock_path, const char *name, const char *role,
                     char *err, size_t err_cap) {
    CtlRaw *r = calloc(1, sizeof(*r));
    if (!r) {
        set_err(err, err_cap, "out of memory");
        return NULL;
    }
    r->arena_cap = CTL_ARENA_NODES;
    r->arena = calloc(r->arena_cap, sizeof(JsonVal));
    r->line = malloc(CTL_LINE_MAX + 1);
    r->work = malloc(CTL_LINE_MAX + 1);
    r->data = malloc(CTL_LINE_MAX + 1);
    if (!r->arena || !r->line || !r->work || !r->data) {
        ctl_raw_close(r);
        set_err(err, err_cap, "out of memory");
        return NULL;
    }
    r->line[0] = r->work[0] = r->data[0] = 0;
    errno = 0;
    r->tp = mf_transport_unix(sock_path);
    if (!r->tp.ctx) {
        int e = errno;
        ctl_raw_close(r);
        set_err(err, err_cap, e ? strerror(e) : "cannot connect");
        return NULL;
    }

    char params[256];
    JsonWriter w;
    json_init(&w, params, sizeof(params));
    json_obj_open(&w, NULL);
    json_str(&w, "client", name ? name : "musicos-ctl");
    json_str(&w, "role", role ? role : "observer");
    json_int(&w, "protocol_version", MF_PROTOCOL_VERSION);
    json_arr_open(&w, "subscribe");
    json_str(&w, NULL, "*");
    json_arr_close(&w);
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (!doc || request(r, "session.hello", doc, NULL, 0, err, err_cap) != 1) {
        if (err && err_cap && !err[0]) set_err(err, err_cap, "hello rejected");
        ctl_raw_close(r);
        return NULL;
    }
    return r;
}

void ctl_raw_close(CtlRaw *raw) {
    if (!raw) return;
    if (raw->tp.close && raw->tp.ctx) raw->tp.close(raw->tp.ctx);
    free(raw->line);
    free(raw->work);
    free(raw->data);
    free(raw->arena);
    free(raw);
}

void ctl_raw_set_event_cb(CtlRaw *raw, CtlRawEventFn cb, void *ctx) {
    if (!raw) return;
    raw->cb = cb;
    raw->ctx = ctx;
}

int ctl_raw_call(CtlRaw *raw, const char *method, const char *params_json,
                 char *result, size_t result_cap, char *err, size_t err_cap) {
    if (!raw || !method) return -1;
    if (err && err_cap) err[0] = 0;
    int rc = request(raw, method, params_json, result, result_cap, err, err_cap);
    if (rc == 1 && result && result_cap)
        rc = resolve_pending(raw, result, result_cap, err, err_cap);
    return rc;
}

int ctl_raw_pump(CtlRaw *raw, int timeout_ms) {
    if (!raw) return 0;
    int n = 0;
    for (;;) {
        int got = fill_line(raw, n ? 0 : timeout_ms);
        if (got < 0) return -1;
        if (got == 0) break;
        if (!take_line(raw, raw->work, CTL_LINE_MAX + 1)) continue;
        json_session_extract(raw->work, raw->sg, sizeof(raw->sg));
        JsonVal *root = json_parse(raw->work, strlen(raw->work), raw->arena,
                                   raw->arena_cap);
        if (!root) return -1;
        if (json_get(root, "event")) dispatch_event(raw, root, raw->work);
        n++;
    }
    return n;
}
