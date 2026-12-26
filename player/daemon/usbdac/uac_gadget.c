#ifndef MUSICOS_HOST
#include "shared/fsutil.h"
#include "shared/log.h"
#include "daemon/usbdac/uac_state.h"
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


/* logging / small file helpers                                        */
/* ------------------------------------------------------------------ */

void uac_log(const char *fmt, ...) {
    char msg[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);

    LOG_I("usbdac", "%s\n", msg);
    log_append_file(UAC_LOG_PATH, UAC_LOG_MAX, msg);
}

int read_text(const char *path, char *buf, size_t n) {
    return fsutil_read_text(path, buf, n) >= 0 ? 0 : -1;
}

int write_text(const char *path, const char *value) {
    return fsutil_write_text(path, value);
}

int write_runtime_text(const char *path, const char *value) {
    if (!path || !value) return -1;
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return -1;
    size_t len = strlen(value);
    ssize_t n = write(fd, value, len);
    if (close(fd) != 0) return -1;
    return n == (ssize_t)len ? 0 : -1;
}

int path_exists(const char *path) {
    return access(path, F_OK) == 0;
}

double now_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

int stop_requested(void) {
    pthread_mutex_lock(&g.mu);
    int s = g.stop;
    pthread_mutex_unlock(&g.mu);
    return s;
}

int take_reconnect(void) {
    pthread_mutex_lock(&g.mu);
    int r = g.reconnect;
    g.reconnect = 0;
    pthread_mutex_unlock(&g.mu);
    return r;
}

void wake_worker(void) {
    if (g.wake[1] >= 0) {
        char b = 1;
        (void)!write(g.wake[1], &b, 1);
    }
}

int process_running(const char *name) {
    return fsutil_process_alive(name);
}

void ensure_adbd(void) {
    if (process_running("adbd")) return;
    uac_log("adbd missing, starting /usr/bin/adbd");
    char *const argv[] = { (char *)"adbd", NULL };
    if (proc_spawn("/usr/bin/adbd", argv,
                   PROC_SPAWN_DETACH | PROC_SPAWN_QUIET) < 0)
        uac_log("adbd spawn failed: %s", strerror(errno));
}

/* ------------------------------------------------------------------ */
/* USB gadget                                                          */
/* ------------------------------------------------------------------ */

int usb_read_attr(const char *attr, char *buf, size_t n) {
    char path[160];
    snprintf(path, sizeof(path), "%s/%s", USB_DIR, attr);
    return read_text(path, buf, n);
}

int usb_write_attr(const char *attr, const char *value) {
    char path[160];
    snprintf(path, sizeof(path), "%s/%s", USB_DIR, attr);
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0) {
        uac_log("write %s: %s", path, strerror(errno));
        return -1;
    }
    size_t len = strlen(value);
    ssize_t n = write(fd, value, len);
    close(fd);
    if (n != (ssize_t)len) {
        uac_log("write %s=%s: short write (%zd)", path, value, n);
        return -1;
    }
    return 0;
}

int usb_switch_uac(void) {
    if (!path_exists(USB_DIR)) {
        uac_log("android_usb sysfs missing");
        return -1;
    }
    int rc = 0;
    rc |= usb_write_attr("enable", "0");
    rc |= usb_write_attr("idVendor", "054C");
    rc |= usb_write_attr("idProduct", "0B8C");
    rc |= usb_write_attr("SelfPowered", "0");
    rc |= usb_write_attr("MaxPower", "500");
    rc |= usb_write_attr("functions", "audio_func,adb");
    rc |= usb_write_attr("enable", "1");

    char funcs[128] = "";
    (void)usb_read_attr("functions", funcs, sizeof(funcs));
    char state[32] = "";
    (void)usb_read_attr("state", state, sizeof(state));
    uac_log("switch uac: rc=%d functions=%s state=%s", rc, funcs, state);
    if (rc != 0 || !strstr(funcs, "audio_func")) return -1;
    return 0;
}

int usb_restore_adb(void) {
    if (!path_exists(USB_DIR)) return -1;
    int rc = 0;
    rc |= usb_write_attr("enable", "0");
    rc |= usb_write_attr("idVendor", "054C");
    rc |= usb_write_attr("idProduct", "0B8B");
    rc |= usb_write_attr("SelfPowered", "0");
    rc |= usb_write_attr("MaxPower", "500");
    rc |= usb_write_attr("functions", "adb");
    rc |= usb_write_attr("enable", "1");
    usleep(800000);
    char state[32] = "";
    char funcs[128] = "";
    (void)usb_read_attr("state", state, sizeof(state));
    (void)usb_read_attr("functions", funcs, sizeof(funcs));
    uac_log("restore adb: rc=%d functions=%s state=%s", rc, funcs, state);
    ensure_adbd();
    return (rc == 0 && strstr(funcs, "adb")) ? 0 : -1;
}

int read_host_configured(void) {
    char s[32] = "";
    if (usb_read_attr("state", s, sizeof(s)) != 0) return 0;
    return !strcmp(s, "CONFIGURED");
}

int read_usb_speed(void) {
    DIR *d = opendir("/sys/class/udc");
    if (!d) return 0;
    struct dirent *de;
    int speed = 0;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        char path[160], val[32] = "";
        snprintf(path, sizeof(path), "/sys/class/udc/%s/current_speed", de->d_name);
        if (read_text(path, val, sizeof(val)) != 0) continue;
        if (strstr(val, "high")) { speed = 2; break; }
        if (strstr(val, "full")) speed = 1;
    }
    closedir(d);
    return speed;
}

int read_charging(void) {
    char s[32] = "";
    if (read_text("/sys/class/power_supply/battery/status", s, sizeof(s)) != 0)
        return 0;
    return strstr(s, "Charging") || strstr(s, "Full");
}

int uac_card_present(void) {
    if (path_exists(UAC_CARD_SYSFS)) return 1;
    char cards[1024] = "";
    if (read_text("/proc/asound/cards", cards, sizeof(cards)) != 0) return 0;
    return strstr(cards, "UAC2_Gadget") != NULL;
}

int ensure_uac_node(void) {
    char dev[64] = "";
    if (read_text(UAC_NODE_SYSFS, dev, sizeof(dev)) != 0) return -1;
    unsigned major_nr = 0, minor_nr = 0;
    if (sscanf(dev, "%u:%u", &major_nr, &minor_nr) != 2) return -1;

    struct stat st;
    if (stat(UAC_NODE, &st) == 0 && S_ISCHR(st.st_mode) &&
        major(st.st_rdev) == major_nr && minor(st.st_rdev) == minor_nr) {
        return 0;
    }
    unlink(UAC_NODE);
    if (mknod(UAC_NODE, S_IFCHR | 0660, makedev(major_nr, minor_nr)) < 0) {
        uac_log("mknod %s %u:%u: %s", UAC_NODE, major_nr, minor_nr,
                strerror(errno));
        return -1;
    }
    chmod(UAC_NODE, 0660);
    uac_log("created %s %u:%u", UAC_NODE, major_nr, minor_nr);
    return 0;
}

/* -1 timeout, -2 cancelled, 0 ready. */
int wait_uac_card(int timeout_ms) {
    int loops = timeout_ms / 100;
    for (int i = 0; i < loops; i++) {
        if (stop_requested()) return -2;
        if (uac_card_present() && ensure_uac_node() == 0) return 0;
        usleep(100000);
    }
    return -1;
}

#endif /* !MUSICOS_HOST */
