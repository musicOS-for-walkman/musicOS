#ifndef MUSICOS_HOST
#include "daemon/usbdac/uac_state.h"
#include "shared/fsutil.h"
#include "daemon/audio/audio.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifndef MUSICOS_HOST
#include <alsa/asoundlib.h>
#include <dirent.h>
#include <linux/netlink.h>
#include <math.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/types.h>
#include <sys/wait.h>
#endif


/* adb recovery guard                                                  */
/* ------------------------------------------------------------------ */

static const char *GUARD_SCRIPT =
    "#!/bin/sh\n"
    /* We spawn detached, so the pid the player sees belongs to the short-lived
     * intermediate child.  Publish the real pid for guard_stop() (F-02). */
    "echo $$ > /tmp/usbdac-guard.pid\n"
    "ACTIVE=/tmp/usbdac.active\n"
    "HB=/tmp/usbdac.guard.feed\n"
    "PIDFILE=/tmp/usbdac-guard.pid\n"
    "USB=/sys/class/android_usb/android0\n"
    "if [ -d /opt3/musicOS/data ]; then LOG=/opt3/musicOS/data/usbdac-guard.log; else LOG=/tmp/usbdac-guard.log; fi\n"
    "log() { echo \"$(date '+%Y-%m-%d %H:%M:%S') $*\" >> \"$LOG\" 2>/dev/null; }\n"
    "restore() {\n"
    /* The wedged player is exactly the one holding the lock, so "lock held"
     * cannot mean "stay away": only an *UMS* owner must be left alone (that
     * mode is serving files and is not the one that hung).  A usbdac owner is
     * the process we are about to recover from (2026-11-26 review P1-04). */
    "  if [ -x /usr/bin/usb-mode-busy ] && /usr/bin/usb-mode-busy; then\n"
    "    owner=$(/usr/bin/usb-mode-busy --owner 2>/dev/null)\n"
    "    if [ \"$owner\" = \"ums\" ]; then\n"
    "      log 'usb mode lock held by ums; leaving gadget alone'\n"
    "      return 0\n"
    "    fi\n"
    "    log \"usb mode lock held by '${owner:-unknown}'; recovering anyway\"\n"
    "  fi\n"
    "  log \"restore adb-only: $1\"\n"
    /* Snapshot the machine before touching the gadget: enable=0 runs
     * afunc_unbind -> snd_card_free() and blocks until the player has closed
     * its UAC2 PCMs, which is minutes when the player is the wedged one.
     * Backgrounded so the dump's phase 1 (dmesg, /proc, logs) is written
     * while the restore is still in flight. */
    "  [ -x /usr/bin/hang-dump ] && /usr/bin/hang-dump \"usbdac-$1\" >/dev/null 2>&1 &\n"
    "  echo 0 > \"$USB/enable\" 2>/dev/null\n"
    "  echo 054C > \"$USB/idVendor\" 2>/dev/null\n"
    "  echo 0B8B > \"$USB/idProduct\" 2>/dev/null\n"
    "  echo 0 > \"$USB/SelfPowered\" 2>/dev/null\n"
    "  echo 500 > \"$USB/MaxPower\" 2>/dev/null\n"
    "  echo adb > \"$USB/functions\" 2>/dev/null\n"
    "  echo 1 > \"$USB/enable\" 2>/dev/null\n"
    "  sleep 1\n"
    "  pidof adbd >/dev/null 2>&1 || /usr/bin/adbd >/dev/null 2>&1 &\n"
    "  log \"state=$(cat \"$USB/state\" 2>/dev/null) functions=$(cat \"$USB/functions\" 2>/dev/null)\"\n"
    "}\n"
    "rm -f \"$HB\"\n"
    "mkfifo \"$HB\" 2>/dev/null\n"
    "exec 3<>\"$HB\" 2>/dev/null\n"
    "idle=0\n"
    "while :; do\n"
    /* A FIFO line replaces the 2 s date/file-mtime poll: no subprocess work
     * while the stream is healthy. */
    "  if read -t 8 -r x <&3; then\n"
    "    idle=0\n"
    "    continue\n"
    "  fi\n"
    "  if [ ! -e \"$ACTIVE\" ]; then\n"
    "    idle=$((idle+1))\n"
    "    if [ $idle -gt 30 ]; then rm -f \"$PIDFILE\" \"$HB\"; exit 0; fi\n"
    "    sleep 2; continue\n"
    "  fi\n"
    "  restore 'heartbeat lost'\n"
    "  rm -f \"$ACTIVE\" \"$HB\" \"$PIDFILE\"\n"
    "  exit 0\n"
    "done\n";

static void guard_write_script(void) {
    int fd = open(UAC_GUARD, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0755);
    if (fd < 0) {
        uac_log("write guard: %s", strerror(errno));
        return;
    }
    size_t len = strlen(GUARD_SCRIPT);
    ssize_t n = write(fd, GUARD_SCRIPT, len);
    close(fd);
    chmod(UAC_GUARD, 0755);
    if (n != (ssize_t)len) uac_log("guard script short write");
}

static int pid_alive(pid_t pid) {
    if (pid <= 0) return 0;
    char path[64], status[256] = "";
    snprintf(path, sizeof(path), "/proc/%d/status", (int)pid);
    if (read_text(path, status, sizeof(status)) != 0) return 0;
    char *s = strstr(status, "State:");
    if (!s) return 1;
    s += 6;
    while (*s == ' ' || *s == '\t') s++;
    return *s != 'Z';
}

