/* musicosd_main.c - the headless daemon's entry point (ADR-0098 Phase 2).
 *
 *   musicosd [--socket PATH] [--tap NAME] [--no-session] [--no-audio]
 *            [--once] [--version]
 *
 * It never opens a display, never links LVGL and never draws: a frontend
 * (musicos-shell, or any third party) attaches to the socket.
 */
#define _GNU_SOURCE
#include "daemon/core/daemon.h"
#include "daemon/rpc/rpc_internal.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void on_signal(int sig) { daemon_request_stop(sig); }

static void usage(FILE *out) {
    fprintf(out,
            "usage: musicosd [--socket PATH] [--tap NAME] [--no-session]\n"
            "                [--no-audio] [--idle-scale PCT] [--once]\n"
            "                [--version]\n");
}

int main(int argc, char **argv) {
    if (argc >= 3 && !strcmp(argv[1], "--storage-helper"))
        return storage_helper_main(argv[2]);
    DaemonOptions opt;
    memset(&opt, 0, sizeof(opt));
    int once = 0;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "--socket") && i + 1 < argc) {
            opt.socket_path = argv[++i];
        } else if (!strcmp(a, "--tap") && i + 1 < argc) {
            opt.tap_name = argv[++i];
        } else if (!strcmp(a, "--no-session")) {
            opt.no_session = 1;
        } else if (!strcmp(a, "--no-audio")) {
            opt.no_audio = 1;
        } else if (!strcmp(a, "--idle-scale") && i + 1 < argc) {
            opt.idle_scale = atoi(argv[++i]);
        } else if (!strcmp(a, "--once")) {
            once = 1;
        } else if (!strcmp(a, "--version")) {
            printf("musicosd %d\n", 1);
            return 0;
        } else if (!strcmp(a, "--help") || !strcmp(a, "-h")) {
            usage(stdout);
            return 0;
        } else {
            fprintf(stderr, "musicosd: unknown argument %s\n", a);
            usage(stderr);
            return 2;
        }
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGPIPE, SIG_IGN);

    MusicosDaemon *d = daemon_start(&opt);
    if (!d) return 1;
    if (once) {
        daemon_tick_once(d);
        daemon_stop(d);
        return 0;
    }
    while (!daemon_stop_requested()) daemon_poll(d, 100);
    daemon_stop(d);
    return 0;
}
