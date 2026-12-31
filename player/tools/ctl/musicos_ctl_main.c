/* musicos_ctl_main.c - the debug CLI for the control plane.
 *
 *   musicos-ctl [-s SOCK] METHOD [PARAMS_JSON]   raw JSON request
 *   musicos-ctl [-s SOCK] --events MS            raw event dump for MS ms
 *   musicos-ctl [-s SOCK] --status               committed MfView as JSON
 *   musicos-ctl [-s SOCK] --watch [MS]           typed SDK event stream
 *
 * ADR-0100 Phase 2a made this a libmusicos_frontend.a consumer: --status and
 * --watch read the SDK's committed view / typed events, while the two byte
 * level debug modes keep the pre-SDK contract (same output, same exit codes)
 * through app/ctl_raw.c (mf_transport_unix + wire/json).  The CLI links only
 * libmusicos_frontend.a + libmusicos_wire.a: no musicos_client.c, no
 * compat_shim, no core archive.
 */
#include "ctl_raw.h"
#include "ctl_view.h"
#include "ctl_watch.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <musicos_frontend/mf.h>

enum Mode {
    MODE_METHOD = 0,
    MODE_EVENTS,
    MODE_STATUS,
    MODE_WATCH
};

static int g_events_seen;

static void usage(void) {
    fprintf(stderr,
            "usage: musicos-ctl [-s SOCK] METHOD [PARAMS_JSON]\n"
            "       musicos-ctl [-s SOCK] --events MS\n"
            "       musicos-ctl [-s SOCK] --status\n"
            "       musicos-ctl [-s SOCK] --watch [MS]\n");
}

static uint64_t now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

/* ---- raw debug sessions ------------------------------------------------ */

static void on_raw_event(void *ctx, const char *event, const char *data_json) {
    (void)ctx;
    g_events_seen++;
    printf("%s %s\n", event, data_json);
    fflush(stdout);
}

static int run_raw_method(const char *sock, const char *method,
                          const char *params) {
    char err[256] = "";
    CtlRaw *raw = ctl_raw_open(sock, "musicos-ctl", "controller", err,
                               sizeof(err));
    if (!raw) {
        fprintf(stderr, "musicos-ctl: %s\n", err[0] ? err : "cannot connect");
        return 1;
    }
    ctl_raw_set_event_cb(raw, on_raw_event, NULL);
    const size_t cap = 512 * 1024;   /* a whole frame, see CTL_LINE_MAX */
    char *result = malloc(cap);
    if (!result) {
        ctl_raw_close(raw);
        fprintf(stderr, "musicos-ctl: out of memory\n");
        return 1;
    }
    result[0] = 0;
    int rc = ctl_raw_call(raw, method, params, result, cap, err, sizeof(err));
    int ret = 0;
    if (rc == 1) {
        printf("%s\n", result[0] ? result : "{}");
    } else {
        fprintf(stderr, "musicos-ctl: %s\n",
                err[0] ? err : "request failed");
        ret = 1;
    }
    free(result);
    ctl_raw_close(raw);
    return ret;
}

static int run_raw_events(const char *sock, int events_ms) {
    char err[256] = "";
    CtlRaw *raw = ctl_raw_open(sock, "musicos-ctl", "observer", err,
                               sizeof(err));
    if (!raw) {
        fprintf(stderr, "musicos-ctl: %s\n", err[0] ? err : "cannot connect");
        return 1;
    }
    ctl_raw_set_event_cb(raw, on_raw_event, NULL);
    uint64_t start = now_ms();
    while ((int64_t)(now_ms() - start) < events_ms) {
        if (ctl_raw_pump(raw, 50) < 0) break;
    }
    ctl_raw_close(raw);
    if (getenv("MUSICOS_CTL_QUIET") == NULL)
        fprintf(stderr, "musicos-ctl: %d event(s)\n", g_events_seen);
    return 0;
}

