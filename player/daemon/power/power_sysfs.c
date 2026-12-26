/* power_sysfs.c - the only file that touches NW-ZX300A power sysfs nodes.
 *
 * Backlight: /sys/class/leds/lcd-backlight/{brightness,max_brightness} (writes 0
 *   really turn the panel light off; verified 2026-10-26).
 * CPU: cpu1/online + cpu0/cpufreq/{scaling_min_freq,scaling_max_freq}; the
 *   original values are saved on the first apply and restored when the
 *   screen-off policy or player shutdown releases them.  The screen-on lock
 *   requests min == max == 1300000 (ADR-0069).
 * Wake lock: /sys/power/wake_lock + wake_unlock ("musicos_audio").
 * Shutdown: /sbin/poweroff|reboot -f (same as bootui), then reboot(2).
 *
 * The desktop host compiles the same table as stubs: nothing here is allowed to
 * power off a developer machine.
 */
#define _GNU_SOURCE
#include "shared/power.h"
#include "shared/fsutil.h"
#include "shared/log.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#ifdef MUSICOS_HOST

static int host_backlight_get(int *value, int *max_value) {
    (void)value;
    (void)max_value;
    return -1;
}
static int host_backlight_set(int value) {
    (void)value;
    return -1;
}
static int host_cpu_apply(const PowerCpuPolicy *policy) {
    (void)policy;
    return -1;
}
static void host_cpu_restore(void) {}
static int host_wake_lock(const char *name) {
    (void)name;
    return -1;
}
static int host_wake_unlock(const char *name) {
    (void)name;
    return -1;
}
static int host_autosleep_set(int enable) {
    (void)enable;
    return -1;
}
static int host_request_on(void) { return -1; }
static int host_alarm_arm(int64_t epoch_s) {
    (void)epoch_s;
    return -1;
}
static int host_alarm_cancel(void) { return -1; }
static int host_battery_read(PowerBattery *out) {
    (void)out;
    return -1;
}
static int host_shutdown(int reboot) {
    LOG_I("power", "desktop build: %s refused\n",
            reboot ? "reboot" : "poweroff");
    return -1;
}

static const PowerPlatform HOST_PLATFORM = {
    .backlight_get = host_backlight_get,
    .backlight_set = host_backlight_set,
    .cpu_apply = host_cpu_apply,
    .cpu_restore = host_cpu_restore,
    .wake_lock = host_wake_lock,
    .wake_unlock = host_wake_unlock,
    .autosleep_set = host_autosleep_set,
    .request_on = host_request_on,
    .alarm_arm = host_alarm_arm,
    .alarm_cancel = host_alarm_cancel,
    .battery_read = host_battery_read,
    .shutdown = host_shutdown,
    .name = "host-stub",
};

const PowerPlatform *power_platform_device(void) { return &HOST_PLATFORM; }

void power_platform_describe(char *buf, size_t cap) {
    if (buf && cap) snprintf(buf, cap, "platform=host-stub backlight=unavailable cpu=unavailable");
}

#else /* device */

#include <sys/reboot.h>

#define BL_BRIGHTNESS "/sys/class/leds/lcd-backlight/brightness"
#define BL_MAX        "/sys/class/leds/lcd-backlight/max_brightness"
#define CPU1_ONLINE   "/sys/devices/system/cpu/cpu1/online"
#define CPU_MIN_FREQ  "/sys/devices/system/cpu/cpu0/cpufreq/scaling_min_freq"
#define CPU_MAX_FREQ  "/sys/devices/system/cpu/cpu0/cpufreq/scaling_max_freq"
#define CPUINFO_MIN   "/sys/devices/system/cpu/cpu0/cpufreq/cpuinfo_min_freq"
#define CPUINFO_MAX   "/sys/devices/system/cpu/cpu0/cpufreq/cpuinfo_max_freq"
#define CPU_CUR_FREQ  "/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq"
#define CPU_ONLINE    "/sys/devices/system/cpu/online"
#define WAKE_LOCK     "/sys/power/wake_lock"
#define WAKE_UNLOCK   "/sys/power/wake_unlock"
#define POWER_STATE   "/sys/power/state"
#define ALARM_DEV     "/dev/alarm"
#define RTC_WAKEALARM "/sys/class/rtc/rtc0/wakealarm"
#define AUTOSLEEP     "/sys/power/autosleep"
/* 32-bit ARM android_alarm.h: ALARM_IOW(nr, RTC_WAKEUP=0, struct timespec[8]).
 * SET   = _IOW('a', 2, 8) = 0x40086102 (same as tools/alarm_test.c doc §8.3)
 * CLEAR = _IO('a', 0)     = 0x00006100
 * The tested SET_AND_WAIT helper uses nr 3; SET/CLEAR are the non-blocking
 * arm/cancel pair used by the product. */
