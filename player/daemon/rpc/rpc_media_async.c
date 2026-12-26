/* core/rpc_media_async.c - mount/unmount offload (spec E04, option A).
 *
 * The daemon never runs a slow mount syscall on its own thread.  It spawns
 * this same binary with --storage-helper, answers "pending", and keeps the
 * control plane alive.  The helper performs only the syscall; the daemon
 * remains the single writer that applies library/queue effects and the op_id
 * result when the child exits. */
#define _GNU_SOURCE
#include "daemon/rpc/rpc_internal.h"
#include "daemon/audio/audio.h"
#include "daemon/core/queue.h"
#include "daemon/library/library.h"
#include "shared/pathcfg.h"
#include "daemon/storage/storage.h"
#include "daemon/web/backend.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

typedef struct {
    pid_t pid;
    int fd;
    char method[32];
    char op[40];
    int ums_on;
    char buf[1024];
    size_t len;
} MediaJob;

static MediaJob g_job;

int rpc_media_ums_on(const JsonVal *params) {
    const JsonVal *v = params ? json_get(params, "on") : NULL;
    if (!v || (v->type != JSON_BOOL && v->type != JSON_NUM)) return -1;
    return v->type == JSON_BOOL ? (v->bval ? 1 : 0) : (v->num != 0);
}

void rpc_media_error(int sr, const char **code, const char **msg) {
    *code = "IO_ERROR";
    *msg = "storage helper failed";
    if (sr == -1) { *code = "BUSY"; *msg = "a storage operation is pending"; }
    else if (sr == -2) { *code = "BUSY"; *msg = "USB mass storage is active"; }
    else if (sr == -3) { *code = "NOT_FOUND"; *msg = "no card inserted"; }
    else if (sr == -4) { *code = "BUSY"; *msg = "library scan in progress"; }
    else if (sr == -7) { *code = "NOT_SUPPORTED"; *msg = "no USB gadget stack"; }
}

int rpc_media_slow(const char *method) {
    return method && (!strcmp(method, "storage.mount") ||
                      !strcmp(method, "storage.unmount") ||
                      !strcmp(method, "storage.ums"));
}

int rpc_media_async_busy(void) { return g_job.pid > 0; }

/* Child entry: argv[1] is --storage-helper, argv[2] the method. */
int storage_helper_main(const char *method) {
    /* The helper's stdout is the parent's result pipe: library/storage code
     * logs to stdout, so send those to stderr and keep one clean result line. */
    int out = dup(STDOUT_FILENO);
    if (out >= 0) (void)fcntl(out, F_SETFD, FD_CLOEXEC);
    (void)dup2(STDERR_FILENO, STDOUT_FILENO);
    const char *d = getenv("MUSICOS_STORAGE_HELPER_DELAY_MS");
    int delay_ms = d && *d ? atoi(d) : 0;
    /* Device-test hook: scripts/device-unattended-batch1.py injects a slow
     * helper by writing this file on the device.  /run/musicos is root-owned,
     * so only a process that could already ptrace the daemon can create it;
     * it stays in the production binary because the acceptance script runs
     * against the shipping image.  Prefer the env var for host tests. */
    if (!delay_ms) {
        FILE *df = fopen("/run/musicos/helper-delay", "re");
        if (df) {
            if (fscanf(df, "%d", &delay_ms) != 1) delay_ms = 0;
            fclose(df);
        }
    }
    if (delay_ms > 0) usleep((useconds_t)delay_ms * 1000);
    int ok = 0;
    char err[192] = "";
    if (!strcmp(method, "storage.mount")) {
        (void)storage_sd_mount();
        ok = storage_sd_mounted();
    } else if (!strcmp(method, "storage.unmount")) {
        ok = storage_sd_unmount() == 0 && !storage_sd_mounted();
    } else if (!strcmp(method, "ums-on")) {
        if (storage_sd_mounted())
            (void)storage_sd_unmount();
        ok = storage_ums_start(err, sizeof(err)) == 0;
        if (!ok) (void)storage_sd_mount();
    } else if (!strcmp(method, "ums-off")) {
        ok = storage_ums_stop(err, sizeof(err)) == 0;
        (void)storage_sd_mount();
    }
    if (out >= 0) {
        dprintf(out, "{\"ok\":%s,\"mounted\":%d,\"active\":%d,\"message\":\"%s\"}",
                ok ? "true" : "false", storage_sd_mounted() ? 1 : 0,
                storage_ums_active() ? 1 : 0, err);
        close(out);
    }
    return 0;
}

