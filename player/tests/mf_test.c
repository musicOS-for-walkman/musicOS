/* mf_test.c - ADR-0100 Phase 1a acceptance gate for libmusicos_frontend.a.
 *
 * One business suite runs twice:
 *   1. mf_transport_unix() against the real two-process ./musicosd-host;
 *   2. musicos_inproc_bridge_open() against an in-process real RpcServer.
 * Then a byte-level suite drives mf_transport_fd() over a scripted
 * socketpair peer: half-frame writes/reads, EAGAIN back pressure, a 64-slot
 * send queue, a seq gap, heartbeat timeout, peer disconnect/recovery,
 * pending-operation polling through system.op_result, and the screen /
 * suspend ACK wire contracts.
 *
 *   make mf-test
 */
#define _GNU_SOURCE
#include "musicos_frontend/mf.h"

#include "platform/inproc/inproc_bridge.h"
#include "daemon/core/player.h"
#include "daemon/core/settings.h"
#include "daemon/core/snapshot.h"
#include "daemon/rpc/rpc_internal.h"
#include "sdk/src/mf_internal.h"
#include "shared/wire/json.h"
#include "shared/wire/tap_shm.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int g_failures;
#define CHECK(c) do { if (!(c)) { \
    printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); g_failures++; } \
} while (0)

static void sleep_ms(int ms) {
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

/* ---- event capture ---------------------------------------------------- */

typedef struct EventLog {
    int volume_events;
    int playback_events;
    int queue_events;
    int sync_resyncing;
    int sync_online;
    int connection_down;
    int connection_up;
    int op_result_events;
    MfOpState last_op_state;
    int screen_seen;
    bool screen_on;
    uint32_t screen_ack_id;
    char screen_name[32];
    int screen_applied;
    bool screen_applied_acked;
    int suspend_seen;
    uint32_t suspend_ack_id;
    int toast_events;
    int artwork_events;
    bool artwork_ready;
    char artwork_path[512];
    char artwork_source[512];
} EventLog;

static EventLog g_ev;

/* Regression for the event/commit ordering: the callback below submits a
 * command from inside on_event, which must be stamped with the event's own
 * commit point (published before callbacks run). */
static MfClient *g_cb_mf;
static int g_cb_issue;
static MfOpId g_cb_op;
static MfError g_cb_code;

static void ev_reset(void) {
    memset(&g_ev, 0, sizeof(g_ev));
    g_ev.last_op_state = MF_OP_UNKNOWN;
}

static void on_event(void *ctx, const MfEvent *ev) {
    (void)ctx;
    switch (ev->kind) {
    case MF_EV_VOLUME_CHANGED:
        g_ev.volume_events++;
        break;
    case MF_EV_PLAYBACK_STATE:
        g_ev.playback_events++;
        break;
    case MF_EV_QUEUE_CHANGED:
        g_ev.queue_events++;
        if (g_cb_issue && g_cb_mf && g_cb_op == 0) {
            MfOpId op = 0;
            g_cb_code = mf_cmd_set_volume(g_cb_mf, 40, &op);
            if (g_cb_code == MF_OK) g_cb_op = op;
        }
        break;
    case MF_EV_SYNC_STATE:
        if (ev->u.sync.state == MF_SYNC_RESYNCING) g_ev.sync_resyncing++;
        if (ev->u.sync.state == MF_SYNC_ONLINE) g_ev.sync_online++;
        break;
    case MF_EV_CONNECTION:
        if (ev->u.connection.connected) g_ev.connection_up++;
        else g_ev.connection_down++;
        break;
    case MF_EV_OP_RESULT:
        g_ev.op_result_events++;
        g_ev.last_op_state = ev->u.op_result.state;
        break;
    case MF_EV_SCREEN_TRANSITION:
        g_ev.screen_seen++;
        g_ev.screen_on = ev->u.screen.on;
        g_ev.screen_ack_id = ev->u.screen.ack_id;
        snprintf(g_ev.screen_name, sizeof(g_ev.screen_name), "%s",
                 ev->u.screen.name);
        break;
    case MF_EV_SCREEN_APPLIED:
        g_ev.screen_applied++;
        g_ev.screen_applied_acked = ev->u.screen_applied.acked;
        break;
    case MF_EV_SUSPEND_RESUME:
        g_ev.suspend_seen++;
        g_ev.suspend_ack_id = ev->u.suspend.ack_id;
        break;
    case MF_EV_TOAST:
        g_ev.toast_events++;
        break;
    case MF_EV_ARTWORK_READY:
        g_ev.artwork_events++;
        g_ev.artwork_ready = ev->u.artwork.ready;
        snprintf(g_ev.artwork_path, sizeof(g_ev.artwork_path), "%s",
                 ev->u.artwork.path);
        snprintf(g_ev.artwork_source, sizeof(g_ev.artwork_source), "%s",
                 ev->u.artwork.source_path);
        break;
    default:
        break;
    }
}

/* ---- pumping helpers -------------------------------------------------- */

typedef void (*PumpFn)(void *ctx);

static void pump_once(MfClient *mf, PumpFn pump, void *ctx) {
    (void)mf_tick(mf);
    if (pump) pump(ctx);
}

static MfOpState wait_op(MfClient *mf, MfOpId op, int timeout_ms, PumpFn pump,
                         void *ctx) {
    MfOpState st = MF_OP_PENDING;
    for (int i = 0; i < timeout_ms / 5 + 1; i++) {
        st = mf_op_state(mf, op);
        if (st != MF_OP_PENDING) return st;
        pump_once(mf, pump, ctx);
        sleep_ms(5);
    }
    return mf_op_state(mf, op);
}

static int wait_sync(MfClient *mf, MfSyncState want, int timeout_ms,
                     PumpFn pump, void *ctx) {
    for (int i = 0; i < timeout_ms / 5 + 1; i++) {
        if (mf_sync_state(mf) == want) return 0;
        pump_once(mf, pump, ctx);
        sleep_ms(5);
    }
    return mf_sync_state(mf) == want ? 0 : -1;
}

static int wait_volume(MfClient *mf, int want, int timeout_ms, PumpFn pump,
                       void *ctx) {
    for (int i = 0; i < timeout_ms / 5 + 1; i++) {
        const MfView *v = mf_view(mf);
        if (v && v->volume.value == want) return 0;
        pump_once(mf, pump, ctx);
        sleep_ms(5);
    }
    return -1;
}

static int wait_screen(MfClient *mf, bool on, int timeout_ms, PumpFn pump,
                       void *ctx) {
    for (int i = 0; i < timeout_ms / 5 + 1; i++) {
        if (g_ev.screen_seen && g_ev.screen_on == on) return 0;
        pump_once(mf, pump, ctx);
        sleep_ms(5);
    }
    return -1;
}

static int wait_screen_applied(MfClient *mf, int timeout_ms, PumpFn pump,
                               void *ctx) {
    for (int i = 0; i < timeout_ms / 5 + 1; i++) {
        if (g_ev.screen_applied) return 0;
        pump_once(mf, pump, ctx);
        sleep_ms(5);
    }
    return -1;
}

/* White-box round trip through the SDK's own system.op_result request path.
 * The public API only polls after a `pending` reply, which none of the first
 * batch handlers return; the daemon ledger must still be queried the real way. */
static int query_op_result(MfClient *mf, MfOpId op) {
    MfOpSlot *slot = mf__op_find(mf, op);
    if (!slot) return -1;
    char params[96];
    snprintf(params, sizeof(params), "{\"op_id\":\"%s\"}", slot->id_str);
    return mf__enqueue(mf, MF_REQ_OP_RESULT, slot->id, slot->id_str,
                       "system.op_result", params) == MF_OK
               ? 0
               : -1;
}

/* ---- the shared dual-channel suite ------------------------------------ */

static int run_dual_suite(const char *name, MfClient *mf,
                          int (*force_change)(void *ctx), void *force_ctx,
                          PumpFn pump, void *pump_ctx) {
    printf("mf_test: dual channel %s\n", name);
    ev_reset();
    CHECK(mf != NULL);
    if (!mf) return -1;

    const MfHelloInfo *hi = mf_hello_info(mf);
    CHECK(hi && hi->protocol_version == MF_PROTOCOL_VERSION);
    CHECK(hi && hi->device[0]);
    CHECK(mf_sync_state(mf) == MF_SYNC_ONLINE);
    const MfView *v = mf_view(mf);
    CHECK(v && v->commit.daemon_instance[0]);
    CHECK(v && v->volume.value >= 0 && v->volume.value <= 120);
    CHECK(v && v->playback.song >= -1);
    CHECK(v && v->queue.count >= 0);
    CHECK(mf_lib_page_count(mf) == (int)mf_lib_track_count(mf));
    CHECK(mf_lib_generation(mf) == v->commit.library_generation);

    /* 1. Settle: the real daemon may still be committing its startup scan, so
     * the hello commit point can already be stale.  A mutating command either
     * applies or triggers exactly one resync, after which it is fresh. */
    MfOpId op = 0;
    MfError rc = mf_cmd_set_volume(mf, 41, &op);
    CHECK(rc == MF_OK && op != 0);
    MfOpState st = wait_op(mf, op, 4000, pump, pump_ctx);
    if (st == MF_OP_STALE) {
        CHECK(wait_sync(mf, MF_SYNC_ONLINE, 5000, pump, pump_ctx) == 0);
        rc = mf_cmd_set_volume(mf, 41, &op);
        CHECK(rc == MF_OK && op != 0);
        st = wait_op(mf, op, 4000, pump, pump_ctx);
    }
    CHECK(st == MF_OP_APPLIED);
    CHECK(wait_volume(mf, 41, 2000, pump, pump_ctx) == 0);
    CHECK(g_ev.volume_events > 0);

    /* 2. The daemon ledger answers system.op_result for the same op_id, and
     * the SDK decodes the terminal state (not just the immediate reply). */
    CHECK(query_op_result(mf, op) == 0);
    for (int i = 0; i < 100; i++) {
        pump_once(mf, pump, pump_ctx);
        if (mf_op_state(mf, op) == MF_OP_APPLIED &&
            g_ev.last_op_state == MF_OP_APPLIED)
            break;
        sleep_ms(5);
    }
    CHECK(mf_op_state(mf, op) == MF_OP_APPLIED);
    CHECK(g_ev.op_result_events > 0);

    /* 3. Playback command: applied and observable as an operation result. */
    rc = mf_cmd_play(mf, &op);
    CHECK(rc == MF_OK && op != 0);
    st = wait_op(mf, op, 4000, pump, pump_ctx);
    CHECK(st == MF_OP_APPLIED);
    CHECK(g_ev.volume_events + g_ev.playback_events > 0);

    /* 3b. Phase 1b queue replacement against the real daemon: the replica
     * supplies UID+path, the SDK resolves the library indices, and the queue
     * event then produces a row-specific MfTrackRef. */
    if (mf_lib_page_count(mf) >= 2) {
        MfQueueItem items[2];
        CHECK(mf_lib_make_queue_item(mf, 0, &items[0]));
        CHECK(mf_lib_make_queue_item(mf, 1, &items[1]));
        MfCommitPoint qcp = mf_commit_point(mf);
        MfQueueOrigin org = { .kind = 2, .arg = "An \"Album\" | 1",
                              .arg2 = "Artist", .scroll_y = 120,
                              .parent_scroll_y = 340, .trail = "0,340" };
        rc = mf_cmd_queue_set_origin(mf, &qcp, items, 2, 1, "phase1b", &org,
                                     &op);
        CHECK(rc == MF_OK && op != 0);
        st = wait_op(mf, op, 4000, pump, pump_ctx);
        CHECK(st == MF_OP_APPLIED);
        for (int i = 0; i < 800; i++) {
            pump_once(mf, pump, pump_ctx);
            if (mf_view(mf)->queue.count == 2) break;
            sleep_ms(5);
        }
        CHECK(mf_view(mf)->queue.count == 2);
        /* The page the queue came from is readable by any client. */
        const MfQueueOrigin *got = &mf_view(mf)->queue.origin;
        CHECK(got->kind == org.kind);
        CHECK(!strcmp(got->arg, org.arg) && !strcmp(got->arg2, org.arg2));
        CHECK(got->scroll_y == 120 && got->parent_scroll_y == 340);
        CHECK(!strcmp(got->trail, org.trail));
        MfTrackRef qref;
        CHECK(mf_queue_make_ref(mf, 0, &qref));
        CHECK(qref.queue_row == 0);
        rc = mf_cmd_play_track(mf, &qref, &op);
        CHECK(rc == MF_OK && op != 0);
        CHECK(wait_op(mf, op, 4000, pump, pump_ctx) == MF_OP_APPLIED);
    }

    /* 3c. Real domain writes (route.set_mix, eq.set_curve + async eq.apply +
     * eq.restore) and a real rejection (unknown settings key) exercise the
     * domain command envelopes against the daemon, not just the scripted peer. */
    rc = mf_cmd_route_set_mix(mf, 1, 5000, &op);
    CHECK(rc == MF_OK && op != 0);
    CHECK(wait_op(mf, op, 4000, pump, pump_ctx) == MF_OP_APPLIED);
    if (mf_view(mf)->eq.present && mf_view(mf)->eq.available) {
        MfEqView curve = mf_view(mf)->eq;
        curve.band_count = MF_EQ_BANDS;
        curve.preamp_auto = true;
        curve.bands[0].index = 0;
        curve.bands[0].type = MF_EQ_TYPE_LOW_SHELF;
        curve.bands[0].fc = 100.0;
        curve.bands[0].q = 0.7;
        curve.bands[0].gain_db = 3.5;
        curve.bands[0].on = true;
        rc = mf_cmd_eq_set_curve(mf, &curve, &op);
        CHECK(rc == MF_OK && op != 0);
        CHECK(wait_op(mf, op, 4000, pump, pump_ctx) == MF_OP_APPLIED);
        rc = mf_cmd_eq_apply(mf, &op);
        CHECK(rc == MF_OK && op != 0);
        CHECK(wait_op(mf, op, 4000, pump, pump_ctx) == MF_OP_APPLIED);
        CHECK(mf_view(mf)->eq.state == 2);
        CHECK(!mf_view(mf)->eq.dirty);
        rc = mf_cmd_eq_restore(mf, &op);
        CHECK(rc == MF_OK && op != 0);
        CHECK(wait_op(mf, op, 4000, pump, pump_ctx) == MF_OP_APPLIED);
        CHECK(!mf_view(mf)->eq.dirty);
    }
    rc = mf_cmd_settings_set(mf, "nonexistent.key", 1, &op);
    CHECK(rc == MF_OK && op != 0);
    CHECK(wait_op(mf, op, 4000, pump, pump_ctx) == MF_OP_REJECTED);
    CHECK(mf_op_message(mf, op)[0] != 0);

    /* 4. Local STALE fast reject: the UI rendered against an older generation,
     * so nothing may reach the wire. */
    MfCommitPoint cp = mf_commit_point(mf);
    MfTrackRef ref;
    memset(&ref, 0, sizeof(ref));
    ref.commit = cp;
    snprintf(ref.track_uid, sizeof(ref.track_uid), "0123456789abcdef");
    snprintf(ref.path, sizeof(ref.path), "/music/stale.flac");
    ref.queue_row = 0;
    ref.commit.library_generation++;
    MfOpId stale_op = 12345;
    rc = mf_cmd_play_track(mf, &ref, &stale_op);
    CHECK(rc == MF_ERR_STALE);
    CHECK(stale_op == 0);
    ref.commit = cp;
    ref.commit.daemon_instance[0] =
        (ref.commit.daemon_instance[0] == '0') ? '1' : '0';
    rc = mf_cmd_play_track(mf, &ref, &stale_op);
    CHECK(rc == MF_ERR_STALE);
    ref.commit = cp;
    ref.queue_row = -1;
    rc = mf_cmd_play_track(mf, &ref, &stale_op);
    CHECK(rc == MF_ERR_INVALID_ARG);

    /* 5. Server-side STALE: change the daemon commit point behind the SDK's
     * back, then submit a command with the old triad.  The reply must turn
     * into MF_OP_STALE and trigger a shadow resync that ends ONLINE with a
     * new commit point and the old view kept readable meanwhile. */
    MfCommitPoint before = mf_commit_point(mf);
    CHECK(force_change(force_ctx) == 0);
    rc = mf_cmd_play(mf, &op);
    CHECK(rc == MF_OK && op != 0);
    st = wait_op(mf, op, 5000, pump, pump_ctx);
    CHECK(st == MF_OP_STALE);
    CHECK(wait_sync(mf, MF_SYNC_ONLINE, 6000, pump, pump_ctx) == 0);
    MfCommitPoint after = mf_commit_point(mf);
    CHECK(!mf__commit_equal(&before, &after));
    CHECK(mf_view(mf)->queue.epoch == after.queue_epoch);

    /* 5b. A command submitted from inside on_event (allowed by the API) must
     * use the event's commit point, which has to be published before the
     * callback runs.  Without that ordering the daemon answers STALE. */
    g_cb_mf = mf;
    g_cb_issue = 1;
    g_cb_op = 0;
    g_cb_code = MF_OK;
    CHECK(force_change(force_ctx) == 0);
    for (int i = 0; i < 800; i++) {
        pump_once(mf, pump, pump_ctx);
        if (g_cb_op && mf_op_state(mf, g_cb_op) != MF_OP_PENDING) break;
        sleep_ms(5);
    }
    CHECK(g_cb_code == MF_OK);
    CHECK(g_cb_op != 0);
    CHECK(mf_op_state(mf, g_cb_op) == MF_OP_APPLIED);
    /* The event also updated the projected queue, not just the commit point. */
    CHECK(mf_view(mf)->queue.epoch == mf_commit_point(mf).queue_epoch);
    g_cb_issue = 0;
    g_cb_mf = NULL;

    /* 6. Screen handshake: the SDK must NOT answer for the frontend. */
    ev_reset();
    rc = mf_power_set_screen(mf, false, 2000, &op);
    CHECK(rc == MF_OK && op != 0);
    st = wait_op(mf, op, 4000, pump, pump_ctx);
    CHECK(st == MF_OP_APPLIED);
    CHECK(wait_screen(mf, false, 3000, pump, pump_ctx) == 0);
    CHECK(g_ev.screen_ack_id != 0);
    CHECK(!g_ev.screen_applied);   /* nothing acked yet */
    rc = mf_ack_screen(mf, g_ev.screen_name, g_ev.screen_ack_id);
    CHECK(rc == MF_OK);
    CHECK(wait_screen_applied(mf, 4000, pump, pump_ctx) == 0);
    CHECK(g_ev.screen_applied_acked);
    return 0;
}

/* ---- AF_UNIX channel: real musicosd-host ------------------------------ */

static pid_t g_daemon_pid;
static char g_sock[160];
static char g_runtime[256];
static char g_config[300];
static char g_data[300];
static char g_dbpath[320];
static char g_music[300];
static char g_target[300];

static void stop_daemon(void) {
    if (g_daemon_pid <= 0) return;
    kill(g_daemon_pid, SIGTERM);
    int st = 0;
    for (int i = 0; i < 100; i++) {
        if (waitpid(g_daemon_pid, &st, WNOHANG) == g_daemon_pid) {
            g_daemon_pid = 0;
            return;
        }
        sleep_ms(20);
    }
    kill(g_daemon_pid, SIGKILL);
    waitpid(g_daemon_pid, &st, 0);
    g_daemon_pid = 0;
}

/* A path can exist between bind() and listen(); stat() alone would let the
 * parent connect into ECONNREFUSED.  Probe with a real connect so readiness
 * means "the listening socket accepts", not "a filesystem entry exists". */
static int daemon_ready(const char *path) {
    struct stat stbuf;
    if (stat(path, &stbuf) != 0) return 0;
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return 0;
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    if (strlen(path) >= sizeof(addr.sun_path)) {
        close(fd);
        return 0;
    }
    memcpy(addr.sun_path, path, strlen(path) + 1);
    int ok = connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0;
    close(fd);
    return ok;
}

static int start_daemon(void) {
    snprintf(g_runtime, sizeof(g_runtime), "/tmp/musicos-mf-test-%u",
             (unsigned)getpid());
    snprintf(g_config, sizeof(g_config), "%s/config", g_runtime);
    snprintf(g_data, sizeof(g_data), "%s/data", g_runtime);
    snprintf(g_dbpath, sizeof(g_dbpath), "%s/library.db", g_data);
    snprintf(g_music, sizeof(g_music), "%s/Music", g_runtime);
    snprintf(g_target, sizeof(g_target), "%s/frontend.target", g_runtime);
    mkdir(g_runtime, 0700);
    mkdir(g_config, 0700);
    mkdir(g_data, 0700);
    mkdir(g_music, 0700);
    if (strlen(g_runtime) + sizeof("/core.sock") > sizeof(g_sock)) return -1;
    memcpy(g_sock, g_runtime, strlen(g_runtime));
    memcpy(g_sock + strlen(g_runtime), "/core.sock", sizeof("/core.sock"));

    FILE *src = fopen("build/dump-fixtures/library.db", "rb");
    if (src) {
        FILE *out = fopen(g_dbpath, "wb");
        if (out) {
            char buf[8192];
            size_t n;
            while ((n = fread(buf, 1, sizeof(buf), src)) > 0)
                fwrite(buf, 1, n, out);
            fclose(out);
        }
        fclose(src);
    }

    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        setenv("HOME", g_runtime, 1);
        setenv("XDG_CONFIG_HOME", g_config, 1);
        setenv("XDG_DATA_HOME", g_data, 1);
        setenv("MUSICOS_SOCK", g_sock, 1);
        setenv("MUSICOS_DB_PATH", g_dbpath, 1);
        setenv("MUSICOS_MUSIC_ROOT", g_music, 1);
        setenv("MUSICOS_FRONTEND_TARGET", g_target, 1);
        char tap[160];
        snprintf(tap, sizeof(tap), "/musicos-mf-test-tap-%u", (unsigned)getpid());
        execl("./musicosd-host", "musicosd-host", "--socket", g_sock,
              "--no-session", "--tap", tap, "--idle-scale", "1000",
              (char *)NULL);
        _exit(127);
    }
    g_daemon_pid = pid;
    for (int i = 0; i < 500; i++) {
        if (daemon_ready(g_sock)) return 0;
        sleep_ms(20);
    }
    return -1;
}