#define ALARM_SET_RTC_WAKEUP   0x40086102UL
#define ALARM_CLEAR_RTC_WAKEUP 0x00006100UL
#define BATT_PRESENT  "/sys/class/power_supply/battery/present"
#define BATT_CAPACITY "/sys/class/power_supply/battery/capacity"
#define BATT_VOLTAGE  "/sys/class/power_supply/battery/voltage_now"
#define BATT_STATUS   "/sys/class/power_supply/battery/status"
#define USB_ONLINE    "/sys/class/power_supply/usb/online"
#define DC_ONLINE     "/sys/class/power_supply/dc/online"

/* /dev/alarm's release() cancels every alarm owned by the file descriptor.
 * Keep the fd open for the whole armed lifetime; closing it right after SET
 * silently disarmed the 12 h auto-poweroff. */
static int g_alarm_fd = -1;

static int read_int(const char *path, int *out) {
    if (!path || !out) return -1;
    FILE *f = fopen(path, "re");
    if (!f) return -1;
    int v = -1;
    int n = fscanf(f, "%d", &v);
    fclose(f);
    if (n != 1) return -1;
    *out = v;
    return 0;
}

static int read_text(const char *path, char *out, size_t cap) {
    return fsutil_read_text(path, out, cap) >= 0 ? 0 : -1;
}

static int write_text(const char *path, const char *text) {
    return fsutil_write_text(path, text);
}

static int write_int(const char *path, int value) {
    char b[32];
    snprintf(b, sizeof(b), "%d\n", value);
    return write_text(path, b);
}

static int cpu1_present(void) {
    return access(CPU1_ONLINE, F_OK) == 0;
}

static int g_cpu_saved;
static int g_saved_min_khz;
static int g_saved_max_khz;
static int g_saved_cpu1;

static int save_cpu_state(void) {
    if (g_cpu_saved) return 0;
    int max_khz = 0;
    if (read_int(CPU_MAX_FREQ, &max_khz) != 0) return -1;
    int min_khz = 0;
    (void)read_int(CPU_MIN_FREQ, &min_khz);
    /* A previous player killed by SIGKILL while the screen-on lock was active
     * leaves min == max.  Do not preserve that pin as the "original" range:
     * fall back to the hardware min/max so the next screen-off still idles at
     * 598 MHz.  A normal exit clears the lock, so this only catches leftovers. */
    if (min_khz > 0 && max_khz > 0 && min_khz == max_khz) {
        int hw_min = 0, hw_max = 0;
        if (read_int(CPUINFO_MIN, &hw_min) == 0 && hw_min > 0 &&
            read_int(CPUINFO_MAX, &hw_max) == 0 && hw_max > 0) {
            LOG_I("power", "stale cpu lock %d/%d, using hw range %d/%d\n",
                    min_khz, max_khz, hw_min, hw_max);
            min_khz = hw_min;
            max_khz = hw_max;
        }
    }
    g_saved_min_khz = min_khz;
    g_saved_max_khz = max_khz;
    g_saved_cpu1 = -1;
    int online = 0;
    if (cpu1_present() && read_int(CPU1_ONLINE, &online) == 0)
        g_saved_cpu1 = online;
    g_cpu_saved = 1;
    LOG_I("power", "cpu saved min_freq=%d max_freq=%d cpu1=%d\n",
            g_saved_min_khz, g_saved_max_khz, g_saved_cpu1);
    return 0;
}

/* Write a min/max pair without ever leaving min > max.  Raising the ceiling
 * first is correct for a frequency step up or an unchanged floor; when the new
 * ceiling is below the current floor (screen-off downclock from a pinned max),
 * lower the floor first instead. */
static int write_freq_pair(int min_khz, int max_khz) {
    if (max_khz <= 0) return -1;
    if (min_khz > max_khz) min_khz = max_khz;
    int cur_min = 0;
    int have_min = read_int(CPU_MIN_FREQ, &cur_min) == 0;
    int rc;
    if (have_min && min_khz > 0 && max_khz < cur_min) {
        rc = write_int(CPU_MIN_FREQ, min_khz);
        if (rc == 0) rc = write_int(CPU_MAX_FREQ, max_khz);
    } else {
        rc = write_int(CPU_MAX_FREQ, max_khz);
        if (rc == 0 && min_khz > 0) rc = write_int(CPU_MIN_FREQ, min_khz);
    }
    return rc;
}

