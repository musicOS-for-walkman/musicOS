/* ums.c - legacy android_usb mass-storage control for bootui.
 *
 * See ums.h for the contract.  Everything here runs before stock init, so it
 * uses only syscalls and busybox: no shell profile, no udev, no /sbin/init.
 *
 * The gadget is Sony's legacy android_usb:
 *   /sys/class/android_usb/android0/{enable,functions,idVendor,...}
 *   /sys/class/android_usb/android0/f_mass_storage/{lun,lun1,lun2}/file
 * On MT8590 (CONFIG_ARCH_MT8590_ICX) android.c instantiates 8 LUNs, so
 * "lun" = LUN0, "lun1" = LUN1, "lun2" = LUN2.
 *
 * f_mass_storage is a module in Sony's ramdisk and only appears after
 * load_sony_driver_early, which the stock init would have run much later.
 *
 * Test hooks (host unit tests only):
 *   UMS_SYSFS_ROOT=<dir>   replace /sys/class/android_usb/android0
 *   UMS_DEV_ROOT=<dir>     prefix for /dev/block device paths
 *   UMS_SKIP_MOUNT=1       skip umount/mount, record nothing
 *   UMS_SKIP_NODES=1       do not mknod or ioctl-probe devices
 *   UMS_SKIP_DRIVER=1      do not exec load_sony_driver_early
 */
#define _GNU_SOURCE
#include "ums.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define ANDROID_USB  "/sys/class/android_usb/android0"
#define FSG          "f_mass_storage"
#define SYS_CONTENTS "/contents"
#define SYS_SYSTEM   "/system"
#define SYS_OPT3     "/opt3"
#define DEV_OPT3     "/dev/block/mmcblk0p27"
#define BUSYBOX      "/sbin/busybox"
#define USM_LOG      "/tmp/ums.log"

/* LUN assignment is fixed so a PC sees a stable order across boots:
 *   LUN0 internal storage (p29), LUN1 whole eMMC, LUN2 SD card. */
#define LUN_INTERNAL 0
#define LUN_EMMC     1
#define LUN_SD       2
#define LUN_MAX      3

static int g_active;
static int g_dropped_contents;
static int g_dropped_system;
static int g_dropped_opt3;
static int g_emmc_system_mounted;

static void ulog(const char *fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    if (n > (int)sizeof buf - 1) n = (int)sizeof buf - 1;

    int fd = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
    if (fd >= 0) {
        char line[288];
        int m = snprintf(line, sizeof line, "bootui-ums: %s\n", buf);
        if (m > 0) { ssize_t r = write(fd, line, (size_t)m); (void)r; }
        close(fd);
    }
    FILE *f = fopen(USM_LOG, "a");
    if (f) { fputs(buf, f); fputc('\n', f); fclose(f); }
}

static const char *env_or(const char *key, const char *def) {
    const char *v = getenv(key);
    return (v && *v) ? v : def;
}

static const char *sysfs_base(void) {
    return env_or("UMS_SYSFS_ROOT", ANDROID_USB);
}

static int skip_mount(void) { return getenv("UMS_SKIP_MOUNT") != NULL; }
static int skip_nodes(void) { return getenv("UMS_SKIP_NODES") != NULL; }
static int skip_driver(void) { return getenv("UMS_SKIP_DRIVER") != NULL; }

static void set_err(char *err, size_t n, const char *fmt, ...) {
    if (!err || n == 0) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, n, fmt, ap);
    va_end(ap);
}

/* Device paths honour UMS_DEV_ROOT so host tests can use regular files. */
static const char *dev_path(const char *dev, char *buf, size_t n) {
    const char *root = env_or("UMS_DEV_ROOT", "");
    snprintf(buf, n, "%s%s", root, dev);
    return buf;
}

static int write_attr(const char *rel, const char *val) {
    char path[256];
    snprintf(path, sizeof path, "%s/%s", sysfs_base(), rel);
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    size_t len = strlen(val);
    ssize_t n = write(fd, val, len);
    close(fd);
    return n == (ssize_t)len ? 0 : -1;
}

