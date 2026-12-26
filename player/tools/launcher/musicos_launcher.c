/* musicos_launcher.c - the minimal frontend supervisor (ADR-0098 D1/D5).
 *
 *   musicos-launcher [--socket PATH] [--frontend PATH]... [--max-crashes N]
 *                    [--window MS] [--backoff MS] [--ld-path PATH]
 *                    [--exit-on-clean]
 *
 * Runs one frontend at a time as a child, restarts it after a crash with a
 * small backoff, switches frontends on SIGUSR1, honours the
 * /run/musicos/frontend.target request written by musicosd (ADR-0098 D5) and
 * falls back to the first (built-in) frontend once a frontend keeps crashing.
 * It never links the core archive beyond fsutil, LVGL or an audio library: the
 * daemon keeps playing, and the launcher only ever touches fork/exec/kill/
 * waitpid.
 *
 * A frontend that exits with status 0 is assumed to have lost its session, not
 * to have shut the device down: the panel must never be left without a UI, so
 * it is restarted (not counted as a crash).  --exit-on-clean restores the old
 * behaviour - exit 0 - for host tests and desktop use.
 *
 * No wait for a child may hang the supervisor: waits are bounded or at least
 * interruptible, and a frontend that ignores SIGTERM is SIGKILLed after 2 s so
 * the next one can own /dev/fb0 and a fresh Mali EGL context (ADR-0098 D5).
 */
#define _GNU_SOURCE
#include <errno.h>
#include <signal.h>
#include <stdint.h>

#include "shared/wire/json.h"
#include "shared/fsutil.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define MAX_FRONTENDS 8
#define MAX_CRASH_MARKS 16
#define WAIT_POLL_MS 20        /* bounded wait: SIGTERM -> SIGKILL deadline */
#define WAIT_IDLE_POLL_MS 100  /* open-ended wait: keeps signals serviceable */
#define SWITCH_TIMEOUT_MS 2000 /* ADR-0098 D5 */
#define TARGET_PATH_MAX 511    /* one absolute path, no arguments */

typedef struct {
    const char *frontends[MAX_FRONTENDS];
    const char *ids[MAX_FRONTENDS];
    int count;
    const char *socket_path;
    const char *ld_path;
    int max_crashes;
    int window_ms;
    int backoff_ms;
    int exit_on_clean;
} LauncherOptions;

static volatile sig_atomic_t g_switch_requested;
static volatile sig_atomic_t g_stop_requested;

static void on_usr1(int sig) {
    (void)sig;
    g_switch_requested = 1;
}

static void on_term(int sig) {
    (void)sig;
    g_stop_requested = 1;
}

static uint32_t now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint32_t)((unsigned long long)ts.tv_sec * 1000u +
                      (unsigned long long)ts.tv_nsec / 1000000u);
}