/* Minimal blocking side connection used only to move the daemon's queue epoch
 * so the SDK's commit point becomes stale.  It speaks the same NDJSON. */
typedef struct RawConn {
    int fd;
    char buf[16384];
    size_t len;
} RawConn;

static int raw_open(RawConn *r) {
    memset(r, 0, sizeof(*r));
    r->fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (r->fd < 0) return -1;
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    if (strlen(g_sock) >= sizeof(addr.sun_path)) {
        close(r->fd);
        r->fd = -1;
        return -1;
    }
    memcpy(addr.sun_path, g_sock, strlen(g_sock) + 1);
    if (connect(r->fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(r->fd);
        r->fd = -1;
        return -1;
    }
    return 0;
}

static int raw_line(RawConn *r, char *out, size_t cap, int timeout_ms) {
    for (int i = 0; i < timeout_ms / 5 + 1; i++) {
        char *nl = memchr(r->buf, '\n', r->len);
        if (nl) {
            size_t n = (size_t)(nl - r->buf);
            if (n >= cap) n = cap - 1;
            memcpy(out, r->buf, n);
            out[n] = 0;
            memmove(r->buf, nl + 1, r->len - n - 1);
            r->len -= n + 1;
            return 0;
        }
        struct pollfd pf;
        pf.fd = r->fd;
        pf.events = POLLIN;
        pf.revents = 0;
        if (poll(&pf, 1, 5) > 0) {
            ssize_t n = recv(r->fd, r->buf + r->len,
                             sizeof(r->buf) - r->len, 0);
            if (n <= 0) return -1;
            r->len += (size_t)n;
        }
    }
    return -1;
}

static int raw_request(RawConn *r, const char *req, char *out, size_t cap) {
    size_t n = strlen(req);
    if (send(r->fd, req, n, MSG_NOSIGNAL) != (ssize_t)n) return -1;
    return raw_line(r, out, cap, 2000);
}

static int extract_object(const char *text, const char *key, char *out,
                          size_t cap) {
    const char *p = strstr(text, key);
    if (!p) return -1;
    p += strlen(key);
    while (*p == ' ') p++;
    if (*p != '{') return -1;
    int depth = 0, instr = 0;
    size_t n = 0;
    for (const char *q = p; *q; q++) {
        if (instr) {
            if (*q == '\\' && q[1]) {
                q++;
                continue;
            }
            if (*q == '"') instr = 0;
        } else if (*q == '"') {
            instr = 1;
        } else if (*q == '{') {
            depth++;
        } else if (*q == '}' && --depth == 0) {
            size_t len = (size_t)(q - p + 1);
            if (len + 1 > cap) return -1;
            memcpy(out, p, len);
            out[len] = 0;
            return 0;
        }
        n++;
    }
    (void)n;
    return -1;
}

/* Bump the daemon queue epoch through a real queue.set on a side connection. */
static int unix_force_change(void *ctx) {
    (void)ctx;
    RawConn r;
    if (raw_open(&r) != 0) return -1;
    char line[8192];
    int rc = -1;
    if (raw_request(&r,
                    "{\"id\":1,\"method\":\"session.hello\",\"params\":{"
                    "\"client\":\"mf-test-side\",\"role\":\"controller\","
                    "\"protocol_version\":2,\"subscribe\":[]}}\n",
                    line, sizeof(line)) != 0)
        goto out;
    char sg[256];
    if (extract_object(line, "\"session_generation\":", sg, sizeof(sg)) != 0)
        goto out;
    if (raw_request(&r, "{\"id\":2,\"method\":\"library.list\",\"params\":{"
                        "\"offset\":0,\"limit\":1}}\n",
                    line, sizeof(line)) != 0)
        goto out;
    const char *u = strstr(line, "\"uid\":\"");
    if (!u) goto out;
    u += 7;
    const char *e = strchr(u, '"');
    if (!e || e == u) goto out;
    char uid[64];
    size_t ulen = (size_t)(e - u);
    if (ulen >= sizeof(uid)) goto out;
    memcpy(uid, u, ulen);
    uid[ulen] = 0;
    static unsigned epoch_seq;
    char req[1024];
    snprintf(req, sizeof(req),
             "{\"id\":3,\"method\":\"queue.set\",\"params\":{\"indices\":[0],"
             "\"uids\":[\"%s\"],\"start\":0,\"op_id\":\"mf-test-epoch-%u-%u\","
             "\"session_generation\":%s}}\n",
             uid, (unsigned)getpid(), ++epoch_seq, sg);
    if (raw_request(&r, req, line, sizeof(line)) != 0) goto out;
    if (strstr(line, "\"error\"")) {
        printf("mf_test: queue.set failed: %s\n", line);
        goto out;
    }
    rc = 0;
out:
    close(r.fd);
    return rc;
}

/* ---- in-process channel: real RpcServer over the duplex ring ---------- */

static PlayerCore *g_core;
static MusicosInprocBridge *g_bridge;
static RpcServer *g_srv;

static int inproc_up(MfTransport *tp) {
    char root[128];
    snprintf(root, sizeof(root), "/tmp/musicos-mf-inproc-%u", (unsigned)getpid());
    mkdir(root, 0700);
    char cfg[160], dat[160];
    snprintf(cfg, sizeof(cfg), "%s/config", root);
    snprintf(dat, sizeof(dat), "%s/data", root);
    mkdir(cfg, 0700);
    mkdir(dat, 0700);
    setenv("HOME", root, 1);
    setenv("XDG_CONFIG_HOME", cfg, 1);
    setenv("XDG_DATA_HOME", dat, 1);
    g_core = calloc(1, sizeof(*g_core));
    if (!g_core) return -1;
    player_core_init(g_core);
    core_settings_register_defaults(g_core);
    g_bridge = musicos_inproc_bridge_open(g_core, &g_srv, tp);
    return g_bridge ? 0 : -1;
}

static int inproc_force_change(void *ctx) {
    (void)ctx;
    g_core->queue.queue_epoch++;
    /* Mirror what core_queue_set() does on the daemon side: a real
     * queue.changed event carrying the new epoch, so both channels exercise
     * the same "event changes the commit point" path. */
    static char buf[2048 + 50000 * 8];
    JsonWriter w;
    json_init(&w, buf, sizeof(buf));
    json_obj_open(&w, NULL);
    core_write_queue(g_core, &w);
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (!doc) return -1;
    rpc_server_emit(g_srv, "queue.changed", doc);
    return 0;
}

static void inproc_pump(void *ctx) {
    (void)ctx;
    musicos_inproc_bridge_pump(g_bridge);
}

/* ---- byte-level fault injection: mf_transport_fd + scripted peer ------ */

typedef struct Peer {
    int fd;
    pthread_t thread;
    pthread_mutex_t wmu;
    volatile int stop;
    volatile int paused;
    bool running;
    bool hold_snapshot;
    bool pending_mode;
    int op_result_hits;
    int snapshot_seq;
    uint32_t event_seq;
    int lib_gen;
    int lib_total;
    int queue_epoch;
    char instance[24];
    int commands_seen;
    int bad_lines;
    int acks_seen;
    char last_ack_event[32];
    unsigned last_ack_id;
    char scope_path[128];
    bool emit_during_page;
    bool emit_libgen_during_page;
    bool drop_before_reply;
    bool multi_artist_mode;
    char recorded_op_id[48];
} Peer;

static int peer_write(Peer *p, const char *buf, size_t len) {
    if (p->fd < 0) return -1;
    pthread_mutex_lock(&p->wmu);
    size_t off = 0;
    while (off < len) {
        ssize_t n = send(p->fd, buf + off, len - off, MSG_NOSIGNAL);
        if (n <= 0) {
            pthread_mutex_unlock(&p->wmu);
            return -1;
        }
        off += (size_t)n;
    }
    pthread_mutex_unlock(&p->wmu);
    return 0;
}

static int peer_build_snapshot(Peer *p, char *out, size_t cap, int seq) {
    return snprintf(
        out, cap,
        "{\"protocol_version\":2,\"device\":\"peer\",\"panel\":{\"width\":480,"
        "\"height\":800},\"shm_tap_path\":\"/dev/shm/peer-tap\","
        "\"shm_scope_path\":\"%s\","
        "\"capabilities\":[\"bt_source\",\"mix\"],"
        "\"playback\":{\"song\":-1,\"title\":\"\",\"artist\":\"\",\"album\":"
        "\"\",\"state\":\"paused\",\"elapsed_ms\":0,\"duration_ms\":0,"
        "\"mode\":\"seq\",\"seeking\":0,\"path\":\"\"},"
        "\"queue\":{\"count\":3,\"pos\":0,\"custom\":0,\"label\":\"peer\","
        "\"epoch\":%d,\"generation\":%d,\"shuffled\":0,"
        "\"order\":[0,1,2]},"
        "\"volume\":{\"value\":33,\"loudness\":0,\"mix_active\":0},"
        "\"library\":{\"tracks\":%d,\"visible\":%d,\"scanning\":0},"
        "\"power\":{\"state\":\"active\",\"backlight\":100},\"seq\":%d,"
        "\"session_generation\":{\"daemon_instance\":\"%s\","
        "\"library_generation\":%d,\"queue_epoch\":%d}}",
        p->scope_path, p->queue_epoch, p->lib_gen, p->lib_total, p->lib_total,
        seq, p->instance, p->lib_gen, p->queue_epoch);
}

static void peer_send(Peer *p, const char *fmt, ...) {
    char buf[8192];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n > 0 && (size_t)n < sizeof(buf)) (void)peer_write(p, buf, (size_t)n);
}