static int dev_backlight_get(int *value, int *max_value) {
    int max = 0, cur = 0;
    if (read_int(BL_MAX, &max) != 0 || max <= 0) return -1;
    if (read_int(BL_BRIGHTNESS, &cur) != 0) return -1;
    if (value) *value = cur;
    if (max_value) *max_value = max;
    return 0;
}

static int dev_backlight_set(int value) {
    int max = 0;
    if (read_int(BL_MAX, &max) != 0 || max <= 0) return -1;
    if (value < 0) value = 0;
    if (value > max) value = max;
    return write_int(BL_BRIGHTNESS, value);
}

static int dev_cpu_apply(const PowerCpuPolicy *policy) {
    if (!policy) return -1;
    if (save_cpu_state() != 0) return -1;
    /* A 0 field means "keep the original value": screen-off stages request
     * their ceiling but leave the original 598 MHz floor in place. */
    int max_khz = policy->max_khz > 0 ? policy->max_khz : g_saved_max_khz;
    int min_khz = policy->min_khz > 0 ? policy->min_khz : g_saved_min_khz;
    int rc = write_freq_pair(min_khz, max_khz);
    if (cpu1_present() && policy->cpu1_online >= 0) {
        int online = 0;
        if (read_int(CPU1_ONLINE, &online) != 0) {
            rc = -1;
        } else if (policy->cpu1_online && !online) {
            if (write_int(CPU1_ONLINE, 1) != 0) rc = -1;
        } else if (!policy->cpu1_online && online) {
            if (write_int(CPU1_ONLINE, 0) != 0) rc = -1;
        }
    }
    return rc;
}

static void dev_cpu_restore(void) {
    if (!g_cpu_saved) return;
    (void)write_freq_pair(g_saved_min_khz, g_saved_max_khz);
    if (g_saved_cpu1 >= 0) (void)write_int(CPU1_ONLINE, g_saved_cpu1);
    LOG_I("power", "cpu restored min_freq=%d max_freq=%d cpu1=%d\n",
            g_saved_min_khz, g_saved_max_khz, g_saved_cpu1);
    g_cpu_saved = 0;
}

static int dev_wake_unlock(const char *name);

/* A player killed without releasing its lock (SIGKILL, watchdog restart)
 * leaves `musicos_power` counted in the kernel forever; while any wakeup
 * source is active MTK's autosleep never enters mem (2026-11-03 WM1A saw 17
 * stale counts).  Clear leftovers of our own name before taking it. */
static void dev_wake_lock_reset(const char *name) {
    char buf[512];
    for (int i = 0; i < 64; i++) {
        FILE *f = fopen(WAKE_LOCK, "re");
        if (!f) return;
        buf[0] = 0;
        if (!fgets(buf, sizeof(buf), f)) buf[0] = 0;
        fclose(f);
        if (!strstr(buf, name)) return;
        if (dev_wake_unlock(name) != 0) return;
        LOG_I("power", "cleared stale wake lock %s\n", name);
    }
}

static int dev_wake_lock(const char *name) {
    static int reset_done;
    if (!name || !*name) return -1;
    if (!reset_done) {
        reset_done = 1;
        dev_wake_lock_reset(name);
    }
    char b[96];
    snprintf(b, sizeof(b), "%s\n", name);
    return write_text(WAKE_LOCK, b);
}

static int dev_wake_unlock(const char *name) {
    if (!name || !*name) return -1;
    char b[96];
    snprintf(b, sizeof(b), "%s\n", name);
    return write_text(WAKE_UNLOCK, b);
}

static int dev_request_on(void) { return write_text(POWER_STATE, "on\n"); }

/* Sony's model: the player owns a wake lock; autosleep only enters mem when
 * the kernel's wakeup sources (including that lock) are clear.  Never write
 * mem directly: the Android early-suspend path aborts in 0-1 ms when a wakeup
 * is pending and leaves panel/USB in a bad state (2026-10-28). */
static int dev_autosleep_set(int enable) {
    return write_text(AUTOSLEEP, enable ? "mem\n" : "off\n");
}

static long long read_ll(const char *path, long long def) {
    FILE *f = fopen(path, "re");
    if (!f) return def;
    long long v = def;
    if (fscanf(f, "%lld", &v) != 1) v = def;
    fclose(f);
    return v;
}

