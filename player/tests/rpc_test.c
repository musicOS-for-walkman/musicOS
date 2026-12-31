/* rpc_test.c - two-process end-to-end for the control plane (ADR-0098 D3).
 *
 * Spawns the real `./musicosd-host` on a private socket, drives it through the
 * production client library and asserts on the JSON.  This is the Phase 2
 * acceptance gate that can run on the desktop: hello/snapshot, settings,
 * volume, error envelopes, the "hello first" rule and the event stream.
 *
 *   make rpc-test
 */
#define _GNU_SOURCE
#include "tests/raw_client.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

static int failures;
#define CHECK(c) do { if (!(c)) { \
    printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } \
} while (0)

static pid_t g_daemon_pid;
static char g_sock[128];
static char g_runtime[256];
static char g_config[300];
static char g_data[300];
static char g_dbpath[300];
static char g_music[300];
static char g_target[300];
static char g_addon_dir[300];
static char g_addon_script[320];
static char g_addon_log[320];

static void sleep_ms(int ms) {
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

static void stop_daemon(void) {
    if (g_daemon_pid > 0) {
        kill(g_daemon_pid, SIGTERM);
        int st = 0;
        for (int i = 0; i < 50; i++) {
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
}

static int start_daemon(void) {
    snprintf(g_runtime, sizeof(g_runtime), "/tmp/musicos-rpc-test-%u",
             (unsigned)getpid());
    snprintf(g_config, sizeof(g_config), "%s/config", g_runtime);
    snprintf(g_data, sizeof(g_data), "%s/data", g_runtime);
    snprintf(g_dbpath, sizeof(g_dbpath), "%s/library.db", g_data);
    snprintf(g_music, sizeof(g_music), "%s/Music", g_runtime);
    snprintf(g_target, sizeof(g_target), "%s/frontend.target", g_runtime);
    snprintf(g_addon_dir, sizeof(g_addon_dir), "%s/addons", g_runtime);
    snprintf(g_addon_script, sizeof(g_addon_script), "%s/S41bluealsa-mock", g_runtime);
    snprintf(g_addon_log, sizeof(g_addon_log), "%s/addon-calls.log", g_runtime);
    mkdir(g_runtime, 0700);
    mkdir(g_config, 0700);
    mkdir(g_data, 0700);
    mkdir(g_music, 0700);
    mkdir(g_addon_dir, 0700);
    {
        FILE *sf = fopen(g_addon_script, "w");
        if (sf) {
            fprintf(sf,
                    "#!/bin/sh\n"
                    "printf '%%s\\n' \"$1\" >> \"%s\"\n"
                    "if [ \"$1\" = apply-install ]; then\n"
                    "  mv -f \"%s/bluealsa.tar.gz\" \"%s/bluealsa.tar.gz.installed\" 2>/dev/null || exit 1\n"
                    "  exit 0\n"
                    "elif [ \"$1\" = apply-remove ]; then\n"
                    "  rm -f \"%s/bluealsa.remove\"\n"
                    "  exit 0\n"
                    "fi\n"
                    "exit 1\n",
                    g_addon_log, g_addon_dir, g_addon_dir, g_addon_dir);
            fclose(sf);
            chmod(g_addon_script, 0700);
        }
    }
    snprintf(g_sock, sizeof(g_sock), "%s/core.sock", g_runtime);
    /* Write a private manifest so system.switch_frontend only allows registered
     * frontends (never arbitrary executables). */
    char manifest[320];
    snprintf(manifest, sizeof(manifest), "%s/frontends.json", g_runtime);
    {
        FILE *mf = fopen(manifest, "w");
        if (mf) {
            fprintf(mf,
                    "{\"frontends\":[{\"id\":\"stub\",\"name\":\"Stub\","
                    "\"path\":\"%s/frontend-stub\"}],\"default\":\"stub\"}\n",
                    g_runtime);
            fclose(mf);
        }
    }

    /* Seed the private library with the fixture database so commands that
     * validate against real rows (queue.set) have something to point at. */
    {
        FILE *src = fopen("build/dump-fixtures/library.db", "rb");
        if (src) {
            char dst[320];
            snprintf(dst, sizeof(dst), "%s", g_dbpath);
            FILE *out = fopen(dst, "wb");
            if (out) {
                char buf[8192];
                size_t n;
                while ((n = fread(buf, 1, sizeof(buf), src)) > 0)
                    fwrite(buf, 1, n, out);
                fclose(out);
            }
            fclose(src);
        }
    }

    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        /* Child: redirect HOME/XDG at the private runtime so the daemon never
         * touches the real collection or config, then exec the real binary.
         * (pathcfg resolves config from XDG_CONFIG_HOME / $HOME, not from a
         * MUSICOS_CONFIG_DIR override.) */
        setenv("HOME", g_runtime, 1);
        setenv("XDG_CONFIG_HOME", g_config, 1);
        setenv("XDG_DATA_HOME", g_data, 1);
        setenv("MUSICOS_SOCK", g_sock, 1);
        setenv("MUSICOS_DB_PATH", g_dbpath, 1);
        setenv("MUSICOS_MUSIC_ROOT", g_music, 1);
        setenv("MUSICOS_FRONTEND_TARGET", g_target, 1);
        setenv("MUSICOS_FRONTEND_MANIFEST", manifest, 1);
        setenv("MUSICOS_BT_ADDON_DROPIN_DIR", g_addon_dir, 1);
        setenv("MUSICOS_BLUEALSA_INIT_SCRIPT", g_addon_script, 1);
        execl("./musicosd-host", "musicosd-host", "--socket", g_sock,
              "--no-session", "--tap", "/musicos-rpc-test-tap",
              "--idle-scale", "1000", (char *)NULL);
        _exit(127);
    }
    g_daemon_pid = pid;
    for (int i = 0; i < 250; i++) {
        struct stat st;
        if (stat(g_sock, &st) == 0) return 0;
        sleep_ms(20);
    }
    return -1;
}

/* Raw socket without the hello handshake: proves the server enforces it.
 * Reads until the reply contains `want_lines` newline-terminated lines (a
 * second request is answered a few microseconds later; ASan runs exposed the
 * old "one read, one line" race). */
static int raw_probe_lines(const char *request, char *reply, size_t cap,
                           int want_lines) {
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", g_sock);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return -1;
    }
    if (write(fd, request, strlen(request)) < 0) {
        close(fd);
        return -1;
    }
    size_t n = 0;
    int lines = 0, waited = 0;
    while (n + 1 < cap) {
        ssize_t r = read(fd, reply + n, cap - n - 1);
        if (r <= 0) break;
        n += (size_t)r;
        reply[n] = 0;
        lines = 0;
        for (size_t i = 0; i < n; i++)
            if (reply[i] == '\n') lines++;
        if (lines >= want_lines) break;
        if (waited++ > 200) break;   /* ~2 s at 10 ms */
        struct timespec ts = { 0, 10 * 1000000L };
        nanosleep(&ts, NULL);
    }
    reply[n] = 0;
    close(fd);
    return (int)n;
}

static int raw_probe(const char *request, char *reply, size_t cap) {
    return raw_probe_lines(request, reply, cap, 1);
}

#define EV_KEEP 16
static char g_ev_name[EV_KEEP][40];
static char g_ev_data[EV_KEEP][256];
static int g_ev_count;

/* Copy the snapshot's session_generation object as raw JSON. */
static int get_session(MusicosClient *c, char *out, size_t n) {
    char snap[8192];
    char err[128];
    if (musicos_client_call(c, "state.snapshot", NULL, snap, sizeof(snap), err,
                            sizeof(err)) != 1)
        return -1;
    const char *p = strstr(snap, "\"session_generation\":");
    if (!p) return -1;
    const char *b = strchr(p, '{');
    const char *e = b ? strchr(b, '}') : NULL;
    if (!b || !e) return -1;
    size_t len = (size_t)(e - b + 1);
    if (len + 1 > n) return -1;
    memcpy(out, b, len);
    out[len] = 0;
    return 0;
}

static unsigned ev_ack_id(const char *data) {
    if (!data) return 0;
    const char *p = strstr(data, "\"ack_id\":");
    return p ? (unsigned)strtoul(p + 9, NULL, 10) : 0;
}

static int ev_seen(const char *name, const char **data) {
    for (int i = 0; i < g_ev_count && i < EV_KEEP; i++) {
        if (!strcmp(g_ev_name[i], name)) {
            if (data) *data = g_ev_data[i];
            return 1;
        }
    }
    return 0;
}

static void ev_clear(void) { g_ev_count = 0; }

static int g_volume_events;
static void on_event(void *ctx, const char *event, const char *data) {
    (void)ctx;
    if (g_ev_count < EV_KEEP) {
        snprintf(g_ev_name[g_ev_count], sizeof(g_ev_name[0]), "%s", event);
        snprintf(g_ev_data[g_ev_count], sizeof(g_ev_data[0]), "%s",
                 data ? data : "");
        g_ev_count++;
    }
    if (!strcmp(event, "volume.changed")) g_volume_events++;
}


/* Build queue.set params with both index and uid arrays (protocol 2). */
static int build_queue_params(MusicosClient *c, const int *idx, int n, int start,
                              const char *sg, char *out, size_t cap);
static int build_shuffle_params(MusicosClient *c, const int *idx, int n,
                                const char *sg, char *out, size_t cap) {
    char full[1024];
    if (build_queue_params(c, idx, n, 0, sg, full, sizeof(full)) != 0) return -1;
    char *st = strstr(full, "\"start\":");
    if (!st) return -1;
    char *end = strchr(st, ',');
    if (!end) return -1;
    memmove(st, end + 1, strlen(end + 1) + 1);
    if (strlen(full) >= cap) return -1;
    memcpy(out, full, strlen(full) + 1);
    return 0;
}

static int build_queue_params(MusicosClient *c, const int *idx, int n, int start,
                              const char *sg, char *out, size_t cap) {
    char lres[8192], err[128];
    if (musicos_client_call(c, "library.list", "{\"offset\":0,\"limit\":16}",
                            lres, sizeof(lres), err, sizeof(err)) != 1)
        return -1;
    char uids[16][24];
    int got = 0;
    const char *p = lres;
    while (got < 16 && (p = strstr(p, "\"uid\":\"")) != NULL) {
        p += 7;
        const char *e = strchr(p, '"');
        if (!e || (size_t)(e - p) >= sizeof(uids[0])) break;
        memcpy(uids[got], p, (size_t)(e - p));
        uids[got][e - p] = 0;
        got++;
        p = e;
    }
    if (got < n) return -1;
    char uj[512] = "";
    size_t used = 0;
    for (int i = 0; i < n; i++) {
        int k = idx[i];
        if (k < 0 || k >= got) return -1;
        used += (size_t)snprintf(uj + used, sizeof(uj) - used, "%s\"%s\"",
                                 i ? "," : "", uids[k]);
    }
    snprintf(out, cap,
             "{\"indices\":[%s],\"uids\":[%s],\"start\":%d,"
             "\"library_gen\":0,\"session_generation\":%s}",
             "", uj, start, sg);
    /* indices array */
    char ij[128] = "";
    used = 0;
    for (int i = 0; i < n; i++)
        used += (size_t)snprintf(ij + used, sizeof(ij) - used, "%s%d",
                                 i ? "," : "", idx[i]);
    snprintf(out, cap,
             "{\"indices\":[%s],\"uids\":[%s],\"start\":%d,"
             "\"session_generation\":%s}", ij, uj, start, sg);
    return 0;
}

int main(void) {
    if (start_daemon() != 0) {
        printf("FAIL cannot start ./musicosd-host (run make daemon-host first)\n");
        stop_daemon();
        return 1;
    }

    char err[256] = "";
    char hello[8192];
    MusicosClient *c = musicos_client_connect(g_sock, "rpc-test", "primary",
                                              hello, sizeof(hello), err,
                                              sizeof(err));
    CHECK(c != NULL);
    if (!c) {
        printf("FAIL connect: %s\n", err);
        stop_daemon();
        return 1;
    }
    musicos_client_set_event_cb(c, on_event, NULL);
    CHECK(strstr(hello, "\"protocol_version\":2") != NULL);
    CHECK(strstr(hello, "\"playback\"") != NULL);

    char res[8192];

    /* Snapshot carries every subsystem the frontend renders. */
    CHECK(musicos_client_call(c, "state.snapshot", NULL, res, sizeof(res), err,
                              sizeof(err)) == 1);
    CHECK(strstr(res, "\"queue\"") != NULL);
    CHECK(strstr(res, "\"volume\"") != NULL);
    CHECK(strstr(res, "\"route\"") != NULL);
    CHECK(strstr(res, "\"library\"") != NULL);

    /* Protocol 2 identity: the snapshot carries a complete session_generation
     * and library rows carry a non-empty uid (spec I01/I03, V03). */
    {
        char sg[192];
        CHECK(get_session(c, sg, sizeof(sg)) == 0);
        CHECK(strstr(sg, "\"daemon_instance\":\"") != NULL);
        CHECK(strstr(sg, "\"library_generation\":") != NULL);
        char lres[4096];
        CHECK(musicos_client_call(c, "library.list",
                                  "{\"offset\":0,\"limit\":1}", lres,
                                  sizeof(lres), err, sizeof(err)) == 1);
        CHECK(strstr(lres, "\"uid\":\"") != NULL);
        CHECK(strstr(lres, "\"uid\":\"\"") == NULL);
    }

    /* A rescan must keep the same uid for the same file and bump the library
     * generation (spec I03/V01). */
    {
        char before[4096], after[4096];
        CHECK(musicos_client_call(c, "library.list",
                                  "{\"offset\":0,\"limit\":1}", before,
                                  sizeof(before), err, sizeof(err)) == 1);
        char old_uid[24] = "", old_path[512] = "";
        {
            const char *u = strstr(before, "\"uid\":\"");
            const char *pp = strstr(before, "\"path\":\"");
            if (u) { u += 7; const char *e = strchr(u, '"');
                     if (e && (size_t)(e-u) < sizeof(old_uid)) { memcpy(old_uid,u,(size_t)(e-u)); } }
            if (pp) { pp += 8; const char *e = strchr(pp, '"');
                      if (e && (size_t)(e-pp) < sizeof(old_path)) { memcpy(old_path,pp,(size_t)(e-pp)); } }
        }
        CHECK(old_uid[0] && old_path[0]);
        int old_gen = 0;
        {
            const char *g = strstr(before, "\"generation\":");
            if (g) old_gen = atoi(g + 13);
        }
        CHECK(musicos_client_call(c, "library.scan", NULL, res, sizeof(res), err,
                                  sizeof(err)) == 1);
        int done = 0, new_gen = old_gen;
        for (int i = 0; i < 100 && !done; i++) {
            usleep(30 * 1000);
            CHECK(musicos_client_call(c, "library.list",
                                      "{\"offset\":0,\"limit\":1}", after,
                                      sizeof(after), err, sizeof(err)) == 1);
            const char *g = strstr(after, "\"generation\":");
            if (g) new_gen = atoi(g + 13);
            const char *sc = strstr(after, "\"scanning\":");
            done = sc && atoi(sc + 11) == 0 && new_gen > old_gen;
        }
        CHECK(done);
        CHECK(new_gen > old_gen);
        const char *u = strstr(after, "\"uid\":\"");
        CHECK(u != NULL);
        if (u) {
            u += 7;
            const char *e = strchr(u, '"');
            CHECK(e && (size_t)(e - u) == strlen(old_uid) &&
                  !strncmp(u, old_uid, strlen(old_uid)));
        }
    }

    /* uid and path must agree: a swapped path with a valid uid is stale. */
    {
        char lres[4096];
        CHECK(musicos_client_call(c, "library.list",
                                  "{\"offset\":0,\"limit\":1}", lres,
                                  sizeof(lres), err, sizeof(err)) == 1);
        char uid[24] = "";
        const char *u = strstr(lres, "\"uid\":\"");
        if (u) { u += 7; const char *e = strchr(u, '"');
                 if (e && (size_t)(e-u) < sizeof(uid)) { memcpy(uid,u,(size_t)(e-u)); } }
        char sg[192];
        CHECK(get_session(c, sg, sizeof(sg)) == 0);
        char qp[512];
        snprintf(qp, sizeof(qp),
                 "{\"track_uid\":\"%s\",\"path\":\"/nonexistent/wrong.flac\","
                 "\"session_generation\":%s}", uid, sg);
        CHECK(musicos_client_call(c, "queue.play_index", qp, res, sizeof(res),
                                  err, sizeof(err)) == 0);
        CHECK(strstr(err, "STALE") != NULL);
    }

    /* Let the daemon's startup scan settle: the session_generation captured
     * from hello is stale as soon as the library commits the scan.  Read-only
     * snapshots refresh the client's copy without requiring a valid one. */
    for (int i = 0; i < 100; i++) {
        CHECK(musicos_client_call(c, "state.snapshot", NULL, res, sizeof(res),
                                  err, sizeof(err)) == 1);
        if (strstr(res, "\"scanning\":1") == NULL) break;
        sleep_ms(30);
    }

    /* Volume: set then read back, and step. */
    CHECK(musicos_client_call(c, "volume.set", "{\"value\":42}", res, sizeof(res),
                              err, sizeof(err)) == 1);
    CHECK(strstr(res, "\"value\":42") != NULL);
    CHECK(musicos_client_call(c, "volume.get", NULL, res, sizeof(res), err,
                              sizeof(err)) == 1);
    CHECK(strstr(res, "\"value\":42") != NULL);
    /* op_id ledger: replay the terminal result, reject a different request
     * under the same id (spec E03). */
    {
        const char *op = "{\"value\":44,\"op_id\":\"op-test-1\"}";
        CHECK(musicos_client_call(c, "volume.set", op, res, sizeof(res), err,
                                  sizeof(err)) == 1);
        char first[256];
        snprintf(first, sizeof(first), "%s", res);
        CHECK(musicos_client_call(c, "volume.set", op, res, sizeof(res), err,
                                  sizeof(err)) == 1);
        CHECK(strcmp(first, res) == 0);
        CHECK(musicos_client_call(c, "volume.set",
                                  "{\"value\":45,\"op_id\":\"op-test-1\"}", res,
                                  sizeof(res), err, sizeof(err)) == 0);
        CHECK(strstr(err, "BAD_PARAMS") != NULL);
    }
    CHECK(musicos_client_call(c, "volume.step", "{\"dir\":-1}", res, sizeof(res),
                              err, sizeof(err)) == 1);
    CHECK(strstr(res, "\"value\":") != NULL);

    /* Settings schema advertises the real registry rows. */
    CHECK(musicos_client_call(c, "settings.schema", NULL, res, sizeof(res), err,
                              sizeof(err)) == 1);
    CHECK(strstr(res, "sound.high_gain") != NULL);
    CHECK(strstr(res, "playback.persist") != NULL);
    CHECK(musicos_client_call(c, "settings.set",
                              "{\"key\":\"sound.volume_step\",\"value\":3}", res,
                              sizeof(res), err, sizeof(err)) == 1);
    CHECK(musicos_client_call(c, "settings.get",
                              "{\"key\":\"sound.volume_step\"}", res, sizeof(res),
                              err, sizeof(err)) == 1);
    CHECK(strstr(res, "\"value\":3") != NULL);
    /* Out-of-range is rejected by the registry, not silently clamped. */
    CHECK(musicos_client_call(c, "settings.set",
                              "{\"key\":\"sound.volume_step\",\"value\":99}", res,
                              sizeof(res), err, sizeof(err)) == 0);

    /* queue.set replaces the play queue; protocol 2 requires the full media
     * commit point plus the library generation. */
    char sg[192];
    CHECK(get_session(c, sg, sizeof(sg)) == 0);
    long gen = 1;
    {
        char lres[4096];
        CHECK(musicos_client_call(c, "library.list", "{\"offset\":0,\"limit\":1}",
                                  lres, sizeof(lres), err, sizeof(err)) == 1);
        const char *g = strstr(lres, "\"generation\":");
        if (g) gen = strtol(g + 13, NULL, 10);
    }
    char qp[512];
    {
        int qidx[3] = { 2, 1, 0 };
        CHECK(build_queue_params(c, qidx, 3, 0, sg, qp, sizeof(qp)) == 0);
    }
    CHECK(musicos_client_call(c, "queue.set", qp, res, sizeof(res), err,
                              sizeof(err)) == 1);
    CHECK(strstr(res, "\"count\":3") != NULL);
    /* queue.set_shuffled chooses its own random starting row, so `start` is
     * optional there (older daemons required it; the shell always sends 0). */
    CHECK(get_session(c, sg, sizeof(sg)) == 0);
    {
        int qidx[3] = { 2, 1, 0 };
        CHECK(build_shuffle_params(c, qidx, 3, sg, qp, sizeof(qp)) == 0);
    }
    CHECK(musicos_client_call(c, "queue.set_shuffled", qp, res, sizeof(res),
                              err, sizeof(err)) == 1);
    CHECK(strstr(res, "\"count\":3") != NULL);
    CHECK(get_session(c, sg, sizeof(sg)) == 0);
    /* A successful queue.set advances queue_epoch: refresh the commit point
     * before the next request, exactly as the shell does. */
    CHECK(get_session(c, sg, sizeof(sg)) == 0);
    {
        int qidx[1] = { 0 };
        CHECK(build_queue_params(c, qidx, 1, 5, sg, qp, sizeof(qp)) == 0);
    }
    CHECK(musicos_client_call(c, "queue.set", qp, res, sizeof(res), err,
                              sizeof(err)) == 0);
    CHECK(strstr(err, "BAD_PARAMS") != NULL);
    /* A deleted/renamed path must not be played by row fallback. */
    snprintf(qp, sizeof(qp),
             "{\"row\":0,\"path\":\"/nonexistent/x.flac\","
             "\"track_uid\":\"0000000000000000\","
             "\"session_generation\":%s}", sg);
    CHECK(musicos_client_call(c, "queue.play_index", qp, res, sizeof(res), err,
                              sizeof(err)) == 0);
    CHECK(strstr(err, "STALE") != NULL);
    /* Row and DB id without the rendered queue epoch are unprovable. */
    snprintf(qp, sizeof(qp),
             "{\"row\":0,\"session_generation\":%s}", sg);
    CHECK(musicos_client_call(c, "queue.play_index", qp, res, sizeof(res), err,
                              sizeof(err)) == 0);
    CHECK(strstr(err, "BAD_PARAMS") != NULL);
    /* storage.get is device-gated but must answer on host too. */
    CHECK(musicos_client_call(c, "storage.get", NULL, res, sizeof(res), err,
                              sizeof(err)) == 1);
    CHECK(strstr(res, "\"sd_mounted\":") != NULL);
    CHECK(musicos_client_call(c, "storage.ums", "{\"on\":true}", res,
                              sizeof(res), err, sizeof(err)) == 0);
    /* Offloaded storage ops answer from the helper's terminal result; on the
     * host there is no card, so both fail cleanly (E04 path). */
    CHECK(musicos_client_call(c, "storage.unmount", NULL, res, sizeof(res), err,
                              sizeof(err)) == 0);
    CHECK(strstr(err, "IO_ERROR") != NULL);
    CHECK(musicos_client_call(c, "storage.mount", NULL, res, sizeof(res), err,
                              sizeof(err)) == 0);
    CHECK(strstr(err, "NOT_FOUND") != NULL);
    /* library.dirs answers with the ignored list. */
    CHECK(musicos_client_call(c, "library.dirs", NULL, res, sizeof(res), err,
                              sizeof(err)) == 1);
    CHECK(strstr(res, "\"ignored\":") != NULL);

    /* Errors: unknown method, malformed params, hello-first rule. */
    CHECK(musicos_client_call(c, "no.such.method", NULL, res, sizeof(res), err,
                              sizeof(err)) == 0);
    CHECK(strstr(err, "METHOD_NOT_FOUND") != NULL);
    CHECK(musicos_client_call(c, "playback.seek", "{}", res, sizeof(res), err,
                              sizeof(err)) == 0);
    CHECK(strstr(err, "BAD_PARAMS") != NULL);
    {
        char reply[512];
        int n = raw_probe("{\"id\":7,\"method\":\"state.snapshot\"}\n", reply,
                          sizeof(reply));
        CHECK(n > 0);
        CHECK(strstr(reply, "NOT_HELLO") != NULL);
        /* Protocol 1 is no longer accepted: no downgrade path (spec V03). */
        n = raw_probe(
            "{\"id\":3,\"method\":\"session.hello\",\"params\":"
            "{\"client\":\"old\",\"role\":\"primary\","
            "\"protocol_version\":1}}\n",
            reply, sizeof(reply));
        CHECK(n > 0);
        CHECK(strstr(reply, "PROTOCOL_UNSUPPORTED") != NULL);
        /* 2.0 is numerically 2 but not the protocol version token. */
        n = raw_probe(
            "{\"id\":4,\"method\":\"session.hello\",\"params\":"
            "{\"client\":\"float\",\"role\":\"primary\","
            "\"protocol_version\":2.0}}\n",
            reply, sizeof(reply));
        CHECK(n > 0);
        CHECK(strstr(reply, "PROTOCOL_UNSUPPORTED") != NULL);
    }

    /* Power policy and session persistence are daemon-owned now. */
    {
        CHECK(musicos_client_call(c, "power.get", NULL, res, sizeof(res), err,
                                  sizeof(err)) == 1);
        CHECK(strstr(res, "\"dim_after_s\"") != NULL);
        CHECK(musicos_client_call(c, "power.set",
                                  "{\"key\":\"dim_after_s\",\"value\":15}",
                                  res, sizeof(res), err, sizeof(err)) == 1);
        CHECK(strstr(res, "\"dim_after_s\":15") != NULL);
        CHECK(musicos_client_call(c, "power.set",
                                  "{\"key\":\"dim_after_s\",\"value\":-5}",
                                  res, sizeof(res), err, sizeof(err)) == 1);
        /* clamped, not rejected: the writer must not be able to dim forever */
        CHECK(strstr(res, "\"dim_after_s\":") != NULL);
        /* Every persisted field must survive the round trip, not just the
         * ones the current settings page happens to edit: auto_suspend and the
         * low-battery cutoffs were silently dropped by the frontend's own
         * field list, which is why the 暂停后自动休眠 switch bounced back
         * (2026-12-03).  power.get is the same table the UI reads. */
        /* Testers may opt in explicitly; it stays off by default. */
        CHECK(musicos_client_call(c, "power.set_config",
                                  "{\"auto_suspend\":1}", res, sizeof(res), err,
                                  sizeof(err)) == 1);
        CHECK(strstr(res, "\"auto_suspend\":1") != NULL);
        CHECK(musicos_client_call(c, "power.set_config",
                                  "{\"auto_suspend\":0,"
                                  "\"low_battery_warn_pct\":12,"
                                  "\"low_battery_off_pct\":4,"
                                  "\"low_battery_off_mv\":3450,"
                                  "\"low_battery_off_delay_s\":20}", res,
                                  sizeof(res), err, sizeof(err)) == 1);
        CHECK(strstr(res, "\"auto_suspend\":0") != NULL);
        CHECK(strstr(res, "\"low_battery_warn_pct\":12") != NULL);
        CHECK(strstr(res, "\"low_battery_off_pct\":4") != NULL);
        CHECK(strstr(res, "\"low_battery_off_mv\":3450") != NULL);
        CHECK(strstr(res, "\"low_battery_off_delay_s\":20") != NULL);
        CHECK(musicos_client_call(c, "power.get", NULL, res, sizeof(res), err,
                                  sizeof(err)) == 1);
        CHECK(strstr(res, "\"auto_suspend\":0") != NULL);
        CHECK(strstr(res, "\"low_battery_off_delay_s\":20") != NULL);
        /* Back to the shipped defaults so later assertions are unaffected. */
        CHECK(musicos_client_call(c, "power.set_config",
                                  "{\"auto_suspend\":0,"
                                  "\"low_battery_warn_pct\":10,"
                                  "\"low_battery_off_pct\":3,"
                                  "\"low_battery_off_mv\":3400,"
                                  "\"low_battery_off_delay_s\":10}", res,
                                  sizeof(res), err, sizeof(err)) == 1);
        CHECK(musicos_client_call(c, "session.get", NULL, res, sizeof(res), err,
                                  sizeof(err)) == 1);
        CHECK(strstr(res, "\"persist\":") != NULL);
        CHECK(musicos_client_call(c, "session.set", "{\"persist\":1}", res,
                                  sizeof(res), err, sizeof(err)) == 1);
        CHECK(strstr(res, "\"persist\":true") != NULL);
    }

    /* Library scanning is a daemon job; the frontend only asks for it. */
    CHECK(musicos_client_call(c, "library.scan_status", NULL, res, sizeof(res),
                              err, sizeof(err)) == 1);
    CHECK(strstr(res, "\"scanning\"") != NULL);
    CHECK(musicos_client_call(c, "library.scan", NULL, res, sizeof(res), err,
                              sizeof(err)) == 1);
    CHECK(strstr(res, "\"started\"") != NULL);

    /* Mixer faders: valid source accepted, out-of-range rejected. */
    CHECK(musicos_client_call(c, "route.set_mix",
                              "{\"source\":0,\"gain_q20\":65536}", res,
                              sizeof(res), err, sizeof(err)) == 1);
    CHECK(musicos_client_call(c, "route.set_mix",
                              "{\"source\":99,\"gain_q20\":0}", res,
                              sizeof(res), err, sizeof(err)) == 0);
    CHECK(strstr(err, "BAD_PARAMS") != NULL);

    /* Bluetooth: snapshot, scan start/stop, address validation.  The desktop
     * build serves this from bt/sim.c, so the shell's BT page is testable. */
    {
        CHECK(musicos_client_call(c, "bt.get", NULL, res, sizeof(res), err,
                                  sizeof(err)) == 1);
        CHECK(strstr(res, "\"state\":") != NULL);
        CHECK(strstr(res, "\"devices\":") != NULL);
        CHECK(musicos_client_call(c, "bt.power", "{\"on\":1}", res, sizeof(res),
                                  err, sizeof(err)) == 1);
        CHECK(strstr(res, "\"powered\":") != NULL);
        CHECK(musicos_client_call(c, "bt.scan", "{\"seconds\":5}", res,
                                  sizeof(res), err, sizeof(err)) == 1);
        CHECK(strstr(res, "\"seconds\":5") != NULL);
        CHECK(musicos_client_call(c, "bt.scan", "{}", res, sizeof(res), err,
                                  sizeof(err)) == 1);
        CHECK(strstr(res, "\"seconds\":0") != NULL);
        CHECK(musicos_client_call(c, "bt.pair", "{}", res, sizeof(res), err,
                                  sizeof(err)) == 0);
        CHECK(strstr(err, "BAD_PARAMS") != NULL);
    }

    /* A2DP sink (receiver) mode: status + toggle, sim backend on the host. */
    {
        CHECK(musicos_client_call(c, "btsink.get", NULL, res, sizeof(res), err,
                                  sizeof(err)) == 1);
        CHECK(strstr(res, "\"state\":") != NULL);
        CHECK(strstr(res, "\"available\":") != NULL);
        CHECK(musicos_client_call(c, "btsink.set", "{\"on\":1}", res,
                                  sizeof(res), err, sizeof(err)) == 1);
        CHECK(musicos_client_call(c, "btsink.set", "{\"on\":0}", res,
                                  sizeof(res), err, sizeof(err)) == 1);
        CHECK(musicos_client_call(c, "btsink.set", "{}", res, sizeof(res), err,
                                  sizeof(err)) == 0);
        CHECK(strstr(err, "BAD_PARAMS") != NULL);
        CHECK(musicos_client_call(c, "btsink.scope", "{\"frames\":16}", res,
                                  sizeof(res), err, sizeof(err)) == 1);
        CHECK(strstr(res, "\"frames\":") != NULL);
    }

    /* Hardware EQ: the daemon owns the curve now.  Edit bands, submit a full
     * curve transactionally, apply asynchronously (pending -> system.op_result
     * ok + current.conf persisted) and restore to stock/identity. */
    {
        CHECK(musicos_client_call(c, "eq.get", NULL, res, sizeof(res), err,
                                  sizeof(err)) == 1);
        CHECK(strstr(res, "\"available\":true") != NULL);
        CHECK(strstr(res, "\"bands\"") != NULL);
        CHECK(strstr(res, "\"family\"") != NULL);
        CHECK(strstr(res, "\"state\":") != NULL);
        CHECK(strstr(res, "\"applied_comp_db\":") != NULL);
        CHECK(musicos_client_call(c, "eq.set_band",
                                  "{\"index\":0,\"type\":\"low_shelf\","
                                  "\"fc\":100,\"q\":0.7,"
                                  "\"gain\":3.5,\"on\":1}", res,
                                  sizeof(res), err, sizeof(err)) == 1);
        CHECK(musicos_client_call(c, "eq.set_band",
                                  "{\"index\":0,\"fc\":-1,\"q\":0.7,"
                                  "\"gain\":3.5,\"on\":1}", res,
                                  sizeof(res), err, sizeof(err)) == 0);
        CHECK(strstr(err, "BAD_PARAMS") != NULL);
        CHECK(musicos_client_call(c, "eq.set_preamp",
                                  "{\"preamp_auto\":1,\"preamp_db\":0}", res,
                                  sizeof(res), err, sizeof(err)) == 1);
        CHECK(musicos_client_call(c, "eq.set_curve",
                                  "{\"view\":1,\"preamp_auto\":1,"
                                  "\"preamp_db\":0,\"bands\":["
                                  "{\"index\":0,\"type\":\"low_shelf\","
                                  "\"fc\":80,\"q\":0.7,\"gain\":4.0,\"on\":1}]}",
                                  res, sizeof(res), err, sizeof(err)) == 1);
        /* Invalid band in set_curve must be rejected without corrupting band 0. */
        CHECK(musicos_client_call(c, "eq.set_curve",
                                  "{\"bands\":["
                                  "{\"index\":0,\"fc\":120,\"q\":0.7,\"gain\":1.0,\"on\":1},"
                                  "{\"index\":1,\"fc\":0,\"q\":1.0,\"gain\":0.0,\"on\":1}]}",
                                  res, sizeof(res), err, sizeof(err)) == 0);
        CHECK(strstr(err, "BAD_PARAMS") != NULL);
        CHECK(musicos_client_call(c, "eq.get", NULL, res, sizeof(res), err,
                                  sizeof(err)) == 1);
        CHECK(strstr(res, "\"fc\":80") != NULL);
        CHECK(strstr(res, "\"view\":1") != NULL);

        /* Async eq.apply: raw_client transparently resolves pending -> ok via
         * system.op_result / op.finished and returns the terminal result. */
        CHECK(musicos_client_call(c, "eq.apply", NULL, res, sizeof(res), err,
                                  sizeof(err)) == 1);
        CHECK(strstr(res, "\"ok\":true") != NULL);
        CHECK(strstr(res, "\"applied_comp_db\":") != NULL);
        CHECK(musicos_client_call(c, "eq.get", NULL, res, sizeof(res), err,
                                  sizeof(err)) == 1);
        CHECK(strstr(res, "\"dirty\":0") != NULL);
        CHECK(strstr(res, "\"state\":2") != NULL);
        char conf_path[340];
        snprintf(conf_path, sizeof(conf_path), "%s/eq/current.conf", g_data);
        CHECK(access(conf_path, R_OK) == 0);

        /* Async eq.restore: resolves pending -> ok, resets curve and trim. */
        CHECK(musicos_client_call(c, "eq.restore", NULL, res, sizeof(res), err,
                                  sizeof(err)) == 1);
        CHECK(strstr(res, "\"ok\":true") != NULL);
        CHECK(musicos_client_call(c, "eq.get", NULL, res, sizeof(res), err,
                                  sizeof(err)) == 1);
        CHECK(strstr(res, "\"dirty\":0") != NULL);
        CHECK(strstr(res, "\"applied_comp_db\":0") != NULL);
        CHECK(musicos_client_call(c, "state.snapshot", NULL, res, sizeof(res),
                                  err, sizeof(err)) == 1);
        CHECK(strstr(res, "\"hw_peq\"") != NULL);
    }

    /* USB DAC mode: status + toggle through the same backend the UI used. */
    {
        CHECK(musicos_client_call(c, "usbdac.get", NULL, res, sizeof(res), err,
                                  sizeof(err)) == 1);
        CHECK(strstr(res, "\"state\":") != NULL);
        CHECK(strstr(res, "\"available\":") != NULL);
        CHECK(musicos_client_call(c, "usbdac.set", "{\"on\":1}", res,
                                  sizeof(res), err, sizeof(err)) == 1);
        CHECK(musicos_client_call(c, "usbdac.set", "{\"on\":0}", res,
                                  sizeof(res), err, sizeof(err)) == 1);
        CHECK(musicos_client_call(c, "usbdac.set", "{}", res, sizeof(res), err,
                                  sizeof(err)) == 0);
        CHECK(strstr(err, "BAD_PARAMS") != NULL);
        CHECK(musicos_client_call(c, "usbdac.set_buffer", "{\"ms\":80}", res,
                                  sizeof(res), err, sizeof(err)) == 1);
        CHECK(strstr(res, "\"buffer_ms\":80") != NULL);
        CHECK(musicos_client_call(c, "usbdac.get", NULL, res, sizeof(res), err,
                                  sizeof(err)) == 1);
        CHECK(strstr(res, "\"buffer_ms\":80") != NULL);
        CHECK(musicos_client_call(c, "usbdac.scope", "{\"frames\":16}", res,
                                  sizeof(res), err, sizeof(err)) == 1);
        CHECK(strstr(res, "\"frames\":") != NULL);
    }

    /* UMS needs the device gadget stack. */
    CHECK(musicos_client_call(c, "system.enter_ums", NULL, res, sizeof(res), err,
                              sizeof(err)) == 0);
    CHECK(strstr(err, "NOT_SUPPORTED") != NULL);

    /* Screen handshake (ADR-0098 D6): the daemon asks, the frontend acks, the
     * daemon reports the result asynchronously.  Both outcomes are covered:
     * a timely ack and a deadline expiry without one. */
    {
        const char *data = NULL;
        /* (a) ack path: the primary frontend listens and answers. */
        ev_clear();
        CHECK(musicos_client_call(c, "power.set_screen",
                                  "{\"on\":1,\"wait_ms\":800}", res,
                                  sizeof(res), err, sizeof(err)) == 1);
        for (int i = 0; i < 20 && !ev_seen("power.screen_on", NULL); i++)
            musicos_client_pump(c, 30);
        CHECK(ev_seen("power.screen_on", NULL));
        const char *on_data = NULL;
        CHECK(ev_seen("power.screen_on", &on_data));
        char ackp[96];
        snprintf(ackp, sizeof(ackp), "{\"event\":\"power.screen_on\",\"id\":%u}",
                 ev_ack_id(on_data));
        CHECK(musicos_client_call(c, "frontend.ack", ackp, res,
                                  sizeof(res), err, sizeof(err)) == 1);
        CHECK(strstr(res, "\"matched\":true") != NULL);
        for (int i = 0; i < 20 && !ev_seen("power.screen_applied", NULL); i++)
            musicos_client_pump(c, 30);
        CHECK(ev_seen("power.screen_applied", &data));
        CHECK(data && strstr(data, "\"acked\":1") != NULL);

        /* (b) timeout path: no ack, the daemon applies anyway and says so. */
        ev_clear();
        CHECK(musicos_client_call(c, "power.set_screen",
                                  "{\"on\":0,\"wait_ms\":120}", res,
                                  sizeof(res), err, sizeof(err)) == 1);
        data = NULL;
        for (int i = 0; i < 40 && !ev_seen("power.screen_applied", NULL); i++)
            musicos_client_pump(c, 30);
        CHECK(ev_seen("power.screen_applied", &data));
        CHECK(data && strstr(data, "\"acked\":0") != NULL);

        /* An ack that does not match any pending request is reported as such. */
        CHECK(musicos_client_call(c, "frontend.ack",
                                  "{\"event\":\"power.screen_off\"}", res,
                                  sizeof(res), err, sizeof(err)) == 1);
        CHECK(strstr(res, "\"matched\":false") != NULL);
    }

    /* Idle policy: with 1 s dim/off thresholds and no further requests, the
     * daemon must dim and then request a screen-off handshake. */
    {
        /* 10 s / 15 s are the smallest policy steps the clamp allows; the
         * daemon runs at --idle-scale 1000 here, so they elapse in ~1/1.5 s. */
        CHECK(musicos_client_call(c, "power.set",
                                  "{\"key\":\"dim_after_s\",\"value\":10}", res,
                                  sizeof(res), err, sizeof(err)) == 1);
        CHECK(musicos_client_call(c, "power.set",
                                  "{\"key\":\"screen_off_after_s\",\"value\":15}",
                                  res, sizeof(res), err, sizeof(err)) == 1);
        ev_clear();
        int saw_off = 0;
        for (int i = 0; i < 80; i++) {
            musicos_client_pump(c, 100);
            if (ev_seen("power.screen_off", NULL)) {
                saw_off = 1;
                break;
            }
        }
        CHECK(ev_seen("power.dim", NULL));
        CHECK(saw_off);
        /* A frontend ack must NOT count as activity: it answers the
         * screen-off request itself, and counting it would wake the panel one
         * tick later (the daemon's original bug). */
        const char *off_data = NULL;
        CHECK(ev_seen("power.screen_off", &off_data));
        char offp[96];
        snprintf(offp, sizeof(offp),
                 "{\"event\":\"power.screen_off\",\"id\":%u}",
                 ev_ack_id(off_data));
        CHECK(musicos_client_call(c, "frontend.ack", offp, res,
                                  sizeof(res), err, sizeof(err)) == 1);
        int self_woke = 0;
        (void)0;
        for (int i = 0; i < 15; i++) {
            musicos_client_pump(c, 100);
            if (ev_seen("power.wake", NULL)) self_woke = 1;
        }
        CHECK(!self_woke);

        /* A status poll must not wake it either.  The shell asks for
         * power.battery every 5 s to paint the gauge; treating that as user
         * activity turned the screen back on a few seconds after a power-key
         * off (ZX300A, 2026-12-03).  Frontend polls stay silent even in
         * SCREEN_OFF. */
        ev_clear();
        for (int i = 0; i < 3; i++)
            CHECK(musicos_client_call(c, "power.battery", NULL, res,
                                      sizeof(res), err, sizeof(err)) == 1);
        int poll_woke = 0;
        for (int i = 0; i < 10; i++) {
            musicos_client_pump(c, 100);
            if (ev_seen("power.wake", NULL)) poll_woke = 1;
        }
        CHECK(!poll_woke);

        /* Any *user action* wakes it again; the frontend's polling reads
         * (session.get/route.get/...) must not, or the panel would come back
         * on by itself.  Clear the ring first: playback.position floods it. */
        ev_clear();
        CHECK(musicos_client_call(c, "power.set",
                                  "{\"key\":\"dim_after_s\",\"value\":300}", res,
                                  sizeof(res), err, sizeof(err)) == 1);
        int woke = 0;
        for (int i = 0; i < 20 && !woke; i++) {
            musicos_client_pump(c, 100);
            if (ev_seen("power.wake", NULL)) woke = 1;
        }
        CHECK(woke);
        /* Restore harmless defaults so later assertions are not disturbed. */
        CHECK(musicos_client_call(c, "power.set",
                                  "{\"key\":\"dim_after_s\",\"value\":300}", res,
                                  sizeof(res), err, sizeof(err)) == 1);
        CHECK(musicos_client_call(c, "power.set",
                                  "{\"key\":\"screen_off_after_s\",\"value\":600}",
                                  res, sizeof(res), err, sizeof(err)) == 1);
    }

    /* The client counter must follow disconnects, not just accepts. */
    {
        char res2[4096];
        char hello2[2048];
        MusicosClient *c2 = musicos_client_connect(g_sock, "rpc-test-2",
                                                   "observer", hello2,
                                                   sizeof(hello2), err,
                                                   sizeof(err));
        CHECK(c2 != NULL);
        CHECK(musicos_client_call(c, "system.info", NULL, res, sizeof(res), err,
                                  sizeof(err)) == 1);
        CHECK(strstr(res, "\"clients\":2") != NULL);
        musicos_client_close(c2);
        int dropped = 0;
        for (int i = 0; i < 40 && !dropped; i++) {
            sleep_ms(50);
            CHECK(musicos_client_call(c, "system.info", NULL, res2, sizeof(res2),
                                      err, sizeof(err)) == 1);
            if (strstr(res2, "\"clients\":1")) dropped = 1;
        }
        CHECK(dropped);
    }

    /* A second primary frontend must be rejected, and a rejected hello must
     * not register the connection (2026-12-03 split review P1-11). */
    {
        char reply[1024];
        int n = raw_probe(
            "{\"id\":1,\"method\":\"session.hello\",\"params\":"
            "{\"client\":\"dup-primary\",\"role\":\"primary\","
            "\"protocol_version\":2,\"subscribe\":[]}}\n",
            reply, sizeof(reply));
        CHECK(n > 0);
        CHECK(strstr(reply, "ROLE_TAKEN") != NULL);
        n = raw_probe("{\"id\":2,\"method\":\"session.ping\"}\n", reply,
                      sizeof(reply));
        CHECK(n > 0);
        CHECK(strstr(reply, "NOT_HELLO") != NULL);
    }

    /* String ids must come back JSON-escaped (capture_id used to paste them). */
    {
        char reply[8192];
        int n = raw_probe_lines(
            "{\"id\":1,\"method\":\"session.hello\",\"params\":"
            "{\"client\":\"raw\",\"role\":\"observer\","
            "\"protocol_version\":2,\"subscribe\":[\"*\"]}}\n"
            "{\"id\":\"a\\\"b\",\"method\":\"session.ping\"}\n",
            reply, sizeof(reply), 2);
        CHECK(n > 0);
        CHECK(strstr(reply, "\"result\"") != NULL);
        CHECK(strstr(reply, "\\\"b") != NULL);   /* the escaped quote survived */
    }

    /* The launcher's target file is written for supervisor hand-off.  Only
     * frontends registered in the manifest (by id or canonical path) may be
     * requested; arbitrary executables outside the manifest are rejected. */
    {
        char stub[320], unreg[320];
        snprintf(stub, sizeof(stub), "%s/frontend-stub", g_runtime);
        snprintf(unreg, sizeof(unreg), "%s/frontend-unreg", g_runtime);
        FILE *sf = fopen(stub, "w");
        CHECK(sf != NULL);
        if (sf) {
            fputs("#!/bin/sh\nexit 0\n", sf);
            fclose(sf);
            CHECK(chmod(stub, 0755) == 0);
        }
        FILE *uf = fopen(unreg, "w");
        CHECK(uf != NULL);
        if (uf) {
            fputs("#!/bin/sh\nexit 0\n", uf);
            fclose(uf);
            CHECK(chmod(unreg, 0755) == 0);
        }
        /* Unregistered executable must be rejected even though it is +x. */
        char uparams[400];
        snprintf(uparams, sizeof(uparams), "{\"frontend\":\"%s\"}", unreg);
        CHECK(musicos_client_call(c, "system.switch_frontend", uparams, res,
                                  sizeof(res), err, sizeof(err)) == 0);
        CHECK(strstr(err, "NOT_FOUND") != NULL);
        CHECK(musicos_client_call(c, "system.switch_frontend",
                                  "{\"frontend\":\"/usr/bin/musicos-shell\"}",
                                  res, sizeof(res), err, sizeof(err)) == 0);
        /* Registered by manifest id succeeds and resolves canonical path. */
        CHECK(musicos_client_call(c, "system.switch_frontend",
                                  "{\"id\":\"stub\"}", res, sizeof(res), err,
                                  sizeof(err)) == 1);
        CHECK(strstr(res, "\"id\":\"stub\"") != NULL);
        /* Registered by canonical path also succeeds. */
        char params[400];
        snprintf(params, sizeof(params), "{\"frontend\":\"%s\"}", stub);
        CHECK(musicos_client_call(c, "system.switch_frontend", params, res,
                                  sizeof(res), err, sizeof(err)) == 1);
        FILE *f = fopen(g_target, "r");
        CHECK(f != NULL);
        if (f) {
            char line[512] = "";
            CHECK(fgets(line, sizeof(line), f) != NULL);
            fclose(f);
            CHECK(strstr(line, stub) != NULL);
        }
        CHECK(musicos_client_call(c, "system.switch_frontend",
                                  "{\"frontend\":\"relative/path\"}", res,
                                  sizeof(res), err, sizeof(err)) == 0);
    }

    /* Observer role is strictly read-only: reads succeed, writes & ack fail. */
    {
        char ohello[4096], ores[2048], oerr[192];
        MusicosClient *obs = musicos_client_connect(g_sock, "obs-ro",
                                                    "observer", ohello,
                                                    sizeof(ohello), oerr,
                                                    sizeof(oerr));
        CHECK(obs != NULL);
        if (obs) {
            CHECK(musicos_client_call(obs, "state.snapshot", NULL, ores,
                                      sizeof(ores), oerr, sizeof(oerr)) == 1);
            CHECK(musicos_client_call(obs, "volume.set", "{\"value\":45}", ores,
                                      sizeof(ores), oerr, sizeof(oerr)) == 0);
            CHECK(strstr(oerr, "ROLE_TAKEN") != NULL);
            CHECK(musicos_client_call(obs, "playback.play", "{}", ores,
                                      sizeof(ores), oerr, sizeof(oerr)) == 0);
            CHECK(strstr(oerr, "ROLE_TAKEN") != NULL);
            CHECK(musicos_client_call(obs, "frontend.ack",
                                      "{\"event\":\"power.screen_off\",\"id\":1}",
                                      ores, sizeof(ores), oerr,
                                      sizeof(oerr)) == 0);
            CHECK(strstr(oerr, "ROLE_TAKEN") != NULL);
            /* Duplicate session.hello on an already-greeted connection must be
             * rejected and must not escalate observer -> controller. */
            CHECK(musicos_client_call(obs, "session.hello",
                                      "{\"client\":\"obs-ro\",\"role\":\"controller\","
                                      "\"protocol_version\":2,\"subscribe\":[]}",
                                      ores, sizeof(ores), oerr,
                                      sizeof(oerr)) == 0);
            CHECK(strstr(oerr, "BAD_REQUEST") != NULL);
            CHECK(musicos_client_call(obs, "volume.set", "{\"value\":46}", ores,
                                      sizeof(ores), oerr, sizeof(oerr)) == 0);
            CHECK(strstr(oerr, "ROLE_TAKEN") != NULL);
            musicos_client_close(obs);
        }
        /* Primary also cannot renegotiate via duplicate session.hello. */
        CHECK(musicos_client_call(c, "session.hello",
                                  "{\"client\":\"rpc-test\",\"role\":\"controller\","
                                  "\"protocol_version\":2,\"subscribe\":[]}",
                                  res, sizeof(res), err, sizeof(err)) == 0);
        CHECK(strstr(err, "BAD_REQUEST") != NULL);
        CHECK(musicos_client_call(c, "system.info", NULL, res, sizeof(res),
                                  err, sizeof(err)) == 1);
        CHECK(strstr(res, "\"primary\":1") != NULL);
    }

    /* Per-client event subscription filter & contiguous per-client seq:
     * subscribe only to ["volume.changed"], emit playback + volume changes,
     * verify only volume.changed arrives with seq 1, 2 (matching snapshot). */
    {
        int sfd = socket(AF_UNIX, SOCK_STREAM, 0);
        CHECK(sfd >= 0);
        if (sfd >= 0) {
            struct sockaddr_un sa;
            memset(&sa, 0, sizeof(sa));
            sa.sun_family = AF_UNIX;
            snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", g_sock);
            CHECK(connect(sfd, (struct sockaddr *)&sa, sizeof(sa)) == 0);
            struct timeval tv = { 1, 0 };
            setsockopt(sfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
            const char *hi =
                "{\"id\":1,\"method\":\"session.hello\",\"params\":{"
                "\"client\":\"sub-filter\",\"role\":\"observer\","
                "\"protocol_version\":2,\"subscribe\":[\"volume.changed\"]}}\n";
            CHECK(send(sfd, hi, strlen(hi), MSG_NOSIGNAL) == (ssize_t)strlen(hi));
            char buf[16384];
            size_t got = 0;
            while (got + 1 < sizeof(buf)) {
                ssize_t n = recv(sfd, buf + got, sizeof(buf) - got - 1, 0);
                if (n <= 0) break;
                got += (size_t)n;
                buf[got] = 0;
                if (strchr(buf, '\n')) break;
            }
            CHECK(strstr(buf, "\"seq\":0") != NULL);
            /* Trigger a non-subscribed event (playback.set_mode) and two
             * subscribed events (volume.set). */
            CHECK(musicos_client_call(c, "playback.set_mode",
                                      "{\"mode\":\"one\"}", res, sizeof(res),
                                      err, sizeof(err)) == 1);
            CHECK(musicos_client_call(c, "volume.set", "{\"value\":48}", res,
                                      sizeof(res), err, sizeof(err)) == 1);
            CHECK(musicos_client_call(c, "volume.set", "{\"value\":49}", res,
                                      sizeof(res), err, sizeof(err)) == 1);
            /* Ask for snapshot so we know all prior events have been flushed. */
            const char *sn = "{\"id\":2,\"method\":\"state.snapshot\"}\n";
            CHECK(send(sfd, sn, strlen(sn), MSG_NOSIGNAL) == (ssize_t)strlen(sn));
            got = 0;
            buf[0] = 0;
            while (got + 1 < sizeof(buf)) {
                ssize_t n = recv(sfd, buf + got, sizeof(buf) - got - 1, 0);
                if (n <= 0) break;
                got += (size_t)n;
                buf[got] = 0;
                if (strstr(buf, "\"id\":2")) break;
            }
            CHECK(strstr(buf, "\"event\":\"playback.state\"") == NULL);
            CHECK(strstr(buf, "\"event\":\"volume.changed\",\"seq\":1") != NULL);
            CHECK(strstr(buf, "\"event\":\"volume.changed\",\"seq\":2") != NULL);
            const char *id2 = strstr(buf, "\"id\":2");
            CHECK(id2 != NULL && strstr(id2, "\"seq\":2") != NULL);
            close(sfd);
        }
    }

    /* Idempotent op_id replay for epoch-advancing queue.set: retrying the
     * exact same op_id with its original (now-stale) queue_epoch must replay
     * the stored success instead of returning STALE. */
    {
        char list[4096];
        if (musicos_client_call(c, "library.list", "{\"offset\":0,\"limit\":1}",
                                list, sizeof(list), err, sizeof(err)) == 1) {
            const char *u = strstr(list, "\"uid\":\"");
            if (u) {
                u += 7;
                const char *ue = strchr(u, '"');
                char uid[32] = "";
                if (ue && (size_t)(ue - u) < sizeof(uid)) {
                    memcpy(uid, u, (size_t)(ue - u));
                    uid[ue - u] = 0;
                }
                char sg_before[192], sg_after[192], sg_after2[192];
                CHECK(get_session(c, sg_before, sizeof(sg_before)) == 0);
                char qreq[1024], reply[8192];
                snprintf(qreq, sizeof(qreq),
                         "{\"id\":1,\"method\":\"session.hello\",\"params\":{"
                         "\"client\":\"qreplay\",\"role\":\"controller\","
                         "\"protocol_version\":2,\"subscribe\":[]}}\n"
                         "{\"id\":2,\"method\":\"queue.set\",\"params\":{"
                         "\"indices\":[0],\"uids\":[\"%s\"],\"start\":0,"
                         "\"op_id\":\"rpc-qset-replay-1\","
                         "\"session_generation\":%s}}\n"
                         "{\"id\":3,\"method\":\"queue.set\",\"params\":{"
                         "\"indices\":[0],\"uids\":[\"%s\"],\"start\":0,"
                         "\"op_id\":\"rpc-qset-replay-1\","
                         "\"session_generation\":%s}}\n"
                         "{\"id\":4,\"method\":\"queue.set\",\"params\":{"
                         "\"indices\":[0],\"uids\":[\"%s\"],\"start\":0,"
                         "\"op_id\":\"rpc-qset-replay-new\","
                         "\"session_generation\":%s}}\n",
                         uid, sg_before, uid, sg_before, uid, sg_before);
                CHECK(raw_probe_lines(qreq, reply, sizeof(reply), 4) > 0);
                const char *r2 = strstr(reply, "\"id\":2");
                const char *r3 = strstr(reply, "\"id\":3");
                const char *r4 = strstr(reply, "\"id\":4");
                CHECK(r2 != NULL && strstr(r2, "\"result\"") != NULL);
                CHECK(r3 != NULL && strstr(r3, "\"result\"") != NULL);
                CHECK(r4 != NULL && strstr(r4, "\"STALE\"") != NULL);
                CHECK(get_session(c, sg_after, sizeof(sg_after)) == 0);
                CHECK(strcmp(sg_before, sg_after) != 0);
                /* Replay must not have bumped queue_epoch a second time. */
                char qreq2[1024];
                snprintf(qreq2, sizeof(qreq2),
                         "{\"id\":1,\"method\":\"session.hello\",\"params\":{"
                         "\"client\":\"qreplay2\",\"role\":\"controller\","
                         "\"protocol_version\":2,\"subscribe\":[]}}\n"
                         "{\"id\":2,\"method\":\"queue.set\",\"params\":{"
                         "\"indices\":[0],\"uids\":[\"%s\"],\"start\":0,"
                         "\"op_id\":\"rpc-qset-replay-1\","
                         "\"session_generation\":%s}}\n",
                         uid, sg_before);
                CHECK(raw_probe_lines(qreq2, reply, sizeof(reply), 2) > 0);
                CHECK(get_session(c, sg_after2, sizeof(sg_after2)) == 0);
                CHECK(strcmp(sg_after, sg_after2) == 0);
            }
        }
    }

    /* Events: the daemon pushes volume.changed after a client write. */
    g_volume_events = 0;
    CHECK(musicos_client_call(c, "volume.set", "{\"value\":50}", res, sizeof(res),
                              err, sizeof(err)) == 1);
    for (int i = 0; i < 40 && g_volume_events == 0; i++)
        musicos_client_pump(c, 50);
    CHECK(g_volume_events > 0);

    /* artwork.resolve decodes on the daemon side and returns a raw RGBA file
     * the shell can upload directly (no image library in the frontend). */
    {
        char png[256];
        snprintf(png, sizeof(png), "%s/cover.png", g_runtime);
        /* 16x16 all-blue PNG (same fixture the artwork test embeds). */
        static const unsigned char k_png[] = {
            0x89,0x50,0x4e,0x47,0x0d,0x0a,0x1a,0x0a,0x00,0x00,0x00,0x0d,
            0x49,0x48,0x44,0x52,0x00,0x00,0x00,0x10,0x00,0x00,0x00,0x10,
            0x08,0x02,0x00,0x00,0x00,0x90,0x91,0x68,0x36,0x00,0x00,0x00,
            0x09,0x70,0x48,0x59,0x73,0x00,0x00,0x00,0x01,0x00,0x00,0x00,
            0x01,0x00,0x4f,0x25,0xc4,0xd6,0x00,0x00,0x00,0x19,0x49,0x44,
            0x41,0x54,0x78,0x9c,0x63,0x64,0x60,0xf8,0xc7,0x40,0x0a,0x60,
            0x21,0x49,0xf5,0xa8,0x86,0x51,0x0d,0x43,0x4a,0x03,0x00,0x69,
            0x13,0x01,0x3c,0x8c,0x4f,0x74,0xe6,0x00,0x00,0x00,0x00,0x49,
            0x45,0x4e,0x44,0xae,0x42,0x60,0x82,
        };
        FILE *f = fopen(png, "wb");
        CHECK(f != NULL);
        if (f) {
            CHECK(fwrite(k_png, 1, sizeof(k_png), f) == sizeof(k_png));
            fclose(f);
        }
        char params[400];
        snprintf(params, sizeof(params), "{\"path\":\"%s\",\"max_side\":64}", png);
        CHECK(musicos_client_call(c, "artwork.resolve", params, res, sizeof(res),
                                  err, sizeof(err)) == 1);
        CHECK(strstr(res, "\"format\":\"argb8888\"") != NULL);
        char outfile[300] = "";
        const char *p = strstr(res, "\"path\":\"");
        if (p) {
            p += 8;
            const char *q = strchr(p, '"');
            if (q && (size_t)(q - p) < sizeof(outfile)) {
                memcpy(outfile, p, (size_t)(q - p));
                outfile[q - p] = 0;
            }
        }
        CHECK(outfile[0] != 0);
        struct stat st;
        CHECK(stat(outfile, &st) == 0);
        CHECK(st.st_size == 64 * 64 * 4);
        char res2[1024];
        CHECK(musicos_client_call(c, "artwork.resolve", params, res2,
                                  sizeof(res2), err, sizeof(err)) == 1);
        CHECK(strstr(res2, "\"cached\":1") != NULL);
        /* A track without cover art must fail cleanly, not crash the daemon. */
        CHECK(musicos_client_call(c, "artwork.resolve",
                                  "{\"path\":\"/no/such/track.flac\"}", res2,
                                  sizeof(res2), err, sizeof(err)) == 0);
        CHECK(strstr(err, "NOT_FOUND") != NULL);
    }

    /* system.info reports the daemon pid and the primary role. */
    CHECK(musicos_client_call(c, "system.info", NULL, res, sizeof(res), err,
                              sizeof(err)) == 1);
    {
        char want[32];
        snprintf(want, sizeof(want), "\"pid\":%d", (int)g_daemon_pid);
        CHECK(strstr(res, want) != NULL);
        CHECK(strstr(res, "\"primary\":1") != NULL);
    }

    /* daemon_instance is a 16-hex, non-zero identity in the session. */
    {
        char sg[192];
        CHECK(get_session(c, sg, sizeof(sg)) == 0);
        const char *i = strstr(sg, "\"daemon_instance\":\"");
        CHECK(i != NULL);
        if (i) {
            i += 19;
            CHECK(strlen(i) >= 16);
            CHECK(strncmp(i, "0000000000000000", 16) != 0);
        }
    }

    /* ADR-0103 P1: Web control plane + two-way webd RPC role isolation. */
    {
        CHECK(musicos_client_call(c, "web.get", NULL, res, sizeof(res), err,
                                  sizeof(err)) == 1);
        CHECK(strstr(res, "\"mode\":\"off\"") != NULL);
        CHECK(strstr(res, "\"high_security\":1") != NULL);

        /* Primary cannot invoke webd-only service callbacks. */
        CHECK(musicos_client_call(c, "web.lease", "{\"ttl_s\":30}", res,
                                  sizeof(res), err, sizeof(err)) == 0);
        CHECK(strstr(err, "ROLE_TAKEN") != NULL);

        /* Enable tunnel mode & start 8-digit pairing window. */
        CHECK(musicos_client_call(c, "web.set_mode", "{\"mode\":\"tunnel\"}",
                                  res, sizeof(res), err, sizeof(err)) == 1);
        CHECK(strstr(res, "\"mode\":\"tunnel\"") != NULL);
        CHECK(musicos_client_call(c, "web.pair_start", NULL, res, sizeof(res),
                                  err, sizeof(err)) == 1);
        CHECK(strstr(res, "\"pair_active\":1") != NULL);

        /* Dedicated `webd` role: allowlisted callbacks succeed, privileged
         * system/management methods are strictly denied with ROLE_TAKEN. */
        char reply[4096];
        const char *webd_probe =
            "{\"id\":1,\"method\":\"session.hello\",\"params\":{"
            "\"client\":\"musicos-webd\",\"role\":\"webd\","
            "\"protocol_version\":2,\"subscribe\":[\"web.*\"]}}\n"
            "{\"id\":2,\"method\":\"system.shutdown\",\"params\":{\"reboot\":1}}\n"
            "{\"id\":3,\"method\":\"web.set_mode\",\"params\":{\"mode\":\"lan\"}}\n"
            "{\"id\":4,\"method\":\"web.confirm_decide\",\"params\":{\"approved\":true}}\n"
            "{\"id\":5,\"method\":\"web.lease\",\"params\":{\"ttl_s\":30}}\n"
            "{\"id\":6,\"method\":\"web.confirm_request\",\"params\":{"
            "\"confirm_id\":\"cid-test-1\",\"kind\":\"agent\","
            "\"name\":\"Codex\",\"scopes\":\"read,write\",\"code\":\"12345678\","
            "\"source\":\"Firefox\",\"ttl_s\":60}}\n"
            "{\"id\":7,\"method\":\"web.quiesce_ack\",\"params\":{\"quiesce_id\":1}}\n";
        CHECK(raw_probe_lines(webd_probe, reply, sizeof(reply), 7) > 0);
        CHECK(strstr(reply, "\"id\":1,\"result\"") != NULL);
        CHECK(strstr(reply, "\"id\":2,\"error\":{\"code\":\"ROLE_TAKEN\"") != NULL);
        CHECK(strstr(reply, "\"id\":3,\"error\":{\"code\":\"ROLE_TAKEN\"") != NULL);
        CHECK(strstr(reply, "\"id\":4,\"error\":{\"code\":\"ROLE_TAKEN\"") != NULL);
        CHECK(strstr(reply, "\"id\":5,\"result\":{\"ok\":true,\"lease_active\":1") != NULL);
        CHECK(strstr(reply, "\"id\":6,\"result\":{\"ok\":true,\"confirm_id\":\"cid-test-1\"}") != NULL);
        CHECK(strstr(reply, "\"id\":7,\"result\":{\"ok\":true,\"quiesce_id\":1}") != NULL);

        /* Primary decides the pending confirmation cleanly. */
        CHECK(musicos_client_call(c, "web.confirm_decide",
                                  "{\"confirm_id\":\"cid-test-1\",\"approved\":true}",
                                  res, sizeof(res), err, sizeof(err)) == 1);
        CHECK(strstr(res, "\"decision\":\"approved\"") != NULL);

        /* RFC-0008: only webd names the sync apps; only the UI asks for one. */
        CHECK(musicos_client_call(c, "web.sync_hosts", "{\"hosts\":[]}", res,
                                  sizeof(res), err, sizeof(err)) == 0);
        CHECK(strstr(err, "ROLE_TAKEN") != NULL);
        CHECK(musicos_client_call(c, "web.sync_request",
                                  "{\"action\":\"again\"}", res, sizeof(res),
                                  err, sizeof(err)) == 0);
        CHECK(strstr(err, "BAD_PARAMS") != NULL);
        const char *sync_probe =
            "{\"id\":1,\"method\":\"session.hello\",\"params\":{"
            "\"client\":\"musicos-webd\",\"role\":\"webd\","
            "\"protocol_version\":2,\"subscribe\":[]}}\n"
            "{\"id\":2,\"method\":\"web.sync_hosts\",\"params\":{\"hosts\":["
            "{\"id\":\"h1\",\"name\":\"Mac \\\"A\\\"\",\"ready\":1},"
            "{\"id\":\"h2\",\"name\":\"Old\",\"expired\":1,\"last_seen\":99}],"
            "\"request\":{\"host_id\":\"h1\",\"state\":\"syncing\","
            "\"done\":2,\"total\":5}}}\n"
            "{\"id\":3,\"method\":\"web.sync_hosts\",\"params\":{\"hosts\":["
            "{\"id\":\"\",\"name\":\"x\"}]}}\n"
            "{\"id\":4,\"method\":\"web.sync_hosts\",\"params\":{\"hosts\":[],"
            "\"request\":{\"state\":\"bogus\"}}}\n"
            "{\"id\":5,\"method\":\"web.sync_request\",\"params\":{"
            "\"action\":\"start\",\"host_id\":\"h1\"}}\n";
        CHECK(raw_probe_lines(sync_probe, reply, sizeof(reply), 5) > 0);
        CHECK(strstr(reply, "\"id\":2,\"result\":{\"ok\":true") != NULL);
        CHECK(strstr(reply, "\"id\":3,\"error\":{\"code\":\"BAD_PARAMS\"") != NULL);
        CHECK(strstr(reply, "\"id\":4,\"error\":{\"code\":\"BAD_PARAMS\"") != NULL);
        CHECK(strstr(reply, "\"id\":5,\"error\":{\"code\":\"ROLE_TAKEN\"") != NULL);
        /* The refused lists left the good one in place. */
        CHECK(musicos_client_call(c, "web.get", NULL, res, sizeof(res), err,
                                  sizeof(err)) == 1);
        CHECK(strstr(res, "\"name\":\"Mac \\\"A\\\"\",\"ready\":1") != NULL);
        CHECK(strstr(res, "\"id\":\"h2\"") != NULL);
        CHECK(strstr(res, "\"state\":\"syncing\"") != NULL);

        /* Turn off cleanly so no child webd lingers. */
        CHECK(musicos_client_call(c, "web.set_mode", "{\"mode\":\"off\"}",
                                  res, sizeof(res), err, sizeof(err)) == 1);

        /* Revoke All with the service off: musicosd deletes the approvals. */
        char dir[600], file[640];
        snprintf(dir, sizeof(dir), "%s", g_dbpath);  /* config sits beside it */
        char *slash = strrchr(dir, '/');
        CHECK(slash != NULL);
        if (slash) snprintf(slash, sizeof(dir) - (size_t)(slash - dir), "/web");
        (void)mkdir(dir, 0755);
        snprintf(file, sizeof(file), "%s/sessions.json", dir);
        FILE *sf = fopen(file, "w");
        CHECK(sf != NULL);
        if (sf) { fputs("{\"sessions\":[]}", sf); fclose(sf); }
        CHECK(musicos_client_call(c, "web.revoke_all", "{}", res, sizeof(res),
                                  err, sizeof(err)) == 1);
        CHECK(access(file, F_OK) != 0);
        /* Never claims success while they are still there. */
        CHECK(mkdir(file, 0755) == 0);
        CHECK(musicos_client_call(c, "web.revoke_all", "{}", res, sizeof(res),
                                  err, sizeof(err)) == 0);
        CHECK(strstr(err, "IO_ERROR") != NULL);
        (void)rmdir(file);
    }

    /* RFC-0003: interactive drop-in codec add-on confirmation guard. */
    {
        char tar_path[360], rem_path[360], inst_path[380];
        snprintf(tar_path, sizeof(tar_path), "%s/bluealsa.tar.gz", g_addon_dir);
        snprintf(rem_path, sizeof(rem_path), "%s/bluealsa.remove", g_addon_dir);
        snprintf(inst_path, sizeof(inst_path), "%s/bluealsa.tar.gz.installed", g_addon_dir);

        /* Initially nothing pending. */
        CHECK(musicos_client_call(c, "bt.get", NULL, res, sizeof(res), err,
                                  sizeof(err)) == 1);
        CHECK(strstr(res, "\"addon_pending\":\"none\"") != NULL);

        /* Drop an install archive: daemon detects via lstat() ONLY (must not
         * auto-execute S41bluealsa). */
        FILE *tf = fopen(tar_path, "wb");
        CHECK(tf != NULL);
        if (tf) {
            fprintf(tf, "dummy-tarball-payload");
            fclose(tf);
        }
        int detected = 0;
        for (int i = 0; i < 25; i++) {
            sleep_ms(100);
            if (musicos_client_call(c, "bt.get", NULL, res, sizeof(res), err,
                                    sizeof(err)) == 1 &&
                strstr(res, "\"addon_pending\":\"install\"") != NULL) {
                detected = 1;
                break;
            }
        }
        CHECK(detected == 1);
        CHECK(strstr(res, "\"addon_file\":\"bluealsa.tar.gz\"") != NULL);
        CHECK(strstr(res, "\"addon_size\":21") != NULL);
        struct stat st;
        CHECK(stat(g_addon_log, &st) != 0); /* script never executed before confirm */

        /* webd and observer roles must NEVER be allowed to confirm/install. */
        char reply[2048];
        const char *webd_addon =
            "{\"id\":1,\"method\":\"session.hello\",\"params\":{"
            "\"client\":\"musicos-webd\",\"role\":\"webd\","
            "\"protocol_version\":2,\"subscribe\":[]}}\n"
            "{\"id\":2,\"method\":\"bt.addon_decide\",\"params\":{"
            "\"action\":\"install\",\"confirm\":true}}\n";
        CHECK(raw_probe_lines(webd_addon, reply, sizeof(reply), 2) > 0);
        CHECK(strstr(reply, "\"id\":2,\"error\":{\"code\":\"ROLE_TAKEN\"") != NULL);

        const char *obs_addon =
            "{\"id\":1,\"method\":\"session.hello\",\"params\":{"
            "\"client\":\"obs\",\"role\":\"observer\","
            "\"protocol_version\":2,\"subscribe\":[]}}\n"
            "{\"id\":2,\"method\":\"bt.addon_decide\",\"params\":{"
            "\"action\":\"install\",\"confirm\":true}}\n";
        CHECK(raw_probe_lines(obs_addon, reply, sizeof(reply), 2) > 0);
        CHECK(strstr(reply, "\"id\":2,\"error\":{\"code\":\"ROLE_TAKEN\"") != NULL);

        /* Option 2: Cancel & Delete removes bluealsa.tar.gz without running script. */
        CHECK(musicos_client_call(c, "bt.addon_decide",
                                  "{\"action\":\"install\",\"confirm\":false}",
                                  res, sizeof(res), err, sizeof(err)) == 1);
        CHECK(strstr(res, "\"result\":\"discarded\"") != NULL);
        CHECK(lstat(tar_path, &st) != 0);
        CHECK(stat(g_addon_log, &st) != 0);

        /* Option 1: Confirmed install spawns apply-install and marks installed. */
        tf = fopen(tar_path, "wb");
        CHECK(tf != NULL);
        if (tf) { fprintf(tf, "confirmed-payload"); fclose(tf); }
        detected = 0;
        for (int i = 0; i < 25; i++) {
            sleep_ms(100);
            if (musicos_client_call(c, "bt.get", NULL, res, sizeof(res), err,
                                    sizeof(err)) == 1 &&
                strstr(res, "\"addon_pending\":\"install\"") != NULL) {
                detected = 1;
                break;
            }
        }
        CHECK(detected == 1);
        CHECK(musicos_client_call(c, "bt.addon_decide",
                                  "{\"action\":\"install\",\"confirm\":true}",
                                  res, sizeof(res), err, sizeof(err)) == 1);
        int installed = 0;
        for (int i = 0; i < 25; i++) {
            sleep_ms(100);
            if (musicos_client_call(c, "bt.get", NULL, res, sizeof(res), err,
                                    sizeof(err)) == 1 &&
                strstr(res, "\"addon_busy\":0") != NULL &&
                strstr(res, "\"addon_result\":\"installed\"") != NULL) {
                installed = 1;
                break;
            }
        }
        CHECK(installed == 1);
        CHECK(stat(inst_path, &st) == 0);

        /* Removal flag: Cancel & Delete removes flag without running apply-remove. */
        FILE *rf = fopen(rem_path, "wb");
        CHECK(rf != NULL);
        if (rf) fclose(rf);
        detected = 0;
        for (int i = 0; i < 25; i++) {
            sleep_ms(100);
            if (musicos_client_call(c, "bt.get", NULL, res, sizeof(res), err,
                                    sizeof(err)) == 1 &&
                strstr(res, "\"addon_pending\":\"remove\"") != NULL) {
                detected = 1;
                break;
            }
        }
        CHECK(detected == 1);
        CHECK(musicos_client_call(c, "bt.addon_decide",
                                  "{\"action\":\"remove\",\"confirm\":false}",
                                  res, sizeof(res), err, sizeof(err)) == 1);
        CHECK(lstat(rem_path, &st) != 0);

        /* Removal flag: Confirmed remove runs apply-remove and marks removed. */
        rf = fopen(rem_path, "wb");
        CHECK(rf != NULL);
        if (rf) fclose(rf);
        detected = 0;
        for (int i = 0; i < 25; i++) {
            sleep_ms(100);
            if (musicos_client_call(c, "bt.get", NULL, res, sizeof(res), err,
                                    sizeof(err)) == 1 &&
                strstr(res, "\"addon_pending\":\"remove\"") != NULL) {
                detected = 1;
                break;
            }
        }
        CHECK(detected == 1);
        CHECK(musicos_client_call(c, "bt.addon_decide",
                                  "{\"action\":\"remove\",\"confirm\":true}",
                                  res, sizeof(res), err, sizeof(err)) == 1);
        int removed = 0;
        for (int i = 0; i < 25; i++) {
            sleep_ms(100);
            if (musicos_client_call(c, "bt.get", NULL, res, sizeof(res), err,
                                    sizeof(err)) == 1 &&
                strstr(res, "\"addon_busy\":0") != NULL &&
                strstr(res, "\"addon_result\":\"removed\"") != NULL) {
                removed = 1;
                break;
            }
        }
        CHECK(removed == 1);
        CHECK(lstat(rem_path, &st) != 0);
    }

    musicos_client_close(c);
    stop_daemon();
    if (failures) {
        printf("rpc_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("rpc_test: OK (hello/snapshot/volume/settings/errors/events/artwork/info)\n");
    return 0;
}