static void peer_send_event(Peer *p, const char *name, uint32_t seq,
                            const char *data_json) {
    peer_send(p,
              "{\"event\":\"%s\",\"seq\":%u,\"session_generation\":{"
              "\"daemon_instance\":\"%s\",\"library_generation\":%d,"
              "\"queue_epoch\":%d},\"data\":%s}\n",
              name, seq, p->instance, p->lib_gen, p->queue_epoch,
              data_json ? data_json : "{}");
}

static void peer_emit(Peer *p, const char *name, const char *data_json) {
    p->event_seq++;
    peer_send_event(p, name, p->event_seq, data_json);
}

static void peer_send_library_page(Peer *p, long id, const char *line) {
    const char *op = strstr(line, "\"offset\":");
    int offset = op ? (int)strtol(op + 9, NULL, 10) : 0;
    const char *lp = strstr(line, "\"limit\":");
    int limit = lp ? (int)strtol(lp + 8, NULL, 10) : 128;
    if (offset < 0) offset = 0;
    if (limit <= 0 || limit > 512) limit = 128;
    int total = p->lib_total;
    if (offset > total) offset = total;
    int n = total - offset;
    if (n > limit) n = limit;
    size_t cap = (size_t)n * 420 + 512;
    char *buf = malloc(cap);
    if (!buf) return;
    int used = snprintf(
        buf, cap,
        "{\"id\":%ld,\"result\":{\"total\":%d,\"visible\":%d,"
        "\"scanning\":0,\"generation\":%d,"
        "\"daemon_instance\":\"%s\",\"offset\":%d,\"rows\":[",
        id, total, total, p->lib_gen, p->instance, offset);
    for (int i = 0; i < n && used > 0 && (size_t)used < cap; i++) {
        int idx = offset + i;
        if (p->multi_artist_mode) {
            used += snprintf(
                buf + used, cap - (size_t)used,
                "%s{\"id\":%d,\"uid\":\"%016x\",\"index\":%d,"
                "\"path\":\"/music/t%05d.flac\",\"cover\":\"\","
                "\"title\":\"Track %05d\",\"album\":\"Album\","
                "\"artist\":\"Display %d\",\"album_artist\":\"AlbumArt\","
                "\"codec\":\"flac\",\"format\":\"FLAC\","
                "\"duration\":180,\"file_size\":5000000000,"
                "\"sample_rate\":44100,\"channels\":2,"
                "\"bit_depth\":16,\"track_no\":%d,\"disc_no\":1,"
                "\"ignored\":0,\"artist_count\":2,"
                "\"artists\":[\"ArtA_%03d\",\"ArtB_%03d\"]}",
                i ? "," : "", idx + 1, (unsigned)idx + 1, idx, idx, idx, idx,
                idx % 99 + 1, idx, idx);
        } else {
            used += snprintf(
                buf + used, cap - (size_t)used,
                "%s{\"id\":%d,\"uid\":\"%016x\",\"index\":%d,"
                "\"path\":\"/music/t%05d.flac\",\"cover\":\"\","
                "\"title\":\"Track %05d\",\"album\":\"Album\","
                "\"artist\":\"Artist\",\"album_artist\":\"Artist\","
                "\"codec\":\"flac\",\"format\":\"FLAC\","
                "\"duration\":180,\"sample_rate\":44100,\"channels\":2,"
                "\"bit_depth\":16,\"track_no\":%d,\"disc_no\":1,"
                "\"ignored\":0,\"artist_count\":1,\"artists\":[\"Artist\"]}",
                i ? "," : "", idx + 1, (unsigned)idx + 1, idx, idx, idx,
                idx % 99 + 1);
        }
    }
    used += snprintf(buf + used, cap - (size_t)used, "]}}\n");
    if (used > 0 && (size_t)used < cap)
        (void)peer_write(p, buf, (size_t)used);
    free(buf);
    if (p->emit_during_page && offset == 0) {
        p->emit_during_page = false;
        peer_send_event(p, "volume.changed", (uint32_t)(p->snapshot_seq + 1),
                        "{\"value\":77,\"loudness\":0}");
        peer_send_event(p, "playback.state", (uint32_t)(p->snapshot_seq + 2),
                        "{\"playback\":{\"song\":0,\"title\":\"Live\","
                        "\"artist\":\"A\",\"album\":\"B\",\"state\":\"playing\","
                        "\"elapsed_ms\":1000,\"duration_ms\":180000,"
                        "\"mode\":\"seq\",\"seeking\":0,\"path\":\"/music/t00000.flac\"}}");
        p->event_seq = (uint32_t)(p->snapshot_seq + 2);
    }
    if (p->emit_libgen_during_page && offset == 0) {
        p->emit_libgen_during_page = false;
        p->lib_gen++;
        p->snapshot_seq += 5;
        peer_send_event(p, "queue.changed", (uint32_t)(p->event_seq + 1),
                        "{\"queue\":{\"count\":1,\"pos\":0,\"custom\":0,"
                        "\"label\":\"newgen\",\"epoch\":99,\"generation\":999,"
                        "\"shuffled\":0,\"order\":[0]}}");
    }
}

static char g_peer_art_path[160];