static int read_attr(const char *rel, char *buf, size_t n) {
    char path[256];
    snprintf(path, sizeof path, "%s/%s", sysfs_base(), rel);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    ssize_t r = read(fd, buf, n - 1);
    close(fd);
    if (r < 0) return -1;
    buf[r] = 0;
    while (r > 0 && (buf[r - 1] == '\n' || buf[r - 1] == '\r')) buf[--r] = 0;
    return 0;
}

static int run_busybox(const char *cmd) {
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        execl(BUSYBOX, "busybox", "sh", "-c", cmd, (char *)NULL);
        _exit(127);
    }
    int st = 0;
    if (waitpid(pid, &st, 0) < 0) return -1;
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static const char *lun_attr(int lun) {
    static const char *names[LUN_MAX] = {
        FSG "/lun/file", FSG "/lun1/file", FSG "/lun2/file",
    };
    return names[lun];
}

/* f_mass_storage only materialises after the function is selected and the
 * gadget binds once; the stock init would have done that much later.  Load
 * Sony's gadget driver first, then (if the LUN nodes are still absent) select
 * the mass_storage function once, which instantiates f_mass_storage. */
static int ensure_fsg(void) {
    char path[288];
    snprintf(path, sizeof path, "%s/%s", sysfs_base(), lun_attr(LUN_INTERNAL));
    if (access(path, W_OK) == 0) return 0;
    if (!skip_driver()) {
        ulog("f_mass_storage missing, running load_sony_driver_early");
        if (run_busybox("/system/bin/load_sony_driver_early >/dev/null 2>&1") != 0)
            ulog("load_sony_driver_early failed");
        usleep(800 * 1000);
        if (access(path, W_OK) == 0) return 0;
    }
    if (skip_driver()) return -1;

    ulog("instantiating f_mass_storage");
    write_attr("enable", "0");
    write_attr("functions", "mass_storage");
    write_attr("enable", "1");
    usleep(300 * 1000);
    write_attr("enable", "0");
    usleep(100 * 1000);
    return access(path, W_OK) == 0 ? 0 : -1;
}

/* Open the block device and ask the kernel for its size: a mknod'ed node for
 * an absent card still opens as ENXIO/ENODEV, which access() cannot tell. */
static int device_present(const char *path) {
    if (skip_nodes()) return access(path, F_OK) == 0;
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return 0;
    unsigned long long bytes = 0;
    int ok = ioctl(fd, BLKGETSIZE64, &bytes) == 0 && bytes > 0;
    close(fd);
    return ok;
}

static int mknod_block(const char *path, unsigned major, unsigned minor) {
    if (skip_nodes()) return 0;
    if (access(path, F_OK) == 0) return 0;
    if (mknod(path, S_IFBLK | 0600, makedev(major, minor)) != 0 && errno != EEXIST)
        return -1;
    return 0;
}

static void ensure_block_nodes(void) {
    char emmc[256], sd[256];
    dev_path(UMS_DEV_EMMC, emmc, sizeof emmc);
    dev_path(UMS_DEV_SD, sd, sizeof sd);
    if (skip_nodes()) return;
    mknod_block(emmc, 179, 0);
    mknod_block(sd, 179, 32);
    /* access(F_OK) would succeed on the node mknod_block() just made, so the
     * card-detect load below could never run (2026-12-01 评审 REV-04).  Ask
     * the kernel whether the device is really there. */
    if (device_present(sd)) return;
    /* No mmcblk1 yet: Sony's card detect module creates the card device. */
    if (access("/system/lib/modules/icx_carddet.ko", R_OK) != 0) return;
    ulog("loading icx_carddet for the SD LUN");
    run_busybox("insmod /system/lib/modules/icx_carddet.ko >/dev/null 2>&1");
    usleep(400 * 1000);
}