static int dev_alarm_arm(int64_t epoch_s) {
    if (epoch_s <= 0 || epoch_s > 0x7fffffffLL) {
        LOG_I("power", "alarm epoch out of range: %lld\n",
                (long long)epoch_s);
        return -1;
    }
    if (g_alarm_fd < 0) {
        g_alarm_fd = open(ALARM_DEV, O_RDWR | O_CLOEXEC);
        if (g_alarm_fd < 0) {
            LOG_I("power", "open %s: %s\n", ALARM_DEV, strerror(errno));
            return -1;
        }
    }
    struct {
        int32_t sec;
        int32_t nsec;
    } ts;
    ts.sec = (int32_t)epoch_s;
    ts.nsec = 0;
    int rc = ioctl(g_alarm_fd, ALARM_SET_RTC_WAKEUP, &ts);
    int err = errno;
    if (rc != 0) {
        close(g_alarm_fd);
        g_alarm_fd = -1;
        LOG_I("power", "alarm set %lld: %s\n", (long long)epoch_s,
                strerror(err));
        return -1;
    }
    return 0;
}

static int dev_alarm_cancel(void) {
    int rc = -1;
    int fd = g_alarm_fd;
    if (fd >= 0) {
        rc = ioctl(fd, ALARM_CLEAR_RTC_WAKEUP, 0);
        close(fd);
        g_alarm_fd = -1;
    } else {
        fd = open(ALARM_DEV, O_RDWR | O_CLOEXEC);
        if (fd >= 0) {
            rc = ioctl(fd, ALARM_CLEAR_RTC_WAKEUP, 0);
            close(fd);
        }
    }
    /* Also clear the raw node: harmless if the driver alarm was not armed,
     * and it covers kernels whose CLEAR ioctl differs. */
    if (write_text(RTC_WAKEALARM, "0\n") == 0) rc = 0;
    return rc == 0 ? 0 : -1;
}

static int dev_battery_read(PowerBattery *out) {
    if (!out) return -1;
    memset(out, 0, sizeof(*out));
    out->capacity = -1;
    out->voltage_uv = -1;

    int present = 0, capacity = -1, voltage = -1, usb = 0, dc = 0;
    (void)read_int(BATT_PRESENT, &present);
    (void)read_int(BATT_CAPACITY, &capacity);
    (void)read_int(BATT_VOLTAGE, &voltage);
    (void)read_int(USB_ONLINE, &usb);
    (void)read_int(DC_ONLINE, &dc);

    char status[32] = "";
    (void)read_text(BATT_STATUS, status, sizeof(status));

    out->present = present || capacity >= 0 || voltage >= 0;
    out->capacity = capacity;
    out->voltage_uv = voltage;
    out->charging = !strcmp(status, "Charging") || !strcmp(status, "Full");
    out->external_power = usb || dc;
    return (capacity >= 0 || voltage >= 0) ? 0 : -1;
}

/* Hand the machine to the controlled shutdown helper: it stops the writers,
 * unmounts /data, remounts /contents read-only and only then cuts power.
 * Exec'ing poweroff(1) directly skipped all of that, so /data and /contents
 * were cut dirty on every boot (2026-11-24 review SYS-02).
 *
 * The helper is spawned detached and quiet, and this process then exits
 * immediately: waiting for the script here deadlocked the shutdown.  The
 * script's first act is `S90player stop` -> SIGTERM to us, but our main thread
 * was blocked in waitpid() and could not run the signal handler, so the stop
 * waited out its 5 s timeout while we kept the write handles on
 * /opt3/musicOS/data/player.log open.  `umount /data` and `remount,ro /data` then
 * both failed with -EBUSY and the machine cut power with /data writable
 * (2026-11-26 review P0-01).
 *
 * PROC_SPAWN_QUIET gives the script /dev/null for 0/1/2 (we hold the log
 * there), PROC_SPAWN_DETACH puts it in its own session, and _exit(0) drops
 * every descriptor we still hold on /data.  The raw execl() calls stay as a
 * last resort for an image without the helper. */