static void peer_handle_line(Peer *p, char *line) {
    if (line[0] != '{') {
        p->bad_lines++;
        return;
    }
    const char *method_p = strstr(line, "\"method\":\"");
    long id = 0;
    const char *id_p = strstr(line, "\"id\":");
    if (id_p) id = strtol(id_p + 5, NULL, 10);
    char method[64] = "";
    if (method_p) {
        method_p += 10;
        const char *e = strchr(method_p, '"');
        if (e && (size_t)(e - method_p) < sizeof(method)) {
            memcpy(method, method_p, (size_t)(e - method_p));
            method[e - method_p] = 0;
        }
    }
    if (!method[0]) {
        p->bad_lines++;
        return;
    }
    p->commands_seen++;
    if (!strcmp(method, "library.list")) {
        peer_send_library_page(p, id, line);
        return;
    }
    if (!strcmp(method, "route.get")) {
        peer_send(p, "{\"id\":%ld,\"result\":{\"pcm\":\"peer-pcm\","
                     "\"bt_output\":\"\",\"headphone\":0,"
                     "\"external\":1,\"sink_mode\":0,"
                     "\"mix\":{\"local\":100,\"external\":200}}}\n", id);
        return;
    }
    if (!strcmp(method, "storage.get")) {
        peer_send(p, "{\"id\":%ld,\"result\":{\"sd_present\":1,"
                     "\"sd_mounted\":1,\"auto_mount\":1,"
                     "\"adbd_running\":0,\"usb_present\":1,"
                     "\"ums_supported\":1,\"ums_active\":0,"
                     "\"sd\":{\"used\":1234,\"total\":9999}}}\n", id);
        return;
    }
    if (!strcmp(method, "bt.get")) {
        peer_send(p, "{\"id\":%ld,\"result\":{\"state\":\"ready\","
                     "\"powered\":1,\"pairable\":0,\"discoverable\":1,"
                     "\"discovering\":0,\"adapter\":\"AA:BB:CC:DD:EE:FF\","
                     "\"adapter_name\":\"Peer BT\",\"current\":\"\","
                     "\"source_addr\":\"\",\"source_connected\":0,"
                     "\"codec\":\"\",\"sample_rate\":0,\"delay_ms\":0,"
                     "\"volume\":0,\"volume_valid\":0,"
                     "\"devices\":[{\"address\":\"11:22:33:44:55:66\","
                     "\"name\":\"Peer Phone\",\"paired\":1,"
                     "\"connected\":1,\"rssi\":-40}]}}\n", id);
        return;
    }
    if (!strcmp(method, "btsink.get")) {
        peer_send(p, "{\"id\":%ld,\"result\":{\"available\":1,"
                     "\"state\":\"streaming\",\"device\":\"Pixel\","
                     "\"address\":\"11:22:33:44:55:66\",\"codec\":\"AAC\","
                     "\"title\":\"Peer Song\",\"artist\":\"Peer Artist\","
                     "\"album\":\"Peer Album\",\"play_status\":\"playing\","
                     "\"position_ms\":1000,\"duration_ms\":5000,"
                     "\"sample_rate\":44100,\"channels\":2,"
                     "\"buffer_ms\":150,\"delay_ms\":40,\"dropped\":0,"
                     "\"xrun\":0,\"uptime_s\":12,\"data_mb\":3,"
                     "\"level\":55,\"playing\":1,\"error\":\"\","
                     "\"adapter_name\":\"Peer\",\"discoverable\":1,"
                     "\"transport_ready\":1,\"endpoint_ready\":1,"
                     "\"bluealsa_present\":1,\"peer_count\":1,"
                     "\"peers\":[{\"name\":\"Pixel\","
                     "\"address\":\"11:22:33:44:55:66\",\"connected\":1}]}}\n", id);
        return;
    }
    if (!strcmp(method, "usbdac.get")) {
        peer_send(p, "{\"id\":%ld,\"result\":{\"available\":1,"
                     "\"state\":\"ready\",\"host\":\"PeerHost\","
                     "\"usb_speed\":2,\"uptime_s\":5,\"charging\":1,"
                     "\"rate\":48000,\"bits\":24,\"channels\":2,"
                     "\"format\":\"PCM\",\"buffer_ms\":160,"
                     "\"latency_ms\":9,\"level\":10,\"xrun\":0,"
                     "\"data_mb\":1,\"alt\":\"alt1\","
                     "\"endpoint\":\"ep1\",\"host_detail\":\"detail\","
                     "\"error\":\"\"}}\n", id);
        return;
    }
    if (!strcmp(method, "eq.get")) {
        peer_send(p, "{\"id\":%ld,\"result\":{\"available\":1,\"state\":2,"
                     "\"message\":\"EQ applied\",\"has_stock\":true,"
                     "\"applied_comp_db\":2.5,\"view\":1,"
                     "\"family\":0,\"preamp_auto\":1,"
                     "\"preamp_db\":-3.5,\"dirty\":0,\"bands\":["
                     "{\"index\":0,\"type\":\"low_shelf\",\"fc\":60,"
                     "\"q\":0.7,\"gain\":1.5,\"on\":1},"
                     "{\"index\":1,\"type\":\"peak\",\"fc\":230,"
                     "\"q\":1.0,\"gain\":-2.0,\"on\":1},"
                     "{\"index\":2,\"type\":\"peak\",\"fc\":910,"
                     "\"q\":1.0,\"gain\":0.5,\"on\":1},"
                     "{\"index\":3,\"type\":\"peak\",\"fc\":3600,"
                     "\"q\":1.0,\"gain\":2.0,\"on\":1},"
                     "{\"index\":4,\"type\":\"high_shelf\",\"fc\":10000,"
                     "\"q\":0.7,\"gain\":-1.0,\"on\":1}]}}\n", id);
        return;
    }
    if (!strcmp(method, "display.get")) {
        peer_send(p, "{\"id\":%ld,\"result\":{\"hw_accel\":1,"
                     "\"home\":1,\"browser\":0,\"playlist\":1,"
                     "\"settings\":0,\"visualizer\":1}}\n", id);
        return;
    }
    if (!strcmp(method, "settings.schema")) {
        peer_send(p, "{\"id\":%ld,\"result\":{\"settings\":["
                     "{\"group\":\"sound\",\"key\":\"sound.test\","
                     "\"title\":\"Test\",\"type\":\"int\","
                     "\"min\":0,\"max\":10,\"value\":3},"
                     "{\"group\":\"sound\",\"key\":\"sound.mode\","
                     "\"title\":\"Mode\",\"type\":\"enum\","
                     "\"min\":0,\"max\":1,\"value\":1,"
                     "\"values\":[0,1],\"labels\":[\"Off\",\"On\"]}]}}\n", id);
        return;
    }
    if (!strcmp(method, "library.dirs")) {
        peer_send(p, "{\"id\":%ld,\"result\":{\"count\":1,"
                     "\"ignored\":[\"/music/ignored\"]}}\n", id);
        return;
    }
    if (!strcmp(method, "library.playlists")) {
        peer_send(p, "{\"id\":%ld,\"result\":{\"count\":1,"
                     "\"items\":[{\"id\":1,\"path\":\"/music/a.m3u\","
                     "\"name\":\"Mix\",\"track_count\":2}]}}\n", id);
        return;
    }
    if (!strcmp(method, "artwork.resolve")) {
        peer_send(p, "{\"id\":%ld,\"result\":{\"path\":\"%s\","
                     "\"width\":4,\"height\":4,\"stride\":16,"
                     "\"bytes\":64,\"format\":\"argb8888\","
                     "\"cached\":1}}\n", id, g_peer_art_path);
        return;
    }
    if (!strcmp(method, "btsink.scope") || !strcmp(method, "usbdac.scope")) {
        peer_send(p, "{\"id\":%ld,\"result\":{\"rate\":44100,"
                     "\"channels\":2,\"frames\":[0,0,1000,-1000,2000,"
                     "-2000,3000,-3000,4000,-4000,5000,-5000,6000,-6000,"
                     "7000,-7000]}}\n", id);
        return;
    }
    if (!strcmp(method, "session.hello") || !strcmp(method, "state.snapshot")) {
        if (!strcmp(method, "state.snapshot") && p->hold_snapshot) return;
        char snap[4096];
        peer_build_snapshot(p, snap, sizeof(snap), p->snapshot_seq);
        peer_send(p, "{\"id\":%ld,\"result\":%s}\n", id, snap);
        return;
    }
    if (!strcmp(method, "system.op_result")) {
        p->op_result_hits++;
        if (p->recorded_op_id[0] && strstr(line, p->recorded_op_id)) {
            peer_send(p, "{\"id\":%ld,\"result\":{\"state\":\"ok\","
                         "\"result\":{\"ok\":true}}}\n", id);
            return;
        }
        if (p->op_result_hits == 1)
            peer_send(p, "{\"id\":%ld,\"result\":{\"state\":\"pending\"}}\n", id);
        else
            peer_send(p, "{\"id\":%ld,\"result\":{\"state\":\"ok\","
                         "\"result\":{\"ok\":true}}}\n", id);
        return;
    }
    if (!strcmp(method, "frontend.ack")) {
        const char *evp = strstr(line, "\"event\":\"");
        if (evp) {
            evp += 9;
            const char *e = strchr(evp, '"');
            if (e && (size_t)(e - evp) < sizeof(p->last_ack_event)) {
                memcpy(p->last_ack_event, evp, (size_t)(e - evp));
                p->last_ack_event[e - evp] = 0;
            }
        }
        /* The connection envelope id is the first "id"; the transition id is
         * the one inside params, after the event name. */
        const char *ip = evp ? strstr(evp, "\"id\":") : NULL;
        p->last_ack_id = ip ? (unsigned)strtoul(ip + 5, NULL, 10) : 0;
        p->acks_seen++;
        peer_send(p, "{\"id\":%ld,\"result\":{\"ok\":true,\"matched\":true}}\n",
                  id);
        if (!strcmp(p->last_ack_event, "power.screen_off") ||
            !strcmp(p->last_ack_event, "power.screen_on")) {
            char data[160];
            snprintf(data, sizeof(data),
                     "{\"event\":\"%s\",\"ack_id\":%u,\"acked\":1}",
                     p->last_ack_event, p->last_ack_id);
            peer_emit(p, "power.screen_applied", data);
        }
        return;
    }
    if (p->drop_before_reply) {
        const char *op_p = strstr(line, "\"op_id\":\"");
        if (op_p) {
            op_p += 9;
            const char *e = strchr(op_p, '"');
            if (e && (size_t)(e - op_p) < sizeof(p->recorded_op_id)) {
                memcpy(p->recorded_op_id, op_p, (size_t)(e - op_p));
                p->recorded_op_id[e - op_p] = 0;
            }
        }
        p->drop_before_reply = false;
        shutdown(p->fd, SHUT_RDWR);
        p->stop = 1;
        return;
    }
    if (p->pending_mode) {
        const char *op_p = strstr(line, "\"op_id\":\"");
        char op[48] = "";
        if (op_p) {
            op_p += 9;
            const char *e = strchr(op_p, '"');
            if (e && (size_t)(e - op_p) < sizeof(op)) {
                memcpy(op, op_p, (size_t)(e - op_p));
                op[e - op_p] = 0;
            }
        }
        peer_send(p, "{\"id\":%ld,\"result\":{\"pending\":true,\"op_id\":\"%s\"}}\n",
                  id, op);
        return;
    }
    peer_send(p, "{\"id\":%ld,\"result\":{\"ok\":true}}\n", id);
}

static void *peer_main(void *arg) {
    Peer *p = arg;
    char buf[16384];
    size_t len = 0;
    while (!p->stop) {
        if (p->paused) {
            sleep_ms(2);
            continue;
        }
        struct pollfd pf;
        pf.fd = p->fd;
        pf.events = POLLIN;
        pf.revents = 0;
        if (poll(&pf, 1, 10) <= 0) continue;
        ssize_t n = recv(p->fd, buf + len, sizeof(buf) - len - 1, 0);
        if (n <= 0) break;
        len += (size_t)n;
        buf[len] = 0;
        size_t start = 0;
        for (;;) {
            char *nl = memchr(buf + start, '\n', len - start);
            if (!nl) break;
            *nl = 0;
            peer_handle_line(p, buf + start);
            start = (size_t)(nl - buf) + 1;
        }
        if (start > 0) {
            memmove(buf, buf + start, len - start);
            len -= start;
        }
        if (len + 1 >= sizeof(buf)) len = 0;   /* oversized junk: drop */
    }
    return NULL;
}

static int peer_start(Peer *p) {
    p->stop = 0;
    if (pthread_create(&p->thread, NULL, peer_main, p) != 0) return -1;
    p->running = true;
    return 0;
}

static void peer_stop(Peer *p) {
    if (!p) return;
    if (p->running) {
        p->stop = 1;
        pthread_join(p->thread, NULL);
        p->running = false;
    }
    if (p->fd >= 0) {
        close(p->fd);
        p->fd = -1;
    }
}

/* Counting wrapper around mf_transport_fd: proves the SDK resumes short
 * writes instead of dropping the frame, and lets the test replace the peer
 * connection on recovery. */
typedef struct CountingTp {
    MfTransport inner;
    Peer *peer;
    int writes;
    int partial;
    int eagain;
    int reopen_calls;
    size_t max_chunk;   /* > 0: deliberately accept at most this many bytes */
} CountingTp;

static int ct_write(void *ctx, const char *buf, size_t len) {
    CountingTp *ct = ctx;
    /* A real AF_UNIX send() is all-or-EAGAIN; capping the accepted chunk is
     * how the test reproduces a transport that resumes a half-written frame
     * (the SDK contract explicitly allows it). */
    size_t want = len;
    if (ct->max_chunk > 0 && len > ct->max_chunk) len = ct->max_chunk;
    int n = ct->inner.write(ct->inner.ctx, buf, len);
    if (n >= 0) {
        ct->writes++;
        if ((size_t)n < want) ct->partial++;
    } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
        ct->eagain++;
    }
    return n;
}

static int ct_read(void *ctx, char *buf, size_t cap) {
    CountingTp *ct = ctx;
    return ct->inner.read(ct->inner.ctx, buf, cap);
}

static int ct_poll_fd(void *ctx) {
    CountingTp *ct = ctx;
    return ct->inner.poll_fd(ct->inner.ctx);
}

