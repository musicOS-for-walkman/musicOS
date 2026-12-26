#define _GNU_SOURCE
#include "shared/wire/json_scan.h"
#include "tests/raw_client.h"
#include "shared/wire/json.h"
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#define LINE_MAX_BYTES (256 * 1024)
/* Nodes for parsing one envelope line.  A response carries the whole `result`
 * subtree, and the frontend that consumes it parses the same bytes again with
 * its own arena (client/library_cache.c uses 4096 nodes for a 64-row page: 17
 * values per row, ~1100 in practice).  Sizing this to match - plus slack for
 * the envelope itself - keeps this parser from being the stricter of the two;
 * a 512-node arena would reject legal-but-large pages as malformed. */
#define RESPONSE_ARENA_NODES (8192 + 64)
struct MusicosClient {
    int fd;
    char sg[192];
    int next_id;
    char *line;
    size_t line_len;
    MusicosEventCb cb;
    void *cb_ctx;
    int hello_done;
    /* Reconnect identity: a daemon restart must not leave the frontend
     * permanently deaf on a dead fd (2026-12-03 split review P0-05). */
    char sock[160];
    char name[64];
    char role[16];
    unsigned last_event_seq;
    /* The cover-thumbnail worker calls back into RPC from its own thread while
     * the UI thread pumps events, so every entry point serialises on this.
     * Recursive: an event callback may issue a request (e.g. frontend.ack). */
    pthread_mutex_t mu;
    int in_dispatch;   /* a callback is running: nested calls would corrupt the
                        * stream, so they fail instead of blocking forever. */
    /* Reused for every parsed line.  Nodes borrow from the line buffer being
     * dispatched, so they are dead as soon as the dispatch returns. */
    JsonVal json_arena[RESPONSE_ARENA_NODES];
};

void musicos_client_default_sock(char *out, size_t cap) {
    if (!out || cap == 0) return;
    const char *env = getenv("MUSICOS_SOCK");
    if (env && *env) {
        snprintf(out, cap, "%s", env);
        return;
    }
    const char *run = getenv("XDG_RUNTIME_DIR");
    if (run && *run) {
        snprintf(out, cap, "%s/musicos.sock", run);
        return;
    }
#if defined(MUSICOS_DEVICE)
    snprintf(out, cap, "/run/musicos/core.sock");
#else
    snprintf(out, cap, "/tmp/musicos-%u.sock", (unsigned)getuid());
#endif
}

static int write_all(int fd, const char *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = send(fd, buf + off, len - off, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return -1;
        off += (size_t)n;
    }
    return 0;
}

static void set_err(char *err, size_t cap, const char *msg) {
    if (err && cap) snprintf(err, cap, "%s", msg ? msg : "");
}

/* ---- envelope decoding --------------------------------------------------
 *
 * Every line is NDJSON: a response is {"id":<id>,"result":<value>} or
 * {"id":<id>,"error":{"code":..,"message":..}}, an event is
 * {"event":"<name>","seq":<n>,"data":<value>} with no `id`.
 *
 * Which line is what, and whether `id` is ours, is decided by core/json.c
 * only.  Searching the raw bytes for `"result":` or `"id":` is not good
 * enough: a song title, a library path or an error message may contain those
 * very bytes, and a byte scan would match inside the string.  The raw-text
 * copy (client/json_scan.c) runs only on a line the parser has accepted.
 */

/* Does `root` carry our request id?  The client only ever sends numeric ids,
 * but the id is accepted in both `1` and `"1"` form so a peer that echoes the
 * id as a string still works.  A fractional number is never a match: casting
 * it to long long would silently equate ids 1 and 1.5. */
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

static JsonVal *parse_line(MusicosClient *c, const char *line) {
    return json_parse(line, strlen(line), c->json_arena, RESPONSE_ARENA_NODES);
}

/* Read one '\n'-terminated line into c->line.  Returns 1 on a line, 0 on
 * timeout, -1 on EOF/error. */