static int dev_shutdown(int do_reboot) {
    fflush(NULL);
    sync();
    char *const argv[] = {
        (char *)"musicos-shutdown",
        (char *)(do_reboot ? "reboot" : "poweroff"),
        NULL,
    };
    pid_t helper = proc_spawn("/usr/bin/musicos-shutdown", argv,
                              PROC_SPAWN_DETACH | PROC_SPAWN_QUIET);
    /* Detached spawn reports 0 on success (the daemon is not our child); -1
     * means the helper could not start at all (2026-11-26 F-02). */
    if (helper >= 0) {
        /* Let the helper start before we vanish; it re-opens nothing of ours. */
        LOG_I("power", "handed off to musicos-shutdown\n");
        fflush(NULL);
        _exit(0);
    }
    LOG_I("power", "musicos-shutdown unavailable, using raw %s\n",
          do_reboot ? "reboot" : "poweroff");
    fflush(NULL);
    sync();
    if (do_reboot) {
        execl("/sbin/reboot", "reboot", "-f", (char *)NULL);
        execl("/bin/reboot", "reboot", "-f", (char *)NULL);
    } else {
        execl("/sbin/poweroff", "poweroff", "-f", (char *)NULL);
        execl("/bin/poweroff", "poweroff", "-f", (char *)NULL);
    }
    LOG_I("power", "exec poweroff/reboot failed: %s\n", strerror(errno));
    sync();
    if (reboot(do_reboot ? RB_AUTOBOOT : RB_POWER_OFF) != 0)
        LOG_I("power", "reboot(2) failed: %s\n", strerror(errno));
    return -1;
}

static const PowerPlatform DEVICE_PLATFORM = {
    .backlight_get = dev_backlight_get,
    .backlight_set = dev_backlight_set,
    .cpu_apply = dev_cpu_apply,
    .cpu_restore = dev_cpu_restore,
    .wake_lock = dev_wake_lock,
    .wake_unlock = dev_wake_unlock,
    .autosleep_set = dev_autosleep_set,
    .request_on = dev_request_on,
    .alarm_arm = dev_alarm_arm,
    .alarm_cancel = dev_alarm_cancel,
    .battery_read = dev_battery_read,
    .shutdown = dev_shutdown,
    .name = "mtk-sysfs",
};

const PowerPlatform *power_platform_device(void) { return &DEVICE_PLATFORM; }

void power_platform_describe(char *buf, size_t cap) {
    if (!buf || cap == 0) return;
    int brightness = -1, max = -1, max_khz = -1, cur_khz = -1, cpu1 = -1;
    char online[32] = "?";
    char wake[128] = "";
    char status[32] = "";
    int capacity = -1;

    (void)dev_backlight_get(&brightness, &max);
    (void)read_int(CPU_MAX_FREQ, &max_khz);
    (void)read_int(CPU_CUR_FREQ, &cur_khz);
    if (cpu1_present()) (void)read_int(CPU1_ONLINE, &cpu1);

    FILE *f = fopen(CPU_ONLINE, "re");
    if (f) {
        if (fgets(online, sizeof(online), f)) {
            size_t n = strlen(online);
            while (n && (online[n - 1] == '\n' || online[n - 1] == ' ')) online[--n] = 0;
        }
        fclose(f);
    }
    f = fopen(WAKE_LOCK, "re");
    if (f) {
        if (fgets(wake, sizeof(wake), f)) {
            size_t n = strlen(wake);
            while (n && (wake[n - 1] == '\n' || wake[n - 1] == ' ')) wake[--n] = 0;
        }
        fclose(f);
    }
    f = fopen("/sys/class/power_supply/battery/status", "re");
    if (f) {
        if (fgets(status, sizeof(status), f)) {
            size_t n = strlen(status);
            while (n && (status[n - 1] == '\n' || status[n - 1] == ' ')) status[--n] = 0;
        }
        fclose(f);
    }
    (void)read_int("/sys/class/power_supply/battery/capacity", &capacity);
    int voltage = -1;
    (void)read_int("/sys/class/power_supply/battery/voltage_now", &voltage);
    int usb = 0, dc = 0;
    (void)read_int("/sys/class/power_supply/usb/online", &usb);
    (void)read_int("/sys/class/power_supply/dc/online", &dc);
    char autosleep[24] = "?";
    (void)read_text(AUTOSLEEP, autosleep, sizeof(autosleep));
    long long wakealarm = read_ll(RTC_WAKEALARM, -1);

    snprintf(buf, cap,
             "platform=mtk-sysfs backlight=%d/%d cpu_max_khz=%d cpu_cur_khz=%d "
             "cpu_online=%s cpu1_online=%d wake_lock=%s battery=%d%% %s "
             "voltage=%dmV external=%d autosleep=%s wakealarm=%lld",
             brightness, max, max_khz, cur_khz, online, cpu1, wake[0] ? wake : "-",
             capacity, status, voltage >= 0 ? voltage / 1000 : -1, usb || dc,
             autosleep, wakealarm);
}

#endif /* MUSICOS_HOST */