static void ct_close(void *ctx) {
    CountingTp *ct = ctx;
    ct->inner.close(ct->inner.ctx);
}

static int open_peer_pair(int sv[2], Peer *peer, const char *instance,
                          int lib_gen, int queue_epoch, int snapshot_seq) {
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) return -1;
    int small = 2048;
    (void)setsockopt(sv[0], SOL_SOCKET, SO_SNDBUF, &small, sizeof(small));
    int flags = fcntl(sv[0], F_GETFL, 0);
    if (flags >= 0) (void)fcntl(sv[0], F_SETFL, flags | O_NONBLOCK);
    memset(peer, 0, sizeof(*peer));
    pthread_mutex_init(&peer->wmu, NULL);
    peer->fd = sv[1];
    peer->snapshot_seq = snapshot_seq;
    peer->event_seq = (uint32_t)snapshot_seq;
    peer->lib_gen = lib_gen;
    peer->lib_total = 10;
    peer->queue_epoch = queue_epoch;
    snprintf(peer->instance, sizeof(peer->instance), "%s", instance);
    return peer_start(peer);
}

static int ct_reopen(void *ctx) {
    CountingTp *ct = ctx;
    ct->reopen_calls++;
    peer_stop(ct->peer);
    ct->inner.close(ct->inner.ctx);
    int sv[2];
    /* A fresh daemon lifetime: different instance and generation. */
    if (open_peer_pair(sv, ct->peer, "fedcba9876543210", 8, 6, 30) != 0)
        return -1;
    ct->inner = mf_transport_fd(sv[0], true);
    return 0;
}

static uint64_t g_clock_offset_ms;

static uint64_t fake_now(void *ctx) {
    (void)ctx;
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return g_clock_offset_ms;
    return g_clock_offset_ms + (uint64_t)ts.tv_sec * 1000u +
           (uint64_t)ts.tv_nsec / 1000000u;
}

static Peer g_peer;
static CountingTp g_ct;

static int wait_peer_acks(MfClient *mf, int want, int timeout_ms) {
    for (int i = 0; i < timeout_ms / 5 + 1; i++) {
        if (g_peer.acks_seen >= want) return 0;
        (void)mf_tick(mf);
        sleep_ms(5);
    }
    return g_peer.acks_seen >= want ? 0 : -1;
}

static void make_art_file(void) {
    snprintf(g_peer_art_path, sizeof(g_peer_art_path), "/tmp/mf-peer-art-%u",
             (unsigned)getpid());
    int fd = open(g_peer_art_path, O_CREAT | O_TRUNC | O_WRONLY, 0600);
    if (fd < 0) return;
    uint8_t px[4 * 4 * 4];
    for (size_t i = 0; i < sizeof(px); i++) px[i] = (uint8_t)(i & 0xff);
    (void)write(fd, px, sizeof(px));
    close(fd);
}

static void fault_suite(void) {
    printf("mf_test: fault injection channel socketpair\n");
    make_art_file();
    int sv[2];
    CHECK(open_peer_pair(sv, &g_peer, "0123456789abcdef", 7, 5, 10) == 0);
    memset(&g_ct, 0, sizeof(g_ct));
    g_ct.peer = &g_peer;
    g_ct.inner = mf_transport_fd(sv[0], true);
    MfTransport tp;
    memset(&tp, 0, sizeof(tp));
    tp.ctx = &g_ct;
    tp.write = ct_write;
    tp.read = ct_read;
    tp.poll_fd = ct_poll_fd;
    tp.reopen = ct_reopen;
    tp.close = ct_close;

    MfConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.client_name = "mf-test-fault";
    cfg.role = MF_ROLE_PRIMARY;
    cfg.transport = tp;
    cfg.on_event = on_event;
    cfg.auto_reconnect = true;
    cfg.now_ms = fake_now;
    MfErrorInfo err;
    ev_reset();
    MfClient *mf = mf_open(&cfg, &err);
    CHECK(mf != NULL);
    if (!mf) return;

    const MfHelloInfo *hi = mf_hello_info(mf);
    CHECK(hi && hi->protocol_version == 2);
    CHECK(mf_sync_state(mf) == MF_SYNC_ONLINE);
    CHECK(mf_view(mf)->volume.value == 33);
    CHECK(mf_view(mf)->queue.count == 3);
    CHECK(!strcmp(mf_commit_point(mf).daemon_instance, "0123456789abcdef"));

    /* 0. Phase 1b: the replica, metadata and every peripheral/domain view
     * were loaded before mf_open() returned. */
    CHECK(mf_lib_page_count(mf) == 10);
    MfTrackInfo ti;
    memset(&ti, 0, sizeof(ti));
    CHECK(mf_lib_track_at(mf, 9, &ti));
    CHECK(!strcmp(ti.uid, "000000000000000a"));
    CHECK(ti.duration_ms == 180000);
    CHECK(mf_lib_generation(mf) == 7);
    CHECK(mf_lib_artist_count(mf) == 1);
    MfArtistInfo ai;
    CHECK(mf_lib_artist_at(mf, 0, &ai));
    CHECK(!strcmp(ai.name, "Artist") && ai.track_count == 10);
    CHECK(mf_lib_playlist_count(mf) == 1);
    MfPlaylistInfo pl;
    CHECK(mf_lib_playlist_at(mf, 0, &pl));
    CHECK(!strcmp(pl.name, "Mix") && pl.track_count == 2);
    CHECK(mf_lib_ignored_dir_count(mf) == 1);
    char ign[512];
    CHECK(mf_lib_ignored_dir_at(mf, 0, ign, sizeof(ign)));
    CHECK(!strcmp(ign, "/music/ignored"));
    CHECK(mf_lib_dir_ignored(mf, "/music/ignored/sub"));
    CHECK(!mf_lib_dir_ignored(mf, "/music/other"));
    MfQueueRow qr;
    CHECK(mf_queue_row_count(mf) == 3);
    CHECK(mf_queue_row_at(mf, 1, &qr) && qr.row == 1);
    MfTrackRef qref;
    CHECK(mf_queue_make_ref(mf, 1, &qref) && qref.queue_row == 1);

    const MfView *v = mf_view(mf);
    CHECK(v->route.present && !strcmp(v->route.pcm, "peer-pcm"));
    CHECK(v->route.external && v->route.mix_local == 100 &&
          v->route.mix_external == 200);
    CHECK(v->storage.present && v->storage.sd_mounted &&
          v->storage.used_bytes == 1234 && v->storage.total_bytes == 9999);
    CHECK(v->bt.present && v->bt.powered && v->bt.device_count == 1);
    CHECK(!strcmp(v->bt.devices[0].name, "Peer Phone"));
    CHECK(v->btsink.present && v->btsink.playing &&
          v->btsink.peer_count == 1);
    CHECK(v->usbdac.present && v->usbdac.rate == 48000 && v->usbdac.bits == 24);
    CHECK(v->eq.present && v->eq.available && v->eq.band_count == 5);
    CHECK(v->eq.state == 2 && v->eq.has_stock && v->eq.view == 1);
    CHECK(v->eq.applied_comp_db > 2.4 && v->eq.applied_comp_db < 2.6);
    CHECK(!strcmp(v->eq.message, "EQ applied"));
    CHECK(v->eq.bands[4].type == MF_EQ_TYPE_HIGH_SHELF);
    CHECK(v->display.present && v->display.config.home == 1 &&
          v->display.config.visualizer == 1);
    const MfSettingsSchema *schema = mf_settings_schema(mf);
    CHECK(schema && schema->present && schema->count == 2);
    CHECK(!strcmp(schema->items[0].key, "sound.test"));
    CHECK(schema->items[1].type == MF_SETTING_ENUM);
    CHECK(schema->items[1].value_count == 2);

    /* 1. Half-frame inbound: a partial JSON line must not be applied. */
    const char *ev1 =
        "{\"event\":\"volume.changed\",\"seq\":11,\"session_generation\":{"
        "\"daemon_instance\":\"0123456789abcdef\",\"library_generation\":7,"
        "\"queue_epoch\":5},\"data\":{\"value\":44,\"loudness\":0}}\n";
    size_t half = strlen(ev1) / 2;
    CHECK(peer_write(&g_peer, ev1, half) == 0);
    (void)mf_tick(mf);
    CHECK(mf_view(mf)->volume.value == 33);   /* frame not complete yet */
    CHECK(peer_write(&g_peer, ev1 + half, strlen(ev1) - half) == 0);
    pump_once(mf, NULL, NULL);
    CHECK(mf_view(mf)->volume.value == 44);
    CHECK(g_ev.volume_events == 1);
    g_peer.event_seq = 11;

    /* 2. Bounded send queue + half-frame outbound short writes + EAGAIN.
     * The peer stops reading, the SDK-side socket is non-blocking with a
     * 2 KiB send buffer, so 64 commands can only leave in pieces. */
    g_peer.paused = 1;
    g_ct.max_chunk = 37;
    sleep_ms(40);
    MfOpId step_ops[MF_SEND_QUEUE_DEPTH];
    int queued = 0;
    memset(step_ops, 0, sizeof(step_ops));
    for (int i = 0; i < MF_SEND_QUEUE_DEPTH; i++) {
        MfOpId op = 0;
        if (mf_cmd_step_volume(mf, 1, &op) != MF_OK || op == 0) break;
        step_ops[queued++] = op;
    }
    CHECK(queued == MF_SEND_QUEUE_DEPTH);
    MfOpId extra = 0;
    CHECK(mf_cmd_step_volume(mf, 1, &extra) == MF_ERR_BUSY);
    CHECK(extra == 0);
    for (int i = 0; i < 20; i++) (void)mf_tick(mf);
    CHECK(g_ct.partial > 0);
    CHECK(g_ct.eagain > 0);
    g_ct.max_chunk = 0;
    g_peer.paused = 0;
    int applied = 0;
    for (int i = 0; i < 800; i++) {
        (void)mf_tick(mf);
        applied = 0;
        for (int k = 0; k < queued; k++)
            if (mf_op_state(mf, step_ops[k]) == MF_OP_APPLIED) applied++;
        if (applied == queued) break;
        sleep_ms(5);
    }
    CHECK(applied == queued);
    CHECK(g_peer.bad_lines == 0);
    CHECK(g_peer.commands_seen >= queued);

    /* 3. Sequence gap -> shadow resync.  The peer holds the snapshot so the
     * old view stays readable and resync state is observable. */
    g_peer.hold_snapshot = true;
    g_peer.snapshot_seq = 20;
    uint32_t gap_seq = g_peer.event_seq + 2;
    peer_send_event(&g_peer, "volume.changed", gap_seq,
                    "{\"value\":55,\"loudness\":0}");
    (void)mf_tick(mf);
    CHECK(mf_sync_state(mf) == MF_SYNC_RESYNCING);
    CHECK(mf_view(mf)->volume.value == 44);   /* old view retained */
    for (int i = 0; i < 20; i++) (void)mf_tick(mf);
    g_peer.hold_snapshot = false;
    int online = 0;
    for (int i = 0; i < 400; i++) {
        (void)mf_tick(mf);
        if (mf_sync_state(mf) == MF_SYNC_ONLINE) {
            online = 1;
            break;
        }
        sleep_ms(5);
    }
    CHECK(online);
    CHECK(mf_view(mf)->seq >= 20);
    CHECK(mf_view(mf)->volume.value == 33);
    g_peer.event_seq = 20;   /* resync committed the snapshot watermark */

    /* 4. Heartbeat timeout (12 s) -> offline, then reconnect + re-handshake
     * with a fresh daemon instance. */
    g_clock_offset_ms += MF_HEARTBEAT_TIMEOUT_MS + 1000;
    (void)mf_tick(mf);
    CHECK(mf_sync_state(mf) == MF_SYNC_OFFLINE);
    CHECK(g_ev.connection_down > 0);
    g_clock_offset_ms += MF_RECONNECT_DELAY_MS + 100;
    int recovered = 0;
    for (int i = 0; i < 600; i++) {
        (void)mf_tick(mf);
        if (mf_sync_state(mf) == MF_SYNC_ONLINE) {
            recovered = 1;
            break;
        }
        sleep_ms(5);
    }
    CHECK(recovered);
    CHECK(g_ct.reopen_calls == 1);
    CHECK(!strcmp(mf_commit_point(mf).daemon_instance, "fedcba9876543210"));
    CHECK(mf_view(mf)->queue.epoch == 6);

    /* 5. Pending reply -> system.op_result polling -> terminal applied. */
    g_peer.pending_mode = true;
    MfOpId pop = 0;
    CHECK(mf_cmd_play(mf, &pop) == MF_OK && pop != 0);
    for (int i = 0; i < 100; i++) {
        (void)mf_tick(mf);
        if (mf_op_state(mf, pop) != MF_OP_PENDING) break;
        g_clock_offset_ms += MF_OP_POLL_INTERVAL_MS + 20;
        sleep_ms(5);
    }
    CHECK(g_peer.op_result_hits >= 1);
    CHECK(mf_op_state(mf, pop) == MF_OP_APPLIED);
    CHECK(g_ev.op_result_events > 0);
    g_peer.pending_mode = false;

    /* 5c. Phase 1b domain commands: every command is stamped with the current
     * commit point and reaches the daemon; the fake peer answers ok. */
    MfOpId dop = 0;
    CHECK(mf_cmd_storage_set_auto_mount(mf, true, &dop) == MF_OK);
    CHECK(wait_op(mf, dop, 2000, NULL, NULL) == MF_OP_APPLIED);
    CHECK(mf_cmd_bt_power(mf, true, &dop) == MF_OK);
    CHECK(wait_op(mf, dop, 2000, NULL, NULL) == MF_OP_APPLIED);
    CHECK(mf_cmd_bt_scan(mf, 5, &dop) == MF_OK);
    CHECK(wait_op(mf, dop, 2000, NULL, NULL) == MF_OP_APPLIED);
    CHECK(mf_cmd_bt_pair(mf, "11:22:33:44:55:66", &dop) == MF_OK);
    CHECK(wait_op(mf, dop, 2000, NULL, NULL) == MF_OP_APPLIED);
    CHECK(mf_cmd_btsink_set(mf, true, &dop) == MF_OK);
    CHECK(wait_op(mf, dop, 2000, NULL, NULL) == MF_OP_APPLIED);
    CHECK(mf_cmd_usbdac_set_buffer(mf, 120, &dop) == MF_OK);
    CHECK(wait_op(mf, dop, 2000, NULL, NULL) == MF_OP_APPLIED);
    CHECK(mf_cmd_route_set_mix(mf, 1, 7000, &dop) == MF_OK);
    CHECK(wait_op(mf, dop, 2000, NULL, NULL) == MF_OP_APPLIED);
    CHECK(mf_cmd_audio_set_mix_format(mf, 24, 48000, &dop) == MF_OK);
    CHECK(wait_op(mf, dop, 2000, NULL, NULL) == MF_OP_APPLIED);
    MfDisplayConfig disp;
    memset(&disp, 0, sizeof(disp));
    disp.hw_accel = 1;
    disp.home = 0;
    CHECK(mf_cmd_display_set(mf, &disp, &dop) == MF_OK);
    CHECK(wait_op(mf, dop, 2000, NULL, NULL) == MF_OP_APPLIED);
    CHECK(mf_cmd_settings_set(mf, "sound.test", 7, &dop) == MF_OK);
    CHECK(wait_op(mf, dop, 2000, NULL, NULL) == MF_OP_APPLIED);
    CHECK(mf_settings_refresh(mf) == MF_OK);
    MfEqBand band;
    memset(&band, 0, sizeof(band));
    band.index = 1;
    band.type = MF_EQ_TYPE_PEAK;
    band.fc = 230.0;
    band.q = 1.0;
    band.gain_db = -2.0;
    band.on = true;
    CHECK(mf_cmd_eq_set_band(mf, &band, &dop) == MF_OK);
    CHECK(wait_op(mf, dop, 2000, NULL, NULL) == MF_OP_APPLIED);
    CHECK(mf_cmd_eq_set_preamp(mf, false, -4.5, &dop) == MF_OK);
    CHECK(wait_op(mf, dop, 2000, NULL, NULL) == MF_OP_APPLIED);
    CHECK(mf_cmd_eq_apply(mf, &dop) == MF_OK);
    CHECK(wait_op(mf, dop, 2000, NULL, NULL) == MF_OP_APPLIED);
    CHECK(mf_cmd_eq_restore(mf, &dop) == MF_OK);
    CHECK(wait_op(mf, dop, 2000, NULL, NULL) == MF_OP_APPLIED);

    MfQueueItem items[2];
    CHECK(mf_lib_make_queue_item(mf, 0, &items[0]));
    CHECK(mf_lib_make_queue_item(mf, 1, &items[1]));
    MfCommitPoint cpq = mf_commit_point(mf);
    CHECK(mf_cmd_queue_set(mf, &cpq, items, 2, 1, "phase1b", &dop) == MF_OK);
    CHECK(wait_op(mf, dop, 2000, NULL, NULL) == MF_OP_APPLIED);
    CHECK(mf_queue_make_ref(mf, 1, &qref));
    CHECK(mf_cmd_play_track(mf, &qref, &dop) == MF_OK);
    CHECK(wait_op(mf, dop, 2000, NULL, NULL) == MF_OP_APPLIED);

    /* 5d. Artwork: a cache hit becomes MF_EV_ARTWORK_READY with the file path. */
    g_ev.artwork_events = 0;
    g_ev.artwork_ready = false;
    CHECK(mf_artwork_resolve(mf, "/music/t00000.flac", 32, false) == MF_OK);
    int got_art = 0;
    for (int i = 0; i < 400; i++) {
        (void)mf_tick(mf);
        if (g_ev.artwork_events > 0) {
            got_art = 1;
            break;
        }
        sleep_ms(5);
    }
    CHECK(got_art && g_ev.artwork_ready);
    CHECK(!strcmp(g_ev.artwork_path, g_peer_art_path));
    CHECK(!strcmp(g_ev.artwork_source, "/music/t00000.flac"));

    /* 5d2. The daemon's artwork.ready push names the source path; the SDK
     * resolves it again so the event carries the readable cache file. */
    g_ev.artwork_events = 0;
    g_ev.artwork_ready = false;
    peer_emit(&g_peer, "artwork.ready",
              "{\"path\":\"/music/t00001.flac\",\"side\":32}");
    for (int i = 0; i < 400; i++) {
        (void)mf_tick(mf);
        if (g_ev.artwork_events > 0) break;
        sleep_ms(5);
    }
    CHECK(g_ev.artwork_events > 0 && g_ev.artwork_ready);
    CHECK(!strcmp(g_ev.artwork_path, g_peer_art_path));
    CHECK(!strcmp(g_ev.artwork_source, "/music/t00001.flac"));

    /* 5e. Scope: the JSON wrapper is buffered by mf_tick and read without
     * blocking the caller. */
    int16_t scope[16];
    int scope_frames = 0;
    for (int i = 0; i < 400; i++) {
        scope_frames = mf_scope_read_stereo(mf, MF_SCOPE_BT_SINK, scope, 8);
        if (scope_frames > 0) break;
        (void)mf_tick(mf);
        sleep_ms(5);
    }
    CHECK(scope_frames == 8);
    CHECK(scope[0] == 0 && scope[2] == 1000 && scope[3] == -1000);

    /* 6. Screen and suspend ACK wire contracts. */
    ev_reset();
    peer_emit(&g_peer, "power.screen_off",
              "{\"reason\":\"policy\",\"ack_id\":7}");
    (void)mf_tick(mf);
    CHECK(g_ev.screen_seen == 1 && g_ev.screen_on == false);
    CHECK(g_ev.screen_ack_id == 7);
    CHECK(mf_ack_screen(mf, g_ev.screen_name, g_ev.screen_ack_id) == MF_OK);
    CHECK(wait_peer_acks(mf, 1, 2000) == 0);
    CHECK(wait_screen_applied(mf, 2000, NULL, NULL) == 0);
    CHECK(g_peer.acks_seen == 1);
    CHECK(!strcmp(g_peer.last_ack_event, "power.screen_off"));
    CHECK(g_peer.last_ack_id == 7);
    CHECK(g_ev.screen_applied == 1);
    CHECK(g_ev.screen_applied_acked);

    peer_emit(&g_peer, "power.suspend_resume", "{\"ack_id\":9}");
    (void)mf_tick(mf);
    CHECK(g_ev.suspend_seen == 1 && g_ev.suspend_ack_id == 9);
    CHECK(mf_ack_suspend_resume(mf, 9) == MF_OK);
    CHECK(wait_peer_acks(mf, 2, 2000) == 0);
    CHECK(g_peer.acks_seen == 2);
    CHECK(!strcmp(g_peer.last_ack_event, "power.suspend_resume"));
    CHECK(g_peer.last_ack_id == 9);

    /* 7. Peer disconnect -> offline, no invented state. */
    peer_stop(&g_peer);
    (void)mf_tick(mf);
    CHECK(mf_sync_state(mf) == MF_SYNC_OFFLINE);
    mf_close(mf);
}