int ums_probe(int *has_internal, int *has_emmc, int *has_sd) {
    char buf[256];
    ensure_block_nodes();
    if (has_internal) *has_internal = device_present(dev_path(UMS_DEV_INTERNAL, buf, sizeof buf));
    if (has_emmc) *has_emmc = device_present(dev_path(UMS_DEV_EMMC, buf, sizeof buf));
    if (has_sd) *has_sd = device_present(dev_path(UMS_DEV_SD, buf, sizeof buf));
    return 0;
}

static int unmount_retry(const char *target) {
    if (skip_mount()) return 0;
    sync();
    for (int i = 0; i < 5; i++) {
        if (umount2(target, 0) == 0) return 0;
        if (errno == EINVAL && access(target, F_OK) == 0) {
            /* Not mounted: nothing to do. */
            FILE *f = fopen("/proc/mounts", "re");
            if (!f) return 0;
            char line[512], tgt[256];
            int mounted = 0;
            while (fgets(line, sizeof line, f)) {
                if (sscanf(line, "%*s %255s", tgt) == 1 && strcmp(tgt, target) == 0) {
                    mounted = 1;
                    break;
                }
            }
            fclose(f);
            if (!mounted) return 0;
        }
        usleep(100 * 1000);
    }
    return -1;
}

/* mount(2) takes only filesystem options: the generic rw/ro flags are
 * stripped by mount(8), not by the kernel.  Passing "rw,utf8,..." makes the
 * vfat parser reject the unknown "rw" token with EINVAL, which is what made
 * Stop report "remount /contents failed" (2026-11-30). */
static int try_mount_contents(const char *opts) {
    return mount("/dev/block/mmcblk0p29", SYS_CONTENTS, "vfat", 0, opts) == 0 ? 0 : -1;
}

static int mount_contents(int *err) {
    /* umask=0000 matters: the stock mount exposes /contents as 0777 so the
     * Sony userland and musicOS services (non-root included) can read the
     * library; without it busybox/the kernel leaves it 0700. */
    static const char *opts[] = {
        "utf8,shortname=mixed,umask=0000",
        "iocharset=utf8,umask=0000",
        "umask=0000",
    };
    if (skip_mount()) return 0;
    int last = 0;
    for (size_t i = 0; i < sizeof(opts) / sizeof(opts[0]); i++) {
        if (try_mount_contents(opts[i]) == 0) return 0;
        last = errno;
    }
    if (err) *err = last;
    return -1;
}

static int mount_system_ro(void) {
    if (skip_mount()) return 0;
    return mount("/dev/block/mmcblk0p19", SYS_SYSTEM, "ext4", MS_RDONLY, NULL) == 0
               ? 0 : -1;
}

/* p27 carries the musicOS slots (/opt3/musicOS).  init mounts it read-only for
 * the menu; the raw eMMC LUN includes p27, so it has to be dropped before the
 * host can write p27 and restored afterwards. */
static int mount_opt3_ro(void) {
    if (skip_mount()) return 0;
    return mount(DEV_OPT3, SYS_OPT3, "ext4", MS_RDONLY, NULL) == 0 ? 0 : -1;
}

static int mount_present(const char *target) {
    if (skip_mount()) return 1;
    FILE *f = fopen("/proc/mounts", "re");
    if (!f) return 0;
    char line[512], tgt[256];
    int found = 0;
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, "%*s %255s", tgt) == 1 && strcmp(tgt, target) == 0) {
            found = 1;
            break;
        }
    }
    fclose(f);
    return found;
}

/* Detaching a LUN is writing an empty line; the file is truncated so a test
 * using a regular file sees the same thing the kernel's handler sees. */
static int detach_attr(const char *rel) {
    char path[256];
    snprintf(path, sizeof path, "%s/%s", sysfs_base(), rel);
    int fd = open(path, O_WRONLY | O_TRUNC | O_CLOEXEC);
    if (fd < 0) return -1;
    ssize_t n = write(fd, "\n", 1);
    close(fd);
    return n == 1 ? 0 : -1;
}

static void clear_luns(void) {
    for (int lun = 0; lun < LUN_MAX; lun++)
        detach_attr(lun_attr(lun));
}

