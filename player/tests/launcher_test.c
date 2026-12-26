/* launcher_test.c - crash-restart / fallback / SIGUSR1 contract of
 * musicos-launcher (ADR-0098 D1), with the real daemon running beside it.
 *
 * The frontends are tiny shell scripts (one crashes immediately, one idles),
 * so the test exercises exactly the fork/exec/waitpid/kill behaviour the
 * device build relies on, without needing LVGL.
 *
 *   make launcher-test
 */
#define _GNU_SOURCE
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int failures;
#define CHECK(c) do { if (!(c)) { \
    printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } \
} while (0)

static char g_dir[256];
static char g_log[320];
static pid_t g_daemon = -1;
static pid_t g_launcher = -1;

static void sleep_ms(int ms) {
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

static void write_script(const char *path, const char *body) {
    FILE *f = fopen(path, "w");
    if (!f) return;
    fputs("#!/bin/sh\n", f);
    fputs(body, f);
    fclose(f);
    chmod(path, 0755);
}

static void kill_wait(pid_t pid) {
    if (pid <= 0) return;
    kill(pid, SIGTERM);
    for (int i = 0; i < 50; i++) {
        if (waitpid(pid, NULL, WNOHANG) == pid) return;
        sleep_ms(20);
    }
    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);
}

/* Read the launcher log (it redirects its stderr there). */
static int log_contains(const char *needle) {
    FILE *f = fopen(g_log, "r");
    if (!f) return 0;
    char buf[8192];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = 0;
    return strstr(buf, needle) != NULL;
}

static int wait_log(const char *needle, int timeout_ms) {
    for (int waited = 0; waited < timeout_ms; waited += 50) {
        if (log_contains(needle)) return 1;
        sleep_ms(50);
    }
    return 0;
}