static pid_t guard_pid_read(void) {
    char buf[32] = "";
    if (read_text(UAC_GUARD_PID, buf, sizeof(buf)) != 0) return 0;
    return (pid_t)atoi(buf);
}

/* One long-lived guard per player.  It watches the marker + heartbeat, not a
 * PID: kill -0 succeeds for zombies and PIDs can be reused, and multiple
 * guards racing on the USB sysfs is exactly what we must avoid. */
void guard_ensure(void) {
    pid_t old = guard_pid_read();
    if (old > 0 && pid_alive(old)) {
        g.guard_pid = old;
        return;
    }
    unlink(UAC_GUARD_PID);
    guard_write_script();

    char *const argv[] = { (char *)"sh", (char *)UAC_GUARD, NULL };
    /* Detached: 0 = started.  The script publishes its own pid, which is what
     * guard_stop() signals (2026-11-26 review F-02). */
    if (proc_spawn("/bin/sh", argv, PROC_SPAWN_DETACH | PROC_SPAWN_QUIET) < 0) {
        uac_log("guard fork failed: %s", strerror(errno));
        return;
    }
    /* Give the script a moment to write the pidfile, then adopt it.  Start
     * from "unknown" so a stale g.guard_pid cannot short-circuit the poll. */
    g.guard_pid = 0;
    for (int i = 0; i < 20 && g.guard_pid <= 0; i++) {
        g.guard_pid = guard_pid_read();
        if (g.guard_pid <= 0) usleep(10000);
    }
    uac_log("guard pid=%d", (int)g.guard_pid);
}

void guard_stop(void) {
    unlink(UAC_MARKER);
    unlink(UAC_HEARTBEAT);
    unlink(UAC_GUARD_FEED);
    pid_t p = guard_pid_read();
    if (p > 0) kill(p, SIGTERM);
    unlink(UAC_GUARD_PID);
    if (p > 0) g.guard_pid = p;
}

void guard_reap(void) {
    if (g.guard_pid <= 0) return;
    int status = 0;
    pid_t r = waitpid(g.guard_pid, &status, WNOHANG);
    if (r == g.guard_pid) {
        g.guard_pid = 0;
        uac_log("guard exited status=%d", status);
    }
}

static void heartbeat_touch(void) {
    /* The regular file stays for usb-recover/hang-dump; the guard blocks on
     * a separate FIFO so it does not spawn date/sleep every 2 s. */
    write_runtime_text(UAC_HEARTBEAT, "1\n");
    int fd = open(UAC_GUARD_FEED, O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd >= 0) {
        ssize_t n = write(fd, "x\n", 2);
        (void)n;
        close(fd);
    }
    g.last_heartbeat = now_s();
}

static void heartbeat_poll(void) {
    if (now_s() - g.last_heartbeat < 1.0) return;
    heartbeat_touch();
    if (path_exists(UAC_MARKER)) guard_ensure();
    guard_reap();
}

static double g_maint_last_probe;
static double g_maint_last_log;

/* Runs on the non-RT maintenance thread.  All blocking sysfs/flash I/O used
 * by status and logs lives here; the RT worker only reads the cached values. */
void maint_tick(void) {
    double now = now_s();
    if (now - g_maint_last_probe >= 0.5) {
        g_maint_last_probe = now;
        int charging = read_charging();
        int configured = read_host_configured();
        int speed = configured ? read_usb_speed() : 0;
        int card = uac_card_present();
        pthread_mutex_lock(&g.mu);
        g.usb_charging = charging;
        g.usb_configured = configured;
        g.usb_speed_cached = speed;
        g.usb_card_present = card;
        pthread_mutex_unlock(&g.mu);
    }
    if (now - g_maint_last_log >= 10.0) {
        g_maint_last_log = now;
        int streaming = 0, rate = 0, level = 0, xrun = 0, data_mb = 0;
        pthread_mutex_lock(&g.mu);
        streaming = (g.st.state == USB_DAC_STREAMING);
        rate = g.st.rate;
        level = g.st.level;
        xrun = g.st.xrun;
        data_mb = g.st.data_mb;
        pthread_mutex_unlock(&g.mu);
        if (streaming)
            uac_log("stream data_mb=%d xrun=%d rate=%d level=%d",
                    data_mb, xrun, rate, level);
    }
}

static pthread_t g_hb_tid;
static int g_hb_started;
static int g_hb_stop;

static void *heartbeat_thread(void *arg) {
    (void)arg;
    struct sched_param sp;
    memset(&sp, 0, sizeof(sp));
    pthread_setschedparam(pthread_self(), SCHED_OTHER, &sp);
    while (!__atomic_load_n(&g_hb_stop, __ATOMIC_RELAXED)) {
        heartbeat_poll();
        maint_tick();
        usleep(200000);
    }
    return NULL;
}

int guard_heartbeat_start(void) {
    g_hb_stop = 0;
    g_maint_last_probe = 0.0;
    g_maint_last_log = 0.0;
    if (pthread_create(&g_hb_tid, NULL, heartbeat_thread, NULL) == 0) {
        g_hb_started = 1;
        return 0;
    }
    g_hb_started = 0;
    uac_log("heartbeat thread failed: %s", strerror(errno));
    return -1;
}

void guard_heartbeat_stop(void) {
    if (!g_hb_started) return;
    __atomic_store_n(&g_hb_stop, 1, __ATOMIC_RELEASE);
    pthread_join(g_hb_tid, NULL);
    g_hb_started = 0;
}

#endif /* !MUSICOS_HOST */