static void sleep_ms(int ms) {
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

/* Wait for `pid`, polling so signals are serviced between checks.
 *
 * timeout_ms < 0 means "no deadline" (a frontend is expected to run forever),
 * but such a wait is still interruptible: it returns 2 once SIGTERM/SIGUSR1
 * arrived, so the main loop can act on it instead of blocking inside waitpid.
 * A bounded wait returns 0 when the deadline expired: SIGKILL is sent and the
 * child is reaped before returning, so the caller never starts a new frontend
 * while the old one still owns the panel.
 *
 * Returns 1 when the child exited on its own, 0 when it had to be killed,
 * 2 on a signal interrupt (child still alive), 3 when a frontend.target
 * request arrived (child still alive) and -1 when waitpid() failed.
 * *status_out receives the raw wait status whenever the child was reaped. */
static const char *frontend_target_path(void);

/* Returns 1 when a switch request file exists.  The idle wait polls this so a
 * `system.switch_frontend` request is honoured even when the current frontend
 * is healthy and never exits (2026-12-03 split review P1-06). */
static int frontend_target_pending(void) {
    return access(frontend_target_path(), F_OK) == 0;
}

static int wait_child(pid_t pid, int *status_out, int timeout_ms) {
    int st = 0;
    int waited = 0;
    for (;;) {
        pid_t got = waitpid(pid, &st, WNOHANG);
        if (got == pid) {
            if (status_out) *status_out = st;
            return 1;
        }
        if (got < 0) {
            if (errno == EINTR) continue;
            if (status_out) *status_out = 0;
            return -1;
        }
        if (timeout_ms < 0) {
            if (g_stop_requested || g_switch_requested) return 2;
            if (frontend_target_pending()) return 3;
            sleep_ms(WAIT_IDLE_POLL_MS);
            continue;
        }
        if (waited >= timeout_ms) break;
        sleep_ms(WAIT_POLL_MS);
        waited += WAIT_POLL_MS;
    }
    fprintf(stderr, "launcher: pid=%d still running after %d ms, SIGKILL\n",
            (int)pid, timeout_ms);
    kill(pid, SIGKILL);
    while (waitpid(pid, &st, 0) < 0) {
        if (errno != EINTR) {
            st = 0;
            break;
        }
    }
    if (status_out) *status_out = st;
    return 0;
}

/* Stop the supervised frontend and do not return before it is gone: the panel
 * and the Mali EGL context are exclusive, so the next frontend must not start
 * while the previous one still holds them (ADR-0098 D5). */
static void stop_child(pid_t pid) {
    int st = 0;
    kill(pid, SIGTERM);
    wait_child(pid, &st, SWITCH_TIMEOUT_MS);
}

/* ADR-0098 D5: musicosd atomically drops the requested frontend path into
 * /run/musicos/frontend.target and then pokes the launcher with SIGUSR1.  The
 * file is a one-shot request - it is deleted as soon as it is read, so an old
 * switch is never replayed.  Manifest discovery is deliberately out of scope
 * here: the file must name the executable itself. */
static const char *frontend_target_path(void) {
    const char *env = getenv("MUSICOS_FRONTEND_TARGET");
    return (env && *env) ? env : "/run/musicos/frontend.target";
}

/* Resolve `req` (manifest id or exact registered path) against the launcher's
 * trusted frontend list.  Returns matching index or -1 if unregistered. */
static int find_registered_frontend(const LauncherOptions *o, const char *req) {
    if (!o || !req || !req[0]) return -1;
    for (int i = 0; i < o->count; i++) {
        if (o->ids[i] && o->ids[i][0] && !strcmp(o->ids[i], req)) return i;
        if (o->frontends[i] && !strcmp(o->frontends[i], req)) return i;
    }
    return -1;
}

/* Read the first line of the target file, delete it (one-shot), and validate
 * it against the launcher's registered frontends.  Returns 1 with *idx_out set
 * and the canonical path in `out`, 0 when there is nothing valid to apply. */
static int take_frontend_target(const LauncherOptions *o, char *out,
                                size_t cap, int *idx_out) {
    const char *file = frontend_target_path();
    int got = fsutil_read_text(file, out, cap);
    if (got < 0) return 0;   /* no request file */
    unlink(file);            /* one-shot, even if the body was blank */
    if (got == 0) return 0;
    char *nl = strchr(out, '\n');   /* only the first line is the target */
    if (nl) *nl = 0;
    size_t n = strlen(out);
    while (n > 0 &&
           (out[n - 1] == '\r' || out[n - 1] == ' ' || out[n - 1] == '\t'))
        out[--n] = 0;
    if (n == 0) return 0;
    if (n > TARGET_PATH_MAX) {
        fprintf(stderr, "launcher: ignoring oversized frontend.target\n");
        return 0;
    }
    int idx = find_registered_frontend(o, out);
    if (idx < 0) {
        fprintf(stderr, "launcher: ignoring unregistered frontend.target \"%s\"\n",
                out);
        return 0;
    }
    snprintf(out, cap, "%s", o->frontends[idx]);
    if (idx_out) *idx_out = idx;
    fprintf(stderr, "launcher: frontend.target -> %s\n", out);
    return 1;
}

static int spawn_frontend(const LauncherOptions *o, const char *path,
                          pid_t *out_pid) {
    /* The child inherits this process's environment, so the socket and the
     * runtime library path are installed here (and restored afterwards, so a
     * later switch does not leak the previous frontend's setup). */
    char *old_sock = o->socket_path ? strdup(getenv("MUSICOS_SOCK")
                                                 ? getenv("MUSICOS_SOCK") : "")
                                    : NULL;
    char *old_ld = o->ld_path ? strdup(getenv("LD_LIBRARY_PATH")
                                           ? getenv("LD_LIBRARY_PATH") : "")
                              : NULL;
    if (o->socket_path) setenv("MUSICOS_SOCK", o->socket_path, 1);
    if (o->ld_path && *o->ld_path) setenv("LD_LIBRARY_PATH", o->ld_path, 1);
    char *const argv[] = { (char *)path, NULL };
    /* Inherit the launcher's stdio: S91musicos-ui points it at shell.log, and
     * a hung frontend used to leave no trace at all. */
    pid_t pid = proc_spawn(path, argv, 0);
    if (o->socket_path) {
        if (old_sock && *old_sock) setenv("MUSICOS_SOCK", old_sock, 1);
        else unsetenv("MUSICOS_SOCK");
    }
    if (o->ld_path) {
        if (old_ld && *old_ld) setenv("LD_LIBRARY_PATH", old_ld, 1);
        else unsetenv("LD_LIBRARY_PATH");
    }
    free(old_sock);
    free(old_ld);
    if (pid <= 0) return -1;
    *out_pid = pid;
    return 0;
}

/* Drop crash marks older than the window; returns how many are left. */
static int prune_marks(uint32_t *marks, int n, uint32_t window_ms,
                       uint32_t now) {
    int keep = 0;
    for (int i = 0; i < n; i++)
        if (now - marks[i] <= (uint32_t)window_ms) marks[keep++] = marks[i];
    return keep;
}

/* ADR-0098 D5: frontends are discovered from a manifest, not hardcoded.  The
 * file lists them in preference order; an unreadable or malformed manifest
 * falls back to the built-in default so the device always has a frontend. */
static void load_manifest_frontends(LauncherOptions *o) {
    const char *path = getenv("MUSICOS_FRONTEND_MANIFEST");
    if (!path || !*path) path = "/etc/musicos/frontends.json";
    static char text[4096];
    FILE *f = fopen(path, "re");
    if (!f) {
        fprintf(stderr, "launcher: no manifest at %s, using built-in frontend\n",
                path);
        o->ids[o->count] = "shell";
        o->frontends[o->count++] = "/usr/bin/musicos-shell";
        return;
    }
    size_t n = fread(text, 1, sizeof(text) - 1, f);
    fclose(f);
    text[n] = 0;
    static JsonVal nodes[512];
    JsonVal *root = json_parse(text, n, nodes, 512);
    const JsonVal *list = root ? json_get(root, "frontends") : NULL;
    if (!list || list->type != JSON_ARR) {
        fprintf(stderr, "launcher: manifest %s is invalid, using built-in\n",
                path);
        o->ids[o->count] = "shell";
        o->frontends[o->count++] = "/usr/bin/musicos-shell";
        return;
    }
    /* The paths and ids outlive this function, so keep them in static pools. */
    static char pool[MAX_FRONTENDS][512];
    static char id_pool[MAX_FRONTENDS][64];
    for (const JsonVal *v = list->child; v && o->count < MAX_FRONTENDS;
         v = v->next) {
        char candidate[512];
        if (!json_str_to(json_get(v, "path"), candidate, sizeof(candidate)))
            continue;
        if (candidate[0] != '/' || strlen(candidate) >= sizeof(pool[0]))
            continue;
        id_pool[o->count][0] = 0;
        (void)json_str_to(json_get(v, "id"), id_pool[o->count],
                          sizeof(id_pool[0]));
        snprintf(pool[o->count], sizeof(pool[0]), "%s", candidate);
        o->ids[o->count] = id_pool[o->count];
        o->frontends[o->count] = pool[o->count];
        o->count++;
    }
    if (o->count == 0) {
        fprintf(stderr, "launcher: manifest %s lists no usable frontend\n", path);
        o->ids[o->count] = "shell";
        o->frontends[o->count++] = "/usr/bin/musicos-shell";
        return;
    }
    char def_id[64] = "";
    if (json_str_to(json_get(root, "default"), def_id, sizeof(def_id)) &&
        def_id[0]) {
        for (int i = 1; i < o->count; i++) {
            if (o->ids[i] && !strcmp(o->ids[i], def_id)) {
                const char *tp = o->frontends[0];
                const char *ti = o->ids[0];
                o->frontends[0] = o->frontends[i];
                o->ids[0] = o->ids[i];
                o->frontends[i] = tp;
                o->ids[i] = ti;
                break;
            }
        }
    }
    fprintf(stderr, "launcher: %d frontend(s) from %s (default %s)\n", o->count,
            path, o->frontends[0]);
}

static void usage(FILE *out) {
    fprintf(out,
            "usage: musicos-launcher [--socket PATH] [--frontend PATH]...\n"
            "                        [--max-crashes N] [--window MS]\n"
            "                        [--backoff MS] [--ld-path PATH]\n"
            "                        [--exit-on-clean]\n");
}

int main(int argc, char **argv) {
    LauncherOptions o;
    memset(&o, 0, sizeof(o));
    o.max_crashes = 3;
    o.window_ms = 60000;
    o.backoff_ms = 200;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "--frontend") && i + 1 < argc) {
            if (o.count >= MAX_FRONTENDS) {
                fprintf(stderr, "launcher: too many frontends\n");
                return 2;
            }
            o.frontends[o.count++] = argv[++i];
        } else if (!strcmp(a, "--socket") && i + 1 < argc) {
            o.socket_path = argv[++i];
        } else if (!strcmp(a, "--ld-path") && i + 1 < argc) {
            o.ld_path = argv[++i];
        } else if (!strcmp(a, "--max-crashes") && i + 1 < argc) {
            o.max_crashes = atoi(argv[++i]);
        } else if (!strcmp(a, "--window") && i + 1 < argc) {
            o.window_ms = atoi(argv[++i]);
        } else if (!strcmp(a, "--backoff") && i + 1 < argc) {
            o.backoff_ms = atoi(argv[++i]);
        } else if (!strcmp(a, "--exit-on-clean")) {
            o.exit_on_clean = 1;
        } else if (!strcmp(a, "--help") || !strcmp(a, "-h")) {
            usage(stdout);
            return 0;
        } else {
            fprintf(stderr, "launcher: unknown argument %s\n", a);
            usage(stderr);
            return 2;
        }
    }
    if (o.count == 0) load_manifest_frontends(&o);

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_usr1;
    sigaction(SIGUSR1, &sa, NULL);
    sa.sa_handler = on_term;
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);
    signal(SIGCHLD, SIG_DFL);

    uint32_t marks[MAX_CRASH_MARKS];
    int mark_count = 0;
    int index = 0;
    const char *cur_path = o.frontends[0];
    char target_read[TARGET_PATH_MAX + 2];
    char target_apply[TARGET_PATH_MAX + 2];
    int child_alive = 0;
    pid_t pid = 0;

    for (;;) {
        if (g_stop_requested) break;

        /* A frontend.target request wins over the SIGUSR1 round-robin: the
         * daemon has already picked the exact frontend it wants. */
        int target_idx = -1;
        int have_target =
            take_frontend_target(&o, target_read, sizeof(target_read),
                                 &target_idx);
        if (have_target) g_switch_requested = 0;

        if (have_target && strcmp(target_read, cur_path) != 0) {
            fprintf(stderr, "launcher: switching from %s to %s\n", cur_path,
                    target_read);
            if (child_alive) {
                stop_child(pid);
                child_alive = 0;
            }
            snprintf(target_apply, sizeof(target_apply), "%s", target_read);
            cur_path = target_apply;
            index = target_idx;
            mark_count = 0;
        } else if (g_switch_requested && child_alive) {
            g_switch_requested = 0;
            fprintf(stderr, "launcher: SIGUSR1, switching frontend\n");
            stop_child(pid);
            child_alive = 0;
            index = (index + 1) % o.count;
            cur_path = o.frontends[index];
            mark_count = 0;
        }

        if (!child_alive) {
            if (spawn_frontend(&o, cur_path, &pid) != 0) {
                uint32_t now = now_ms();
                fprintf(stderr, "launcher: cannot spawn %s\n", cur_path);
                if (mark_count < MAX_CRASH_MARKS) marks[mark_count++] = now;
                mark_count = prune_marks(marks, mark_count, o.window_ms, now);
                fprintf(stderr, "launcher: crash %d/%d within %d ms\n",
                        mark_count, o.max_crashes, o.window_ms);
                if (mark_count >= o.max_crashes) {
                    int next = index == 0 ? (o.count > 1 ? 1 : 0) : 0;
                    if (next != index)
                        fprintf(stderr, "launcher: falling back to %s\n",
                                o.frontends[next]);
                    else
                        fprintf(stderr, "launcher: fallback frontend cannot spawn\n");
                    index = next;
                    cur_path = o.frontends[index];
                    mark_count = 0;
                }
                sleep_ms(o.backoff_ms);
                continue;
            }
            child_alive = 1;
            fprintf(stderr, "launcher: started %s pid=%d\n", cur_path,
                    (int)pid);
        }

        /* Open-ended wait: a healthy frontend never exits.  It still returns
         * on SIGUSR1/SIGTERM, so a switch or shutdown is never delayed. */
        int status = 0;
        int r = wait_child(pid, &status, -1);
        if (r == 2 || r == 3) continue;    /* handled at the top of the loop */
        child_alive = 0;
        if (r < 0) break;                  /* waitpid failed: stop supervising */
        if (g_stop_requested) break;

        if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
            if (o.exit_on_clean) {
                fprintf(stderr, "launcher: frontend exited cleanly, exiting\n");
                return 0;
            }
            /* No UI left on the panel: restart, but do not count it as a
             * crash, so a frontend that exits 0 on an idle timeout cannot
             * trip the max_crashes fallback. */
            fprintf(stderr, "launcher: frontend %s exited cleanly, restarting\n",
                    cur_path);
            sleep_ms(o.backoff_ms);
            continue;
        }
        uint32_t now = now_ms();
        int crashed = WIFSIGNALED(status) ? 128 + WTERMSIG(status)
                                          : WEXITSTATUS(status);
        fprintf(stderr, "launcher: frontend %s exited status=%d\n", cur_path,
                crashed);
        if (mark_count < MAX_CRASH_MARKS) marks[mark_count++] = now;
        mark_count = prune_marks(marks, mark_count, o.window_ms, now);
        fprintf(stderr, "launcher: crash %d/%d within %d ms\n", mark_count,
                o.max_crashes, o.window_ms);

        if (mark_count >= o.max_crashes) {
            /* Repeated crashes: do not hammer the same frontend.  Prefer the
             * first (built-in) one; if that is the one crashing, try the next
             * candidate once, so a broken third-party frontend cannot wedge
             * the session. */
            int next = index == 0 ? (o.count > 1 ? 1 : 0) : 0;
            if (next != index)
                fprintf(stderr, "launcher: falling back to %s\n",
                        o.frontends[next]);
            else
                fprintf(stderr, "launcher: fallback frontend is the one crashing\n");
            index = next;
            cur_path = o.frontends[index];
            mark_count = 0;
            sleep_ms(o.backoff_ms);
        } else {
            sleep_ms(o.backoff_ms);
        }
    }

    if (child_alive) {
        fprintf(stderr, "launcher: stopping frontend pid=%d\n", (int)pid);
        stop_child(pid);
    }
    return 0;
}