int rpc_media_async_start(RpcServer *srv, const char *method, const char *op,
                          int ums_on) {
    (void)srv;
    if (g_job.pid > 0) return -1;
    if (!rpc_media_slow(method)) return -1;
    if (!strcmp(method, "storage.ums")) {
        if (!storage_ums_supported()) return -7;
        if (ums_on && library_scanning()) return -4;
        if (ums_on) {
            /* Stop playback before handing off the card, but wait until the
             * helper actually unmounts/starts UMS before dropping the SD root
             * from SQLite so a busy unmount never wipes the library DB. */
            audio_stop();
        }
    } else if (!strcmp(method, "storage.mount")) {
        if (storage_ums_active()) return -2;
        if (!storage_sd_present()) return -3;
        if (library_scanning()) return -4;
    } else {
        if (storage_ums_active()) return -2;
        if (library_scanning()) return -4;
        audio_stop();
    }
    int fds[2];
    /* Non-blocking read: a wedged helper must not park the daemon in read(). */
    if (pipe2(fds, O_CLOEXEC | O_NONBLOCK) != 0) return -6;
    char exe[512];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n <= 0) { close(fds[0]); close(fds[1]); return -6; }
    exe[n] = 0;
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, fds[1], STDOUT_FILENO);
    posix_spawn_file_actions_addclose(&fa, fds[0]);
    posix_spawn_file_actions_addclose(&fa, fds[1]);
    const char *hm = !strcmp(method, "storage.ums")
                         ? (ums_on ? "ums-on" : "ums-off") : method;
    char *argv[] = { exe, "--storage-helper", (char *)hm, NULL };
    pid_t pid = -1;
    int rc = posix_spawn(&pid, exe, &fa, NULL, argv, environ);
    posix_spawn_file_actions_destroy(&fa);
    close(fds[1]);
    if (rc != 0) { close(fds[0]); return -6; }
    memset(&g_job, 0, sizeof(g_job));
    g_job.pid = pid;
    g_job.fd = fds[0];
    snprintf(g_job.method, sizeof(g_job.method), "%s", method);
    snprintf(g_job.op, sizeof(g_job.op), "%s", op);
    g_job.ums_on = ums_on;
    return 0;
}