static int restore_mounts(char *err, size_t errlen) {
    int rc = 0;
    if (g_dropped_contents) {
        if (mount_present(SYS_CONTENTS)) {
            g_dropped_contents = 0;
            ulog("contents already mounted");
        } else {
            int merr = 0, ok = 0;
            /* The gadget may still be releasing the block device when Stop is
             * pressed; retry briefly instead of failing on the first EBUSY. */
            for (int i = 0; i < 5 && !ok; i++) {
                if (mount_contents(&merr) == 0 && mount_present(SYS_CONTENTS)) ok = 1;
                else usleep(200 * 1000);
            }
            if (ok) {
                g_dropped_contents = 0;
                ulog("remounted /contents");
            } else {
                set_err(err, errlen, "remount /contents failed: %s",
                        strerror(merr ? merr : errno));
                ulog("remount /contents failed errno=%d", merr ? merr : errno);
                rc = -1;
            }
        }
    }
    if (g_dropped_system) {
        if (mount_present(SYS_SYSTEM)) {
            g_dropped_system = 0;
            ulog("system already mounted");
        } else if (mount_system_ro() == 0 || mount_present(SYS_SYSTEM)) {
            g_dropped_system = 0;
            ulog("remounted /system");
        } else {
            set_err(err, errlen, "remount /system failed: %s", strerror(errno));
            rc = -1;
        }
    }
    if (g_dropped_opt3) {
        if (mount_present(SYS_OPT3)) {
            g_dropped_opt3 = 0;
            ulog("opt3 already mounted");
        } else {
            int merr = 0, ok = 0;
            /* Same reason as /contents: the gadget may still be releasing the
             * block device, so retry instead of failing on the first EBUSY. */
            for (int i = 0; i < 5 && !ok; i++) {
                if (mount_opt3_ro() == 0 && mount_present(SYS_OPT3)) ok = 1;
                else {
                    merr = errno;
                    usleep(200 * 1000);
                }
            }
            if (ok) {
                g_dropped_opt3 = 0;
                ulog("remounted /opt3");
            } else {
                set_err(err, errlen, "remount /opt3 failed: %s",
                        strerror(merr ? merr : errno));
                ulog("remount /opt3 failed errno=%d", merr ? merr : errno);
                rc = -1;
            }
        }
    }
    return rc;
}