static int read_line(MusicosClient *c, int timeout_ms) {
    if (!c->line) {
        c->line = malloc(LINE_MAX_BYTES + 1);
        if (!c->line) return -1;
        c->line_len = 0;
    }
    for (;;) {
        char *nl = memchr(c->line, '\n', c->line_len);
        if (nl) return 1;   /* caller consumes */
        struct pollfd pf = { .fd = c->fd, .events = POLLIN };
        int pr = poll(&pf, 1, timeout_ms);
        if (pr == 0) return 0;
        if (pr < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        size_t room = LINE_MAX_BYTES - c->line_len;
        if (room == 0) return -1;
        ssize_t n = read(c->fd, c->line + c->line_len, room);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return -1;
        c->line_len += (size_t)n;
    }
}

static int take_line(MusicosClient *c, char *out, size_t cap) {
    char *nl = memchr(c->line, '\n', c->line_len);
    if (!nl) return 0;
    size_t n = (size_t)(nl - c->line);
    if (n >= cap) return 0;
    memcpy(out, c->line, n);
    out[n] = 0;
    memmove(c->line, nl + 1, c->line_len - n - 1);
    c->line_len -= n + 1;
    return 1;
}

/* Push one event object to the callback.  `event` is decoded for the caller;
 * `data` stays raw JSON so the callback can hand it straight back to
 * json_parse, and defaults to "{}" when the event carries no payload. */
static void dispatch_event(MusicosClient *c, const JsonVal *root,
                           const char *line) {
    if (!c->cb) return;
    char ev[128] = "";
    char data[LINE_MAX_BYTES];
    json_str_to(json_get(root, "event"), ev, sizeof(ev));
    if (!json_scan_copy_member_raw(root, line, "data", data, sizeof(data)))
        snprintf(data, sizeof(data), "{}");
    c->last_event_seq = (unsigned)json_int_or(json_get(root, "seq"),
                                              (long long)c->last_event_seq);
    c->cb(c->cb_ctx, ev, data);
}

/* Dispatch one line: events go to the callback, anything else is reported as
 * a (late) response for the caller to count. */
static void dispatch_line(MusicosClient *c, char *line, int *got_response) {
    JsonVal *root = parse_line(c, line);
    if (root && json_get(root, "event")) {
        dispatch_event(c, root, line);
        return;
    }
    *got_response = 1;
}

int musicos_client__request(MusicosClient *c, const char *method, const char *params_json,
                   char *result, size_t result_cap, char *err, size_t err_cap) {
    int id = ++c->next_id;
    char *merged = (strcmp(method, "session.hello") &&
                    (!params_json || !strstr(params_json, "session_generation") ||
                     !strstr(params_json, "op_id")))
                       ? json_session_merge(params_json, c->sg) : NULL;
    if (merged) params_json = merged;
    size_t need = strlen(method) + (params_json ? strlen(params_json) : 0) + 128;
    char *msg = malloc(need);
    char *line = malloc(LINE_MAX_BYTES + 1);
    if (!msg || !line) {
        free(msg);
        free(line);
        set_err(err, err_cap, "out of memory");
        return -1;
    }
    int n = snprintf(msg, need, "{\"id\":%d,\"method\":\"%s\"%s%s}\n", id,
                     method, params_json ? ",\"params\":" : "",
                     params_json ? params_json : "");
    free(merged);
    if (n <= 0 || (size_t)n >= need || write_all(c->fd, msg, (size_t)n) != 0) {
        free(msg);
        free(line);
        set_err(err, err_cap, "send failed");
        return -1;
    }
    free(msg);

    int rc = -1;
    for (;;) {
        int r = read_line(c, 5000);
        if (r <= 0) {
            set_err(err, err_cap, r == 0 ? "timeout" : "daemon closed");
            break;
        }
        if (!take_line(c, line, LINE_MAX_BYTES + 1)) continue;
        json_session_extract(line, c->sg, sizeof(c->sg));
        JsonVal *root = parse_line(c, line);
        if (!root) {
            /* The daemon only writes JSON, so an unparseable line means a
             * desynchronised stream (or a line too big for the arena): fail
             * now instead of waiting out the full timeout for a response that
             * cannot arrive intact. */
            set_err(err, err_cap, "malformed response");
            break;
        }
        /* Events are fanned out on the daemon's own schedule and can land
         * between the request and its response; they are dispatched, never
         * matched against the id. */
        if (json_get(root, "event")) {
            dispatch_event(c, root, line);
            continue;
        }
        /* Match the id: a late response to an earlier, timed-out call (or
         * anything else that is not ours) is skipped rather than returned. */
        if (!id_matches(root, id)) continue;
        const JsonVal *eobj = json_get(root, "error");
        if (eobj) {
            char errbuf[256];
            json_scan_format_error(eobj, errbuf, sizeof(errbuf));
            set_err(err, err_cap, errbuf);
            rc = 0;
        } else if (result && result_cap) {
            /* Caller gets the result as raw JSON text: it parses the object
             * itself (shell_state_apply_snapshot, library_cache, ...). */
            if (!json_scan_copy_member_raw(root, line, "result", result, result_cap)) {
                if (getenv("MUSICOS_DEBUG_RAW"))
                    fprintf(stderr, "RAW:%s\n", line);
                set_err(err, err_cap, "malformed response");
            }
            rc = 1;
        } else {
            rc = 1;
        }
        if (rc == 1) rc = musicos_client_resolve_pending(c, result, result_cap, err, err_cap);
        break;
    }
    free(line);
    return rc;
}

/* Open the socket and run the hello handshake.  Shared by the initial
 * connect and by reconnect(), so both enforce the same protocol rules. */
static int client_handshake(MusicosClient *c, char *hello, size_t hello_cap,
                            char *err, size_t err_cap) {
    c->fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (c->fd < 0) {
        set_err(err, err_cap, "socket() failed");
        return -1;
    }
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    if (strlen(c->sock) >= sizeof(addr.sun_path)) {
        set_err(err, err_cap, "socket path too long");
        close(c->fd);
        c->fd = -1;
        return -1;
    }
    memcpy(addr.sun_path, c->sock, strlen(c->sock) + 1);
    if (connect(c->fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        set_err(err, err_cap, "connect failed");
        close(c->fd);
        c->fd = -1;
        return -1;
    }
    char params[192];
    snprintf(params, sizeof(params),
             "{\"client\":\"%s\",\"role\":\"%s\",\"protocol_version\":2,"
             "\"subscribe\":[\"*\"]}",
             c->name, c->role);
    char res[LINE_MAX_BYTES];
    int rc = musicos_client__request(c, "session.hello", params, hello ? hello : res,
                     hello ? hello_cap : sizeof(res), err, err_cap);
    if (rc != 1) {
        if (rc == 0 && err && err_cap) snprintf(err, err_cap, "hello rejected");
        close(c->fd);
        c->fd = -1;
        return -1;
    }
    c->hello_done = 1;
    return 0;
}

MusicosClient *musicos_client_connect(const char *sock_path, const char *name,
                                      const char *role, char *hello,
                                      size_t hello_cap, char *err,
                                      size_t err_cap) {
    if (!sock_path) sock_path = "/run/musicos/core.sock";
    MusicosClient *c = calloc(1, sizeof(*c));
    if (!c) return NULL;
    pthread_mutexattr_t attr;
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&c->mu, &attr);
    pthread_mutexattr_destroy(&attr);
    c->fd = -1;
    snprintf(c->sock, sizeof(c->sock), "%s", sock_path);
    snprintf(c->name, sizeof(c->name), "%s", name ? name : "musicos-client");
    snprintf(c->role, sizeof(c->role), "%s", role ? role : "observer");
    if (client_handshake(c, hello, hello_cap, err, err_cap) != 0) {
        pthread_mutex_destroy(&c->mu);
        free(c->line);
        free(c);
        return NULL;
    }
    return c;
}

int musicos_client_reconnect(MusicosClient *c, char *err, size_t err_cap) {
    if (!c) return -1;
    pthread_mutex_lock(&c->mu);
    if (c->fd >= 0) close(c->fd);
    c->fd = -1;
    c->line_len = 0;
    c->hello_done = 0;
    int rc = client_handshake(c, NULL, 0, err, err_cap);
    pthread_mutex_unlock(&c->mu);
    return rc;
}

void musicos_client_disconnect(MusicosClient *c) {
    if (!c) return;
    pthread_mutex_lock(&c->mu);
    if (c->fd >= 0) close(c->fd);
    c->fd = -1;
    c->line_len = 0;
    c->hello_done = 0;
    pthread_mutex_unlock(&c->mu);
}

int musicos_client_connected(const MusicosClient *c) {
    return c && c->fd >= 0;
}

unsigned musicos_client_last_event_seq(const MusicosClient *c) {
    return c ? c->last_event_seq : 0;
}

int musicos_client_call(MusicosClient *c, const char *method,
                        const char *params_json, char *result,
                        size_t result_cap, char *err, size_t err_cap) {
    if (!c) return -1;
    pthread_mutex_lock(&c->mu);
    if (c->fd < 0) {
        if (err && err_cap) snprintf(err, err_cap, "not connected");
        pthread_mutex_unlock(&c->mu);
        return -1;
    }
    if (c->in_dispatch) {
        if (err && err_cap) snprintf(err, err_cap, "REENTRANT: call from callback");
        pthread_mutex_unlock(&c->mu);
        return -1;
    }
    int rc = musicos_client__request(c, method, params_json, result, result_cap, err, err_cap);
    pthread_mutex_unlock(&c->mu);
    return rc;
}

void musicos_client_set_event_cb(MusicosClient *c, MusicosEventCb cb, void *ctx) {
    if (!c) return;
    c->cb = cb;
    c->cb_ctx = ctx;
}

int musicos_client_pump(MusicosClient *c, int timeout_ms) {
    if (!c) return 0;
    pthread_mutex_lock(&c->mu);
    if (c->fd < 0) {
        pthread_mutex_unlock(&c->mu);
        return 0;
    }
    int n = 0;
    for (;;) {
        char line[LINE_MAX_BYTES];
        if (take_line(c, line, sizeof(line))) {
            int got = 0;
            c->in_dispatch = 1;
            dispatch_line(c, line, &got);
            c->in_dispatch = 0;
            n++;
            continue;
        }
        int r = read_line(c, n ? 0 : timeout_ms);
        if (r < 0) {
            /* Daemon restart / socket teardown: mark the client dead instead
             * of leaving a poisoned fd that later calls would write to. */
            if (c->fd >= 0) close(c->fd);
            c->fd = -1;
            c->line_len = 0;
        }
        if (r <= 0) break;
    }
    pthread_mutex_unlock(&c->mu);
    return n;
}

int musicos_client_subscribe_all(MusicosClient *c) {
    char res[256];
    char err[256];
    return musicos_client_call(c, "session.subscribe",
                               "{\"subscribe\":[\"*\"]}", res, sizeof(res), err,
                               sizeof(err)) == 1;
}

int musicos_client_fd(const MusicosClient *c) { return c ? c->fd : -1; }

void musicos_client_close(MusicosClient *c) {
    if (!c) return;
    pthread_mutex_lock(&c->mu);
    if (c->fd >= 0) close(c->fd);
    c->fd = -1;
    pthread_mutex_unlock(&c->mu);
    pthread_mutex_destroy(&c->mu);
    free(c->line);
    free(c);
}