void rpc_media_async_tick(RpcServer *srv) {
    if (g_job.pid <= 0) return;
    if (g_job.fd >= 0) {
        ssize_t r = read(g_job.fd, g_job.buf + g_job.len,
                         sizeof(g_job.buf) - g_job.len - 1);
        if (r > 0) g_job.len += (size_t)r;
        if (r == 0 || (r < 0 && errno != EAGAIN && errno != EINTR)) {
            close(g_job.fd);
            g_job.fd = -1;
        }
    }
    int st = 0;
    pid_t w = waitpid(g_job.pid, &st, WNOHANG);
    if (w == 0) return;
    if (g_job.fd >= 0) close(g_job.fd);
    g_job.buf[g_job.len] = 0;
    while (g_job.len > 0 &&
           (g_job.buf[g_job.len - 1] == '\n' || g_job.buf[g_job.len - 1] == '\r' ||
            g_job.buf[g_job.len - 1] == ' '))
        g_job.buf[--g_job.len] = 0;
    int ok = strstr(g_job.buf, "\"ok\":true") != NULL;
    const char *body = g_job.buf[0] ? g_job.buf : "{}";
    if (!strcmp(g_job.method, "storage.ums")) {
        if (ok) {
            if (g_job.ums_on) {
                (void)library_drop_root(music_sd_root());
            } else {
                library_rescan();
                web_backend_resume_storage();
            }
            rpc_web_emit_changed(srv);
            core_queue_reset(srv->core);
            rpc_server_notify_dirty(srv, CORE_DIRTY_QUEUE | CORE_DIRTY_STATUS);
            rpc_op_finish_ok(srv, g_job.op, body);
        } else {
            if (g_job.ums_on) {
                web_backend_resume_storage();
                rpc_web_emit_changed(srv);
            }
            if (g_job.ums_on && !storage_sd_mounted()) {
                (void)storage_sd_mount();
                if (!storage_sd_mounted()) {
                    (void)library_drop_root(music_sd_root());
                    core_queue_reset(srv->core);
                    rpc_server_notify_dirty(srv, CORE_DIRTY_QUEUE |
                                                 CORE_DIRTY_STATUS);
                }
            } else if (!g_job.ums_on && storage_sd_mounted()) {
                if (!library_scanning()) library_rescan();
            }
            rpc_op_finish_err(srv, g_job.op, "IO_ERROR", "UMS switch failed");
        }
    } else if (!strcmp(g_job.method, "storage.unmount")) {
        web_backend_resume_storage();
        rpc_web_emit_changed(srv);
        if (ok) {
            (void)library_drop_root(music_sd_root());
            core_queue_reset(srv->core);
            rpc_server_notify_dirty(srv, CORE_DIRTY_QUEUE | CORE_DIRTY_STATUS);
            rpc_op_finish_ok(srv, g_job.op, body);
        } else {
            if (!storage_sd_mounted()) {
                (void)storage_sd_mount();
                if (!storage_sd_mounted()) {
                    (void)library_drop_root(music_sd_root());
                    core_queue_reset(srv->core);
                    rpc_server_notify_dirty(srv, CORE_DIRTY_QUEUE |
                                                 CORE_DIRTY_STATUS);
                }
            }
            rpc_op_finish_err(srv, g_job.op, "IO_ERROR", "unmount failed");
        }
    } else if (ok) {
        library_rescan();
        rpc_op_finish_ok(srv, g_job.op, body);
    } else {
        rpc_op_finish_err(srv, g_job.op, "IO_ERROR", "mount failed");
    }
    char ev[128];
    snprintf(ev, sizeof(ev), "{\"op_id\":\"%s\",\"state\":\"%s\"}", g_job.op,
             ok ? "ok" : "error");
    rpc_server_emit(srv, "op.finished", ev);
    memset(&g_job, 0, sizeof(g_job));
    g_job.fd = -1;
    if (!WIFEXITED(st) && !WIFSIGNALED(st)) { /* unreachable, keeps st used */ }
}

int rpc_media_dispatch(RpcServer *srv, RpcClient *c, const char *method,
                       const JsonVal *params, const char *id,
                       const char *op) {
    if (!rpc_media_slow(method)) return 0;
    int ums_on = -1;
    if (!strcmp(method, "storage.ums")) {
        ums_on = rpc_media_ums_on(params);
        if (ums_on < 0) {
            rpc_client_send_error(srv, c, id, "BAD_PARAMS",
                                  "on must be a boolean");
            return 1;
        }
    }
    if (!strcmp(method, "storage.unmount") ||
        (!strcmp(method, "storage.ums") && ums_on == 1)) {
        web_backend_quiesce_sync(srv, 2000);
    }
    int sr = rpc_media_async_start(srv, method, op, ums_on);
    if (sr == 0) {
        char body[96];
        snprintf(body, sizeof(body), "{\"op_id\":\"%s\",\"pending\":true}", op);
        rpc_send_success(srv, c, id, body);
    } else {
        if (!strcmp(method, "storage.unmount") ||
            (!strcmp(method, "storage.ums") && ums_on == 1)) {
            web_backend_resume_storage();
            rpc_web_emit_changed(srv);
        }
        const char *code = NULL, *msg = NULL;
        rpc_media_error(sr, &code, &msg);
        rpc_op_finish_err(srv, op, code, msg);
        rpc_client_send_error(srv, c, id, code, msg);
    }
    return 1;
}