int ums_start(int internal, int emmc, int sd, char *err, size_t errlen) {
    if (g_active) { set_err(err, errlen, "UMS already active"); return -1; }
    if (!internal && !emmc && !sd) { set_err(err, errlen, "select at least one LUN"); return -1; }

    if (ensure_fsg() != 0) {
        set_err(err, errlen, "f_mass_storage not available");
        return -1;
    }

    /* /contents lives on p29; the raw eMMC also covers p19 /system.  Both must
     * be dropped before the host can see the block device, otherwise the
     * kernel's cached FAT/ext4 metadata and the host writes disagree. */
    if (internal || emmc) {
        if (unmount_retry(SYS_CONTENTS) != 0) {
            set_err(err, errlen, "/contents busy, cannot expose LUN");
            return -1;
        }
        g_dropped_contents = 1;
    }
    /* p27 lives inside the raw eMMC.  /opt3 is the musicOS slot home (ADR-0095),
     * so a host write to p27 under a stale ro mount would feed boot.sh a
     * superblock whose cache predates the write: drop and restore it. */
    if (emmc && mount_present(SYS_OPT3)) {
        /* Only a mount we actually dropped is restored later: an image/partition
         * without a mounted /opt3 must not make Stop try to mount p27. */
        if (unmount_retry(SYS_OPT3) != 0) {
            set_err(err, errlen, "/opt3 busy, cannot expose raw eMMC");
            /* /contents was already dropped above: give it back before failing. */
            restore_mounts(NULL, 0);
            return -1;
        }
        g_dropped_opt3 = 1;
    }
    g_emmc_system_mounted = 0;
    if (emmc) {
        if (unmount_retry(SYS_SYSTEM) == 0) {
            g_dropped_system = 1;
        } else {
            /* bootui itself keeps libEGL/libGLESv2/libMali mapped from
             * /system/lib, so that mount cannot go away while the UI runs.
             * /system is read-only and unused after boot, so the raw eMMC LUN
             * can still be attached: the UI warns not to write p19. */
            g_emmc_system_mounted = 1;
            ulog("warning: /system still mounted (ro); exposing raw eMMC anyway");
        }
    }

    char dev_internal[256], dev_emmc[256], dev_sd[256];
    dev_path(UMS_DEV_INTERNAL, dev_internal, sizeof dev_internal);
    dev_path(UMS_DEV_EMMC, dev_emmc, sizeof dev_emmc);
    dev_path(UMS_DEV_SD, dev_sd, sizeof dev_sd);

    /* Configure while the gadget is unbound, then bind once: the host scans
     * the LUN count from GET_MAX_LUN at that moment, so "nluns" must be set
     * before this final enable.  "nluns" lives on the mass_storage function
     * device, i.e. f_mass_storage/nluns - not on android0/nluns. */
    write_attr("enable", "0");
    clear_luns();
    usleep(100 * 1000);

    write_attr("idVendor", "054C");
    write_attr("idProduct", "0B8B");
    write_attr(FSG "/inquiry_string", "musicOS UMS");

    int nluns = 1;
    if (emmc) nluns = LUN_EMMC + 1;
    if (sd) nluns = LUN_SD + 1;
    {
        char v[8], got[8];
        snprintf(v, sizeof v, "%d", nluns);
        if (write_attr(FSG "/nluns", v) != 0)
            ulog("warning: cannot write f_mass_storage/nluns");
        else if (read_attr(FSG "/nluns", got, sizeof got) == 0 && strcmp(got, v) != 0)
            ulog("warning: nluns readback %s != %s", got, v);
    }

    struct { int idx; const char *dev; } map[LUN_MAX] = {
        { LUN_INTERNAL, dev_internal }, { LUN_EMMC, dev_emmc }, { LUN_SD, dev_sd },
    };
    int selected[LUN_MAX] = { internal, emmc, sd };
    for (int i = 0; i < LUN_MAX; i++) {
        if (selected[map[i].idx]) {
            if (write_attr(lun_attr(map[i].idx), map[i].dev) != 0) {
                set_err(err, errlen, "LUN%d attach failed", map[i].idx);
                goto fail;
            }
            ulog("LUN%d <- %s", map[i].idx, map[i].dev);
        }
    }

    write_attr("functions", "mass_storage");
    write_attr("enable", "1");
    usleep(300 * 1000);

    /* Verify the kernel accepted the backing files. */
    for (int i = 0; i < LUN_MAX; i++) {
        if (!selected[map[i].idx]) continue;
        char got[256];
        if (read_attr(lun_attr(map[i].idx), got, sizeof got) != 0 ||
            strcmp(got, map[i].dev) != 0) {
            set_err(err, errlen, "LUN%d did not attach", map[i].idx);
            goto fail;
        }
    }

    g_active = 1;
    ulog("active: internal=%d emmc=%d sd=%d nluns=%d", internal, emmc, sd, nluns);
    return 0;

fail:
    write_attr("enable", "0");
    clear_luns();
    restore_mounts(NULL, 0);
    if (err && errlen && err[0] == 0) set_err(err, errlen, "UMS start failed");
    return -1;
}

int ums_stop(char *err, size_t errlen) {
    if (!g_active && !g_dropped_contents && !g_dropped_system && !g_dropped_opt3) {
        set_err(err, errlen, "UMS is not active");
        return 0;
    }
    ulog("stopping");
    write_attr("enable", "0");
    usleep(300 * 1000);
    clear_luns();
    if (!skip_mount()) sync();
    usleep(200 * 1000);
    g_active = 0;
    return restore_mounts(err, errlen);
}

int ums_active(void) { return g_active; }

const char *ums_warning(void) {
    if (g_active && g_emmc_system_mounted)
        return "p19 /system stays mounted (ro): do not write it";
    return NULL;
}