/* ADR-0100 Phase 1b leak/scale gate: 50000 tracks, 30 shadow resyncs.  Run
 * alone under ASan/LSan (`make mf-leak-test`) so the SDK's allocator is the
 * only thing the leak checker sees. */
static void replica_stress_test(void) {
    printf("mf_test: replica stress 50000 tracks x 30 resyncs\n");
    int sv[2];
    static Peer peer;
    CHECK(open_peer_pair(sv, &peer, "0123456789abcdef", 1, 1, 1) == 0);
    peer.lib_total = 50000;
    peer.lib_gen = 1;
    peer.snapshot_seq = 1;
    peer.event_seq = 1;
    MfTransport tp = mf_transport_fd(sv[0], true);
    MfConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.client_name = "mf-test-replica";
    cfg.role = MF_ROLE_OBSERVER;
    cfg.transport = tp;
    cfg.on_event = on_event;
    cfg.auto_reconnect = false;
    MfErrorInfo err;
    ev_reset();
    MfClient *mf = mf_open(&cfg, &err);
    CHECK(mf != NULL);
    if (!mf) {
        peer_stop(&peer);
        return;
    }
    CHECK(mf_lib_page_count(mf) == 50000);
    CHECK(mf_lib_track_count(mf) == 50000);
    MfTrackInfo ti;
    CHECK(mf_lib_track_at(mf, 0, &ti));
    CHECK(mf_lib_track_at(mf, 49999, &ti));
    CHECK(!strcmp(ti.uid, "000000000000c350"));
    CHECK(mf_lib_ignored_dir_count(mf) == 1);
    CHECK(mf_lib_artist_count(mf) == 1);

    for (int round = 0; round < 30; round++) {
        uint32_t old = peer.event_seq;
        peer.lib_gen = 7 + round;
        peer.snapshot_seq = old + 2;
        peer_send_event(&peer, "volume.changed", old + 2,
                        "{\"value\":50,\"loudness\":0}");
        (void)mf_tick(mf);
        int online = 0;
        for (int i = 0; i < 6000; i++) {
            (void)mf_tick(mf);
            if (mf_sync_state(mf) == MF_SYNC_ONLINE) {
                online = 1;
                break;
            }
            sleep_ms(1);
        }
        CHECK(online);
        CHECK(mf_lib_page_count(mf) == 50000);
        CHECK(mf_lib_generation(mf) == (uint32_t)peer.lib_gen);
        CHECK(mf_lib_track_at(mf, 49999, &ti));
        CHECK(mf_lib_artist_count(mf) == 1);
        peer.event_seq = peer.snapshot_seq;
    }
    mf_close(mf);
    peer_stop(&peer);
}

/* Local PCM tap: map the same SHM object the daemon publishes and read the
 * newest window without touching a socket. */
static void tap_io_test(void) {
    char name[80];
    snprintf(name, sizeof(name), "/mf-test-tap-%u", (unsigned)getpid());
    TapShm *pub = tap_shm_create(name);
    CHECK(pub != NULL);
    if (!pub) return;
    int16_t pcm[16];
    for (int i = 0; i < 8; i++) {
        pcm[i * 2 + 0] = (int16_t)(i * 100 + 1);
        pcm[i * 2 + 1] = (int16_t)(-(i * 100 + 1));
    }
    tap_shm_publish(pub, pcm, 8, 48000, 1);
    char path[128];
    snprintf(path, sizeof(path), "/dev/shm%s", name);
    MfTapReader *r = mf_tap_open(path);
    CHECK(r != NULL);
    if (r) {
        int16_t out[16];
        memset(out, 0, sizeof(out));
        CHECK(mf_tap_read_stereo(r, out, 8) == 8);
        CHECK(out[0] == 1 && out[1] == -1);
        CHECK(out[14] == 701 && out[15] == -701);
        mf_tap_close(r);
    }
    tap_shm_destroy(pub);
    tap_shm_unlink(name);
}

/* The one Phase 1a data-plane helper that is already implemented: the
 * stateless cover-cache reader.  It must work with no client and no socket. */
static void artwork_io_test(void) {
    char path[] = "/tmp/mf-artwork-XXXXXX";
    int fd = mkstemp(path);
    CHECK(fd >= 0);
    if (fd < 0) return;
    uint8_t px[4 * 4 * 4];
    for (size_t i = 0; i < sizeof(px); i++) px[i] = (uint8_t)i;
    CHECK(write(fd, px, sizeof(px)) == (ssize_t)sizeof(px));
    close(fd);
    uint8_t out[4 * 4 * 4];
    int w = 0, h = 0;
    CHECK(mf_artwork_read_file_bgra(path, out, sizeof(out), &w, &h) == MF_OK);
    CHECK(w == 4 && h == 4);
    CHECK(memcmp(px, out, sizeof(px)) == 0);
    CHECK(mf_artwork_read_file_bgra(path, out, 8, &w, &h) == MF_ERR_NOMEM);
    unlink(path);
    CHECK(mf_artwork_read_file_bgra(path, out, sizeof(out), &w, &h) ==
          MF_ERR_NOT_FOUND);
}