static MfClient *open_sdk(const char *sock, MfRole role, bool reconnect,
                          MfEventFn cb) {
    MfConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.client_name = "musicos-ctl";
    cfg.role = role;
    errno = 0;
    cfg.transport = mf_transport_unix(sock);
    cfg.on_event = cb;
    cfg.auto_reconnect = reconnect;
    if (!cfg.transport.ctx) {
        int e = errno;
        fprintf(stderr, "musicos-ctl: %s\n",
                e ? strerror(e) : "cannot connect");
        return NULL;
    }
    MfErrorInfo e;
    memset(&e, 0, sizeof(e));
    MfClient *mf = mf_open(&cfg, &e);
    if (!mf)
        fprintf(stderr, "musicos-ctl: %s: %s\n", mf_error_name(e.code),
                e.message);
    return mf;
}

static int run_status(const char *sock) {
    MfClient *mf = open_sdk(sock, MF_ROLE_OBSERVER, false, NULL);
    if (!mf) return 1;
    int rc = ctl_view_status(mf);
    mf_close(mf);
    return rc;
}

static int run_watch(const char *sock, int watch_ms) {
    MfClient *mf = open_sdk(sock, MF_ROLE_OBSERVER, true, ctl_watch_on_event);
    if (!mf) return 1;
    int rc = ctl_watch_run(mf, watch_ms);
    mf_close(mf);
    return rc;
}

/* ---- argument parsing -------------------------------------------------- */

static int parse_ms(const char *s) {
    char *end = NULL;
    long v = strtol(s, &end, 10);
    if (!end || *end || v < 0 || v > 86400000L) return -1;
    return (int)v;
}

int main(int argc, char **argv) {
    const char *sock = NULL;
    int mode = -1;
    int events_ms = -1;
    int watch_ms = -1;
    int i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "-s") && i + 1 < argc) {
            sock = argv[++i];
        } else if (!strcmp(a, "--events") && i + 1 < argc) {
            if (mode >= 0) {
                fprintf(stderr, "musicos-ctl: only one mode may be given\n");
                return 2;
            }
            mode = MODE_EVENTS;
            events_ms = parse_ms(argv[++i]);
            if (events_ms < 0) {
                fprintf(stderr, "musicos-ctl: --events needs milliseconds\n");
                return 2;
            }
        } else if (!strcmp(a, "--watch")) {
            if (mode >= 0) {
                fprintf(stderr, "musicos-ctl: only one mode may be given\n");
                return 2;
            }
            mode = MODE_WATCH;
            if (i + 1 < argc && parse_ms(argv[i + 1]) >= 0)
                watch_ms = parse_ms(argv[++i]);
        } else if (!strcmp(a, "--status")) {
            if (mode >= 0) {
                fprintf(stderr, "musicos-ctl: only one mode may be given\n");
                return 2;
            }
            mode = MODE_STATUS;
        } else if (!strcmp(a, "-h") || !strcmp(a, "--help")) {
            usage();
            return 2;
        } else {
            break;
        }
    }
    if (mode < 0) {
        if (i >= argc) {
            fprintf(stderr, "musicos-ctl: missing METHOD\n");
            return 2;
        }
        mode = MODE_METHOD;
    } else if (i < argc) {
        fprintf(stderr, "musicos-ctl: unexpected argument '%s'\n", argv[i]);
        usage();
        return 2;
    }

    char def[108];
    if (!sock) {
        mf_default_sock_path(def, sizeof(def));
        sock = def;
    }
    switch (mode) {
    case MODE_EVENTS:
        return run_raw_events(sock, events_ms);
    case MODE_STATUS:
        return run_status(sock);
    case MODE_WATCH:
        return run_watch(sock, watch_ms);
    default: {
        const char *method = argv[i];
        const char *params = (i + 1 < argc) ? argv[i + 1] : NULL;
        return run_raw_method(sock, method, params);
    }
    }
}