int main(void) {
    snprintf(g_dir, sizeof(g_dir), "/tmp/musicos-launcher-test-%u",
             (unsigned)getpid());
    mkdir(g_dir, 0700);
    snprintf(g_log, sizeof(g_log), "%s/launcher.log", g_dir);

    char sock[300], crash[300], ok[300], daemon_log[320];
    char idle2[300], unreg[300], broken[300], target[320], manifest[320];
    snprintf(sock, sizeof(sock), "%s/core.sock", g_dir);
    snprintf(crash, sizeof(crash), "%s/frontend-crash.sh", g_dir);
    snprintf(ok, sizeof(ok), "%s/frontend-ok.sh", g_dir);
    snprintf(idle2, sizeof(idle2), "%s/frontend-idle2.sh", g_dir);
    snprintf(unreg, sizeof(unreg), "%s/frontend-unreg.sh", g_dir);
    snprintf(broken, sizeof(broken), "%s/frontend-missing.sh", g_dir);
    snprintf(target, sizeof(target), "%s/frontend.target", g_dir);
    snprintf(manifest, sizeof(manifest), "%s/frontends.json", g_dir);
    snprintf(daemon_log, sizeof(daemon_log), "%s/daemon.log", g_dir);
    write_script(crash, "sleep 0.05\nexit 3\n");
    write_script(ok, "exec sleep 30\n");
    write_script(idle2, "exec sleep 30\n");
    write_script(unreg, "exec sleep 30\n");
    /* Manifest registers ok (default), crash, idle2, and broken (not on disk),
     * leaving unreg outside the manifest allowlist. */
    {
        FILE *mf = fopen(manifest, "w");
        CHECK(mf != NULL);
        if (mf) {
            fprintf(mf,
                    "{\"frontends\":["
                    "{\"id\":\"crash\",\"path\":\"%s\"},"
                    "{\"id\":\"ok\",\"path\":\"%s\"},"
                    "{\"id\":\"idle2\",\"path\":\"%s\"},"
                    "{\"id\":\"broken\",\"path\":\"%s\"}"
                    "],\"default\":\"ok\"}\n",
                    crash, ok, idle2, broken);
            fclose(mf);
        }
    }
    /* The launcher resolves frontends and switch requests via these paths. */
    setenv("MUSICOS_FRONTEND_TARGET", target, 1);
    setenv("MUSICOS_FRONTEND_MANIFEST", manifest, 1);

    /* Daemon on a private socket: the launcher must not disturb it. */
    g_daemon = fork();
    if (g_daemon == 0) {
        int fd = open(daemon_log, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (fd >= 0) { dup2(fd, 2); close(fd); }
        setenv("HOME", g_dir, 1);
        setenv("XDG_CONFIG_HOME", g_dir, 1);
        setenv("XDG_DATA_HOME", g_dir, 1);
        setenv("MUSICOS_DB_PATH", "/nonexistent/launcher.db", 1);
        execl("./musicosd-host", "musicosd-host", "--socket", sock,
              "--no-session", "--tap", "/musicos-launcher-test-tap",
              (char *)NULL);
        _exit(127);
    }
    for (int i = 0; i < 200; i++) {
        struct stat st;
        if (stat(sock, &st) == 0) break;
        sleep_ms(20);
    }

    /* Load from manifest (default="ok" promoted to slot 0).  Crash twice
     * (max-crashes=2) -> launcher falls back to default "ok". */
    g_launcher = fork();
    if (g_launcher == 0) {
        int fd = open(g_log, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (fd >= 0) { dup2(fd, 2); close(fd); }
        execl("./musicos-launcher", "musicos-launcher", "--socket", sock,
              "--max-crashes", "2", "--window", "10000", "--backoff", "20",
              (char *)NULL);
        _exit(127);
    }
    CHECK(wait_log("started", 5000));
    CHECK(wait_log("frontend-ok.sh", 5000));
    sleep_ms(200);
    /* The first frontend idles; SIGUSR1 switches to the crasher, which then
     * crashes twice and must be sent back to the built-in fallback. */
    kill(g_launcher, SIGUSR1);
    CHECK(wait_log("switching frontend", 5000));
    CHECK(wait_log("crash 1/2", 8000));
    CHECK(wait_log("falling back", 8000));

    /* An unregistered executable in frontend.target must be ignored. */
    {
        FILE *f = fopen(target, "w");
        CHECK(f != NULL);
        if (f) {
            fprintf(f, "%s\n", unreg);
            fclose(f);
        }
        CHECK(wait_log("ignoring unregistered frontend.target", 5000));
    }

    /* A registered frontend.target (by manifest id) is honoured while the
     * current frontend is healthy (2026-12-03 split review P1-06). */
    {
        FILE *f = fopen(target, "w");
        CHECK(f != NULL);
        if (f) {
            fprintf(f, "idle2\n");
            fclose(f);
        }
        CHECK(wait_log("frontend.target ->", 5000));
        CHECK(wait_log("frontend-idle2.sh", 5000));
    }

    /* Switching to a registered frontend whose binary cannot spawn must fall
     * back to the default frontend instead of spinning forever. */
    {
        FILE *f = fopen(target, "w");
        CHECK(f != NULL);
        if (f) {
            fprintf(f, "broken\n");
            fclose(f);
        }
        CHECK(wait_log("frontend-missing.sh", 5000));
        CHECK(wait_log("falling back to", 8000));
    }

    /* The daemon is untouched: it still answers on the socket. */
    {
        char cmd[512];
        snprintf(cmd, sizeof(cmd),
                 "MUSICOS_SOCK=%s ./musicos-ctl state.snapshot >/dev/null 2>&1",
                 sock);
        int rc = system(cmd);
        CHECK(rc == 0);
    }

    kill_wait(g_launcher);
    g_launcher = -1;
    kill_wait(g_daemon);
    g_daemon = -1;

    if (failures) {
        printf("launcher_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("launcher_test: OK (start/crash/fallback/SIGUSR1/target-file/daemon-untouched)\n");
    return 0;
}