/* Explicit reconnect must bypass the auto_reconnect policy: the user asked
 * for it, the old connection is already retired. */
static void explicit_reconnect_test(void) {
    printf("mf_test: explicit reconnect (auto_reconnect=false)\n");
    static Peer peer;
    static CountingTp ct;
    memset(&ct, 0, sizeof(ct));
    ct.peer = &peer;
    int sv[2];
    CHECK(open_peer_pair(sv, &peer, "0123456789abcdef", 7, 5, 10) == 0);
    ct.inner = mf_transport_fd(sv[0], true);
    MfTransport tp;
    memset(&tp, 0, sizeof(tp));
    tp.ctx = &ct;
    tp.write = ct_write;
    tp.read = ct_read;
    tp.poll_fd = ct_poll_fd;
    tp.reopen = ct_reopen;
    tp.close = ct_close;

    MfConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.client_name = "mf-test-explicit";
    cfg.role = MF_ROLE_PRIMARY;
    cfg.transport = tp;
    cfg.on_event = on_event;
    cfg.auto_reconnect = false;
    cfg.now_ms = fake_now;
    MfErrorInfo err;
    ev_reset();
    MfClient *mf = mf_open(&cfg, &err);
    CHECK(mf != NULL);
    if (!mf) {
        peer_stop(&peer);
        return;
    }
    peer_stop(&peer);
    (void)mf_tick(mf);
    CHECK(mf_sync_state(mf) == MF_SYNC_OFFLINE);
    for (int i = 0; i < 20; i++) {
        (void)mf_tick(mf);
        sleep_ms(5);
    }
    CHECK(mf_sync_state(mf) == MF_SYNC_OFFLINE);   /* policy is off */
    CHECK(mf_reconnect(mf) == MF_OK);
    int online = 0;
    for (int i = 0; i < 800; i++) {
        (void)mf_tick(mf);
        if (mf_sync_state(mf) == MF_SYNC_ONLINE) {
            online = 1;
            break;
        }
        sleep_ms(5);
    }
    CHECK(online);
    CHECK(!strcmp(mf_commit_point(mf).daemon_instance, "fedcba9876543210"));
    mf_close(mf);
    peer_stop(&peer);
}

/* ---- GPT review regression tests (P1-1, P1-2, P2-1, P2-2, Sec 6) ------- */

typedef struct SameInstTp {
    MfTransport inner;
    Peer *peer;
    const char *next_instance;
    const char *next_scope_path;
    char saved_op_id[48];
    int reopen_calls;
} SameInstTp;

static int si_write(void *ctx, const char *buf, size_t len) {
    SameInstTp *t = ctx;
    return t->inner.write(t->inner.ctx, buf, len);
}
static int si_read(void *ctx, char *buf, size_t cap) {
    SameInstTp *t = ctx;
    return t->inner.read(t->inner.ctx, buf, cap);
}
static int si_poll_fd(void *ctx) {
    SameInstTp *t = ctx;
    return t->inner.poll_fd(t->inner.ctx);
}
static void si_close(void *ctx) {
    SameInstTp *t = ctx;
    t->inner.close(t->inner.ctx);
}
static int si_reopen(void *ctx) {
    SameInstTp *t = ctx;
    t->reopen_calls++;
    char op_keep[48] = "";
    snprintf(op_keep, sizeof(op_keep), "%s", t->peer->recorded_op_id);
    if (!op_keep[0] && t->saved_op_id[0])
        snprintf(op_keep, sizeof(op_keep), "%s", t->saved_op_id);
    peer_stop(t->peer);
    t->inner.close(t->inner.ctx);
    int sv[2];
    if (open_peer_pair(sv, t->peer, t->next_instance, 7, 5, 10) != 0) return -1;
    snprintf(t->peer->recorded_op_id, sizeof(t->peer->recorded_op_id), "%s",
             op_keep);
    if (t->next_scope_path)
        snprintf(t->peer->scope_path, sizeof(t->peer->scope_path), "%s",
                 t->next_scope_path);
    t->inner = mf_transport_fd(sv[0], true);
    return 0;
}

typedef struct FloodTp {
    MfTransport inner;
    bool flooding;
    uint32_t seq;
    size_t bytes_fed;
    int reads_in_flood;
} FloodTp;

static int fl_write(void *ctx, const char *buf, size_t len) {
    FloodTp *f = ctx;
    return f->inner.write(f->inner.ctx, buf, len);
}
static int fl_read(void *ctx, char *buf, size_t cap) {
    FloodTp *f = ctx;
    if (!f->flooding) return f->inner.read(f->inner.ctx, buf, cap);
    /* Synthesize an unbounded stream of valid heartbeat events without ever
     * returning EAGAIN: mf_tick() must yield once the per-drain byte budget is
     * reached instead of spinning forever. */
    char ev[256];
    int n = snprintf(
        ev, sizeof(ev),
        "{\"event\":\"state.heartbeat\",\"seq\":%u,\"session_generation\":{"
        "\"daemon_instance\":\"6666555544443333\",\"library_generation\":1,"
        "\"queue_epoch\":1},\"data\":{}}\n",
        ++f->seq);
    if (n <= 0 || (size_t)n > cap) {
        errno = EAGAIN;
        return -1;
    }
    memcpy(buf, ev, (size_t)n);
    f->bytes_fed += (size_t)n;
    f->reads_in_flood++;
    return n;
}
static int fl_poll_fd(void *ctx) {
    FloodTp *f = ctx;
    return f->inner.poll_fd(f->inner.ctx);
}
static void fl_close(void *ctx) {
    FloodTp *f = ctx;
    f->inner.close(f->inner.ctx);
}

static void review_regression_suite(void) {
    printf("mf_test: review regressions (resync events/op recovery/scope shm/nonblock fd/model)\n");

    /* 1. P1-1: events emitted after snapshot and during library pagination
     * must be replayed on commit, not dropped. */
    {
        static Peer peer;
        int sv[2];
        CHECK(open_peer_pair(sv, &peer, "1111222233334444", 7, 5, 100) == 0);
        peer.emit_during_page = true;
        MfConfig cfg;
        memset(&cfg, 0, sizeof(cfg));
        cfg.client_name = "mf-test-resync-ev";
        cfg.role = MF_ROLE_PRIMARY;
        cfg.transport = mf_transport_fd(sv[0], true);
        cfg.on_event = on_event;
        MfErrorInfo err;
        ev_reset();
        MfClient *mf = mf_open(&cfg, &err);
        CHECK(mf != NULL);
        if (mf) {
            CHECK(mf_sync_state(mf) == MF_SYNC_ONLINE);
            CHECK(mf_view(mf)->volume.value == 77);
            CHECK(mf_view(mf)->playback.playing == true);
            CHECK(mf_view(mf)->seq == 102);
            /* Next live event (seq 103) must apply without a spurious resync. */
            peer_send_event(&peer, "volume.changed", 103,
                            "{\"value\":78,\"loudness\":0}");
            for (int i = 0; i < 40 && mf_view(mf)->volume.value != 78; i++) {
                (void)mf_tick(mf);
                sleep_ms(5);
            }
            CHECK(mf_sync_state(mf) == MF_SYNC_ONLINE);
            CHECK(mf_view(mf)->volume.value == 78);

            /* Also verify a library_generation change during pagination triggers
             * another resync instead of applying new-gen events to old replica. */
            peer.snapshot_seq = 120;
            peer.event_seq = 120;
            peer.emit_libgen_during_page = true;
            peer_send_event(&peer, "volume.changed", 110,
                            "{\"value\":11,\"loudness\":0}");
            (void)mf_tick(mf);
            int synced = 0;
            for (int i = 0; i < 600; i++) {
                (void)mf_tick(mf);
                if (mf_sync_state(mf) == MF_SYNC_ONLINE &&
                    mf_lib_generation(mf) == 8) {
                    synced = 1;
                    break;
                }
                sleep_ms(5);
            }
            CHECK(synced);
            mf_close(mf);
        }
        peer_stop(&peer);
    }

    /* 2. P1-2: in-flight op survives disconnect on reopenable transport and
     * recovers via system.op_result on same daemon_instance; resolves to
     * OUTCOME_UNKNOWN when daemon_instance changes; unsent op is REJECTED. */
    {
        static Peer peer;
        static SameInstTp sit;
        memset(&sit, 0, sizeof(sit));
        sit.peer = &peer;
        sit.next_instance = "aaaa1111bbbb2222";
        int sv[2];
        CHECK(open_peer_pair(sv, &peer, "aaaa1111bbbb2222", 7, 5, 10) == 0);
        sit.inner = mf_transport_fd(sv[0], true);
        MfTransport tp = { &sit, si_write, si_read, si_poll_fd, si_reopen, si_close };
        MfConfig cfg;
        memset(&cfg, 0, sizeof(cfg));
        cfg.client_name = "mf-test-op-recover";
        cfg.role = MF_ROLE_PRIMARY;
        cfg.transport = tp;
        cfg.on_event = on_event;
        cfg.auto_reconnect = true;
        cfg.now_ms = fake_now;
        MfErrorInfo err;
        ev_reset();
        MfClient *mf = mf_open(&cfg, &err);
        CHECK(mf != NULL);
        if (mf) {
            /* (a) Same daemon_instance: peer records op_id then drops socket. */
            peer.drop_before_reply = true;
            MfOpId op = 0;
            CHECK(mf_cmd_play(mf, &op) == MF_OK && op != 0);
            for (int i = 0; i < 200; i++) {
                (void)mf_tick(mf);
                if (mf_sync_state(mf) == MF_SYNC_OFFLINE) break;
                sleep_ms(5);
            }
            CHECK(mf_sync_state(mf) == MF_SYNC_OFFLINE);
            /* Must remain pending across transient disconnect! */
            CHECK(mf_op_state(mf, op) == MF_OP_PENDING);
            g_clock_offset_ms += MF_RECONNECT_DELAY_MS + 100;
            for (int i = 0; i < 400; i++) {
                (void)mf_tick(mf);
                if (mf_op_state(mf, op) == MF_OP_APPLIED &&
                    mf_sync_state(mf) == MF_SYNC_ONLINE) break;
                g_clock_offset_ms += MF_OP_POLL_INTERVAL_MS + 10;
                sleep_ms(5);
            }
            CHECK(mf_op_state(mf, op) == MF_OP_APPLIED);
            CHECK(mf_sync_state(mf) == MF_SYNC_ONLINE);

            /* (b) Different daemon_instance: in-flight op -> OUTCOME_UNKNOWN. */
            sit.next_instance = "cccc3333dddd4444";
            peer.drop_before_reply = true;
            MfOpId op2 = 0;
            CHECK(mf_cmd_pause(mf, &op2) == MF_OK && op2 != 0);
            for (int i = 0; i < 200; i++) {
                (void)mf_tick(mf);
                if (mf_sync_state(mf) == MF_SYNC_OFFLINE) break;
                sleep_ms(5);
            }
            CHECK(mf_op_state(mf, op2) == MF_OP_PENDING);
            g_clock_offset_ms += MF_RECONNECT_DELAY_MS + 100;
            for (int i = 0; i < 400; i++) {
                (void)mf_tick(mf);
                if (mf_op_state(mf, op2) != MF_OP_PENDING &&
                    mf_sync_state(mf) == MF_SYNC_ONLINE) break;
                sleep_ms(5);
            }
            CHECK(mf_op_state(mf, op2) == MF_OP_OUTCOME_UNKNOWN);
            CHECK(mf_sync_state(mf) == MF_SYNC_ONLINE);

            /* (c) Unsent op (never flushed to wire) -> REJECTED on disconnect. */
            MfOpId op3 = 0;
            CHECK(mf_cmd_stop(mf, &op3) == MF_OK && op3 != 0);
            CHECK(mf_reconnect(mf) == MF_OK);
            CHECK(mf_op_state(mf, op3) == MF_OP_REJECTED);
            mf_close(mf);
        }
        peer_stop(&peer);
    }

    /* 3. P2-2: Scope SHM reader must reopen after disconnect/daemon restart
     * even when the new daemon reuses the exact same SHM path. */
    {
        char sname[80], spath[128];
        snprintf(sname, sizeof(sname), "/mf-test-reopen-scope-%u",
                 (unsigned)getpid());
        snprintf(spath, sizeof(spath), "/dev/shm%s", sname);
        TapShm *pub1 = tap_shm_create(sname);
        CHECK(pub1 != NULL);
        int16_t pcm1[128];
        for (int i = 0; i < 128; i++) pcm1[i] = 1111;
        if (pub1) tap_shm_publish(pub1, pcm1, 64, 44100, 2u);

        static Peer peer;
        static SameInstTp sit;
        memset(&sit, 0, sizeof(sit));
        sit.peer = &peer;
        sit.next_instance = "eeee5555ffff6666";
        sit.next_scope_path = spath;
        int sv[2];
        CHECK(open_peer_pair(sv, &peer, "dddd4444eeee5555", 7, 5, 10) == 0);
        snprintf(peer.scope_path, sizeof(peer.scope_path), "%s", spath);
        sit.inner = mf_transport_fd(sv[0], true);
        MfTransport tp = { &sit, si_write, si_read, si_poll_fd, si_reopen, si_close };
        MfConfig cfg;
        memset(&cfg, 0, sizeof(cfg));
        cfg.client_name = "mf-test-scope-reopen";
        cfg.role = MF_ROLE_OBSERVER;
        cfg.transport = tp;
        MfErrorInfo err;
        MfClient *mf = mf_open(&cfg, &err);
        CHECK(mf != NULL);
        if (mf) {
            int16_t got[128];
            int n1 = mf_scope_read_stereo(mf, MF_SCOPE_BT_SINK, got, 64);
            CHECK(n1 == 64 && got[0] == 1111);
            /* Simulate daemon restart: unlink old SHM, create new at same path. */
            tap_shm_unlink(sname);
            tap_shm_destroy(pub1);
            pub1 = NULL;
            TapShm *pub2 = tap_shm_create(sname);
            CHECK(pub2 != NULL);
            int16_t pcm2[128];
            for (int i = 0; i < 128; i++) pcm2[i] = 2222;
            if (pub2) tap_shm_publish(pub2, pcm2, 64, 44100, 2u);
            CHECK(mf_reconnect(mf) == MF_OK);
            for (int i = 0; i < 400 && mf_sync_state(mf) != MF_SYNC_ONLINE; i++) {
                (void)mf_tick(mf);
                sleep_ms(5);
            }
            CHECK(mf_sync_state(mf) == MF_SYNC_ONLINE);
            int n2 = mf_scope_read_stereo(mf, MF_SCOPE_BT_SINK, got, 64);
            CHECK(n2 == 64 && got[0] == 2222);
            mf_close(mf);
            if (pub2) {
                tap_shm_unlink(sname);
                tap_shm_destroy(pub2);
            }
        }
        if (pub1) {
            tap_shm_unlink(sname);
            tap_shm_destroy(pub1);
        }
        peer_stop(&peer);
    }

    /* 4. P2-1: blocking socket passed to mf_transport_fd() must never block
     * mf_tick(), and must preserve the caller's O_NONBLOCK flag. */
    {
        int sv[2];
        CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
        static Peer peer;
        memset(&peer, 0, sizeof(peer));
        pthread_mutex_init(&peer.wmu, NULL);
        peer.fd = sv[1];
        peer.snapshot_seq = 1;
        peer.event_seq = 1;
        peer.lib_gen = 1;
        peer.lib_total = 1;
        peer.queue_epoch = 1;
        snprintf(peer.instance, sizeof(peer.instance), "9999888877776666");
        CHECK(peer_start(&peer) == 0);
        int flags_before = fcntl(sv[0], F_GETFL, 0);
        CHECK((flags_before & O_NONBLOCK) == 0);
        MfConfig cfg;
        memset(&cfg, 0, sizeof(cfg));
        cfg.client_name = "mf-test-blocking-fd";
        cfg.role = MF_ROLE_OBSERVER;
        cfg.transport = mf_transport_fd(sv[0], true);
        MfErrorInfo err;
        MfClient *mf = mf_open(&cfg, &err);
        CHECK(mf != NULL);
        if (mf) {
            int flags_after = fcntl(sv[0], F_GETFL, 0);
            CHECK((flags_after & O_NONBLOCK) == 0);
            /* Peer is idle: mf_tick() must return immediately, never block. */
            CHECK(mf_tick(mf) == MF_OK);
            mf_close(mf);
        }
        peer_stop(&peer);
    }

    /* 5. Sec 6: int64 file_size (>2 GiB), multi-artist aggregation, and >256
     * distinct artists. */
    {
        static Peer peer;
        int sv[2];
        CHECK(open_peer_pair(sv, &peer, "7777666655554444", 1, 1, 1) == 0);
        peer.lib_total = 160;   /* 160 tracks x 2 distinct artists = 320 artists */
        peer.multi_artist_mode = true;
        MfConfig cfg;
        memset(&cfg, 0, sizeof(cfg));
        cfg.client_name = "mf-test-model";
        cfg.role = MF_ROLE_OBSERVER;
        cfg.transport = mf_transport_fd(sv[0], true);
        MfErrorInfo err;
        MfClient *mf = mf_open(&cfg, &err);
        CHECK(mf != NULL);
        if (mf) {
            MfTrackInfo ti;
            CHECK(mf_lib_track_at(mf, 0, &ti));
            CHECK(ti.file_size == 5000000000LL);
            CHECK(mf_lib_artist_count(mf) == 320);
            MfArtistInfo ai;
            CHECK(mf_lib_artist_at(mf, 319, &ai));
            CHECK(!strcmp(ai.name, "ArtB_159") && ai.track_count == 1);
            mf_close(mf);
        }
        peer_stop(&peer);
    }

    /* 6. Per-tick drain budget: a continuously readable flood of events must
     * yield back to the caller after hitting MF_DRAIN_BUDGET_BYTES instead of
     * starving the UI loop forever. */
    {
        static Peer peer;
        static FloodTp fl;
        memset(&fl, 0, sizeof(fl));
        int sv[2];
        CHECK(open_peer_pair(sv, &peer, "6666555544443333", 1, 1, 1) == 0);
        fl.inner = mf_transport_fd(sv[0], true);
        fl.seq = 1;
        MfTransport tp = { &fl, fl_write, fl_read, fl_poll_fd, NULL, fl_close };
        MfConfig cfg;
        memset(&cfg, 0, sizeof(cfg));
        cfg.client_name = "mf-test-drain-budget";
        cfg.role = MF_ROLE_OBSERVER;
        cfg.transport = tp;
        MfErrorInfo err;
        MfClient *mf = mf_open(&cfg, &err);
        CHECK(mf != NULL);
        if (mf) {
            fl.flooding = true;
            /* Single mf_tick() calls mf__drain() at most twice (pre/post
             * timer_tick), so total bytes drained must stay bounded. */
            CHECK(mf_tick(mf) == MF_OK);
            CHECK(fl.reads_in_flood > 0);
            CHECK(fl.bytes_fed >= 512 * 1024);
            CHECK(fl.bytes_fed <= 1200 * 1024);
            CHECK(mf_sync_state(mf) == MF_SYNC_ONLINE);
            CHECK(mf_view(mf)->seq == fl.seq);
            fl.flooding = false;
            mf_close(mf);
        }
        peer_stop(&peer);
    }

    /* 7. library.changed after a scan: apply_commit() (and preceding
     * playback.state/queue.changed events) advance view.commit.library_generation
     * before library.changed is inspected.  The SDK must compare against the
     * committed replica's generation and resync the new tracks. */
    {
        static Peer peer;
        int sv[2];
        CHECK(open_peer_pair(sv, &peer, "5555444433332222", 1, 1, 1) == 0);
        peer.lib_total = 0;
        MfConfig cfg;
        memset(&cfg, 0, sizeof(cfg));
        cfg.client_name = "mf-test-lib-rescan";
        cfg.role = MF_ROLE_OBSERVER;
        cfg.transport = mf_transport_fd(sv[0], true);
        MfErrorInfo err;
        MfClient *mf = mf_open(&cfg, &err);
        CHECK(mf != NULL);
        if (mf) {
            CHECK(mf_lib_track_count(mf) == 0);
            CHECK(mf_lib_generation(mf) == 1);
            peer.lib_gen = 2;
            peer.lib_total = 3;
            peer.snapshot_seq = 3;
            /* Contiguous sequence numbers (no gap): playback.state first,
             * then library.changed — exact daemon_library_poll() order. */
            peer_send_event(&peer, "playback.state", 2,
                            "{\"playback\":{\"song\":0,\"state\":\"paused\"}}");
            peer_send_event(&peer, "library.changed", 3,
                            "{\"tracks\":3,\"visible\":3,\"scanning\":0,"
                            "\"scan_done\":3,\"scan_total\":3,\"generation\":2}");
            int synced = 0;
            for (int i = 0; i < 400; i++) {
                (void)mf_tick(mf);
                if (mf_sync_state(mf) == MF_SYNC_ONLINE &&
                    mf_lib_generation(mf) == 2) {
                    synced = 1;
                    break;
                }
                sleep_ms(5);
            }
            CHECK(synced);
            CHECK(mf_lib_track_count(mf) == 3);
            MfTrackInfo ti;
            CHECK(mf_lib_track_at(mf, 2, &ti));
            mf_close(mf);
        }
        peer_stop(&peer);
    }
}

/* ---- main ------------------------------------------------------------- */

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    if (argc > 1 && !strcmp(argv[1], "--replica-stress")) {
        replica_stress_test();
        if (g_failures) {
            printf("mf_test: replica stress FAILED (%d)\n", g_failures);
            return 1;
        }
        printf("mf_test: replica stress OK\n");
        return 0;
    }
    tap_io_test();
    artwork_io_test();

    if (start_daemon() != 0) {
        printf("FAIL cannot start ./musicosd-host (run make daemon-host)\n");
        stop_daemon();
        return 1;
    }
    MfTransport utp = mf_transport_unix(g_sock);
    CHECK(utp.ctx != NULL);
    MfConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.client_name = "mf-test-unix";
    cfg.role = MF_ROLE_PRIMARY;
    cfg.transport = utp;
    cfg.on_event = on_event;
    cfg.auto_reconnect = true;
    MfErrorInfo err;
    MfClient *umf = utp.ctx ? mf_open(&cfg, &err) : NULL;
    if (!umf) {
        printf("FAIL unix mf_open: %s (%s)\n", mf_error_name(err.code),
               err.message);
        g_failures++;
    } else {
        (void)run_dual_suite("AF_UNIX/musicosd-host", umf, unix_force_change,
                             NULL, NULL, NULL);
        mf_close(umf);
    }
    stop_daemon();

    MfTransport itp;
    memset(&itp, 0, sizeof(itp));
    if (inproc_up(&itp) != 0) {
        printf("FAIL inproc bridge open\n");
        g_failures++;
    } else {
        /* ARCH-04: the inproc server advertises a scope ring; publish a
         * window and verify the SDM path (not the JSON fallback) delivers it. */
        TapShm *scope = tap_shm_create("/musicos-mf-scope");
        int16_t spcm[200];
        for (int i = 0; i < 200; i++) spcm[i] = (int16_t)(i * 13);
        if (scope) {
            tap_shm_publish(scope, spcm, 100, 44100, 2u);
            snprintf(g_srv->shm_scope_path, sizeof(g_srv->shm_scope_path),
                     "/dev/shm/musicos-mf-scope");
        }
        MfConfig icfg;
        memset(&icfg, 0, sizeof(icfg));
        icfg.client_name = "mf-test-inproc";
        icfg.role = MF_ROLE_PRIMARY;
        icfg.transport = itp;
        icfg.on_event = on_event;
        icfg.auto_reconnect = false;
        MfClient *imf = mf_open(&icfg, &err);
        if (!imf) {
            printf("FAIL inproc mf_open: %s (%s)\n", mf_error_name(err.code),
                   err.message);
            g_failures++;
        } else {
            if (!mf_hello_info(imf)->shm_scope_path[0]) {
                printf("FAIL inproc hello shm_scope_path empty\n");
                g_failures++;
            }
            int16_t sbuf[256];
            int sn = mf_scope_read_stereo(imf, MF_SCOPE_BT_SINK, sbuf, 128);
            if (sn <= 0) {
                printf("FAIL inproc scope SHM read returned %d\n", sn);
                g_failures++;
            } else {
                printf("PASS inproc scope SHM read %d frames\n", sn);
            }
            (void)run_dual_suite("inproc/RpcServer", imf, inproc_force_change,
                                 NULL, inproc_pump, NULL);
            mf_close(imf);
        }
        if (scope) tap_shm_destroy(scope);
        unlink("/dev/shm/musicos-mf-scope");
        musicos_inproc_bridge_close(g_bridge);
        g_bridge = NULL;
        free(g_core);
        g_core = NULL;
    }

    fault_suite();
    explicit_reconnect_test();
    review_regression_suite();
    /* Phase 1b requires the 50000-track/30-resync stress in the default gate,
     * not only behind an opt-in flag. */
    replica_stress_test();

    if (g_failures) {
        printf("mf_test: FAILED (%d)\n", g_failures);
        return 1;
    }
    printf("mf_test: OK\n");
    return 0;
}
