/* storage.c - see storage.h. */
#define _GNU_SOURCE
#include "storage.h"
#include "shared/fsutil.h"
#include "shared/log.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

#include "shared/pathcfg.h"

/* Defined with the UMS backend further down, used by storage_sd_mount(). */
static int ums_faulted(void);
static void ums_set_fault(void);

#ifndef MUSICOS_HOST
#include <sys/mount.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#endif

#ifdef MUSICOS_HOST
/* No mmc/exfat bring-up, no adb service on the desktop.  The SD root is just
 * a second directory in the library; the settings page shows it as
 * unavailable instead of pretending a card is mountable. */
int storage_sd_mounted(void) { return 0; }
int storage_sd_mount(void) { return -1; }
int storage_sd_unmount(void) { return -1; }
int storage_sd_present(void) { return 0; }
int storage_adbd_running(void) { return 0; }

/* Screenshot-only preview; the desktop host must never reconfigure the USB
 * gadget it uses for adb. */
int storage_usb_present(void) {
    return getenv("MUSICOS_UMS_PREVIEW") ? 1 : 0;
}
int storage_ums_supported(void) {
    return getenv("MUSICOS_UMS_PREVIEW") ? 1 : 0;
}
int storage_ums_active(void) {
    const char *v = getenv("MUSICOS_UMS_ACTIVE");
    return v && v[0] && strcmp(v, "0") != 0;
}
int storage_ums_start(char *err, size_t errn) {
    if (err && errn) snprintf(err, errn, "@i18n:STOR_HOST_NA");
    return -1;
}
int storage_ums_stop(char *err, size_t errn) {
    if (err && errn) snprintf(err, errn, "@i18n:STOR_HOST_NA");
    return -1;
}
void storage_ums_recover(void) {}
void storage_ums_tick(void) {}
#else
int storage_sd_mounted(void) {
    FILE *f = fopen("/proc/mounts", "re");
    if (!f) return access("/contents_ext/MUSIC", R_OK) == 0;
    char line[512];
    int mounted = 0;
    while (fgets(line, sizeof(line), f)) {
        char dev[256], mnt[256];
        if (sscanf(line, "%255s %255s", dev, mnt) == 2 &&
            !strcmp(mnt, "/contents_ext")) {
            mounted = 1;
            break;
        }
    }
    fclose(f);
    return mounted;
}

int storage_adbd_running(void) { return fsutil_process_alive("adbd"); }

static int run_cmd(const char *cmd) {
    int rc = proc_system(cmd);
    if (rc == -1) return -1;
    return WIFEXITED(rc) ? WEXITSTATUS(rc) : -1;
}

/* Find the SD partition without assuming mmcblk1/mmcblk3.  Device nodes may be
 * missing after a hot-plug, so create them from sysfs major:minor. */
static int sd_device(char *out, size_t cap) {
    glob_t g;
    memset(&g, 0, sizeof(g));
    int found = -1;
    if (glob("/sys/class/block/mmcblk*p1", 0, NULL, &g) == 0) {
        for (size_t i = 0; i < g.gl_pathc; i++) {
            const char *path = g.gl_pathv[i];
            const char *name = strrchr(path, '/');
            name = name ? name + 1 : path;
            if (!strncmp(name, "mmcblk0", 7)) continue; /* eMMC */
            char dev[160];
            snprintf(dev, sizeof(dev), "/dev/block/%s", name);
            if (access(dev, F_OK) != 0) {
                char sysdev[180];
                snprintf(sysdev, sizeof(sysdev), "/sys/class/block/%s/dev", name);
                FILE *f = fopen(sysdev, "re");
                unsigned maj = 0, min = 0;
                if (f && fscanf(f, "%u:%u", &maj, &min) == 2) {
                    fclose(f);
                    if (mknod(dev, S_IFBLK, makedev(maj, min)) == 0)
                        chmod(dev, 0660);
                } else if (f) {
                    fclose(f);
                }
            }
            if (access(dev, F_OK) == 0) {
                snprintf(out, cap, "%s", dev);
                found = 0;
                break;
            }
        }
    }
    globfree(&g);
    return found;
}

static int sd_ensure_card(void) {
    char dev[160];
    if (sd_device(dev, sizeof(dev)) == 0) return 0;
    if (access("/system/bin/mount.exfat", X_OK) != 0) {
        run_cmd("/bin/mount -t ext4 -o ro "
                         "/dev/block/mmcblk0p19 /system 2>/dev/null");
    }
    if (access("/system/lib/modules/icx_carddet.ko", R_OK) == 0 &&
        access("/sys/module/icx_carddet", F_OK) != 0) {
        run_cmd("/sbin/insmod "
                         "/system/lib/modules/icx_carddet.ko 2>/dev/null");
    }
    for (int i = 0; i < 10; i++) {
        if (sd_device(dev, sizeof(dev)) == 0) return 0;
        usleep(200000);
    }
    return -1;
}

int storage_sd_mount(void) {
    if (storage_ums_active() || ums_faulted()) return -1;
    char dev[160];
    if (sd_ensure_card() != 0) return -1;
    if (sd_device(dev, sizeof(dev)) != 0) return -1;
    if (mkdir("/contents_ext", 0755) != 0 && errno != EEXIST) return -1;
    char cmd[512];
    snprintf(cmd, sizeof(cmd),
             "LD_LIBRARY_PATH=/system/lib:/usr/lib "
             "PATH=/bin:/usr/bin:/system/bin "
             "/system/bin/mount.exfat %s /contents_ext 2>/dev/null", dev);
    run_cmd(cmd);
    if (!storage_sd_mounted()) {
        /* The stock helper is exFAT-only, but cards in the field are also
         * FAT32 (Sony mounts those with the kernel vfat driver).  Try vfat
         * before reporting the card unmountable. */
        snprintf(cmd, sizeof(cmd),
                 "/bin/mount -t vfat -o rw,gid=3010,fmask=0002,dmask=0002,"
                 "utf8,shortname=mixed %s /contents_ext 2>/dev/null", dev);
        run_cmd(cmd);
    }
    return storage_sd_mounted() ? 1 : -1;
}

int storage_sd_unmount(void) {
    if (!storage_sd_mounted()) return 0;
    if (umount2("/contents_ext", 0) == 0) return 0;
    run_cmd("LD_LIBRARY_PATH=/system/lib:/usr/lib "
                     "PATH=/bin:/usr/bin:/system/bin "
                     "/system/bin/umount.exfat /contents_ext");
    return storage_sd_mounted() ? -1 : 0;
}

int storage_sd_present(void) {
    char dev[160];
    return sd_device(dev, sizeof(dev)) == 0;
}

/* ------------------------------------------------------------------ */
/* USB mass storage                                                    */
/* ------------------------------------------------------------------ */

#define UMS_USB_DIR      "/sys/class/android_usb/android0"
#define UMS_FM_DIR       UMS_USB_DIR "/f_mass_storage"
#define UMS_LUN_FILE     UMS_FM_DIR "/lun/file"
#define UMS_LUN_RO       UMS_FM_DIR "/lun/ro"
#define UMS_LUN1_FILE    UMS_FM_DIR "/lun1/file"
#define UMS_LUN1_RO      UMS_FM_DIR "/lun1/ro"
#define UMS_NLUNS        UMS_FM_DIR "/nluns"
#define UMS_INQUIRY      UMS_FM_DIR "/inquiry_string"
#define UMS_MARKER       "/run/musicos/ums.active"
#define UMS_HEARTBEAT    "/run/musicos/ums.heartbeat"
#define UMS_FAULT        "/run/musicos/ums.fault"
#define UMS_GUARD        "/usr/bin/ums-guard"
#define UMS_GUARD_PID    "/run/musicos/ums-guard.pid"
#define UMS_LOG          "/opt3/musicOS/data/ums.log"

static int ums_read(const char *path, char *buf, size_t n) {
    if (!buf || n == 0) return -1;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    ssize_t r = read(fd, buf, n - 1);
    close(fd);
    if (r < 0) return -1;
    buf[r] = 0;
    while (r > 0 && (buf[r - 1] == '\n' || buf[r - 1] == '\r' ||
                     buf[r - 1] == ' ' || buf[r - 1] == '\t'))
        buf[--r] = 0;
    return 0;
}

static int ums_write(const char *path, const char *value) {
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    /* sysfs attributes such as f_mass_storage/lun/file are cleared by a
     * newline, not by a zero-length write. */
    if (!value || !value[0]) value = "\n";
    size_t len = strlen(value);
    ssize_t n = write(fd, value, len);
    close(fd);
    return n == (ssize_t)len ? 0 : -1;
}

static int ums_write_file(const char *path, const char *value) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return -1;
    size_t len = strlen(value);
    ssize_t n = write(fd, value, len);
    close(fd);
    return n == (ssize_t)len ? 0 : -1;
}

static void ums_log(const char *fmt, ...) {
    char msg[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    log_append_file(UMS_LOG, 64 * 1024, msg);
}

static void ums_set_err(char *err, size_t errn, const char *text) {
    if (err && errn) snprintf(err, errn, "%s", text ? text : "");
}

static void ums_kill_pidfile(const char *path) {
    char buf[32] = "";
    if (ums_read(path, buf, sizeof(buf)) == 0 && buf[0]) {
        int pid = atoi(buf);
        if (pid > 1) kill(pid, SIGTERM);
    }
    unlink(path);
}

static void ums_stop_services(void) {
    /* Keep adbd: mass_storage,adb is a valid composite and retaining adb
     * gives the player a way to recover without touching the device. */
    ums_kill_pidfile("/run/s92usb.pid");
    run_cmd("killall usb-watch 2>/dev/null");
}

/* The internal LUN is writable only while the host owns p29 exclusively: the
 * live vfat mount has to go, and /data is a loop file on it, so it goes first
 * (runtime users all moved to the p27 state root, ADR-0096).  Plain umount
 * only: MNT_DETACH hides the mount point while the superblock keeps running,
 * which makes the read-only fallback unreachable and lets the host write under
 * a live kernel cache (2026-12-01 评审 REV-01).  `dev` also requires that no
 * bind mount of the same block device survives; NULL skips that check. */
#define UMS_INTERNAL_DEV "/dev/block/mmcblk0p29"

static int ums_umount_retry(const char *target, const char *dev) {
    for (int i = 0; i < 6; i++) {
        if (!fsutil_mount_present(target) && !(dev && fsutil_device_mounted(dev)))
            return 0;
        umount2(target, 0);
        usleep(120 * 1000);
    }
    if (!fsutil_mount_present(target) && !(dev && fsutil_device_mounted(dev)))
        return 0;
    return -1;
}

#define UMS_CONTENTS_MOUNT \
    "/bin/mount -t vfat -o rw,gid=3010,fmask=0002,dmask=0002,codepage=437," \
    "iocharset=iso8859-1,shortname=mixed,utf8,errors=remount-ro " \
    "/dev/block/mmcblk0p29 /contents 2>/dev/null"
#define UMS_DATA_MOUNT \
    "/sbin/losetup /dev/loop1 /contents/musicOS/data.ext4 2>/dev/null; " \
    "/bin/mount -t ext4 /dev/loop1 /data 2>/dev/null"

static void ums_remount_state_volumes(void) {
    /* Decide from the mount table, never a process-local flag: the player that
     * dropped the mounts may have died and restarted (REV-03).  S00musicos
     * always mounts both at boot, so "absent" means "we dropped it". */
    if (!fsutil_mount_present("/contents")) {
        if (run_cmd(UMS_CONTENTS_MOUNT) != 0)   /* same options as S00musicos */
            run_cmd("/bin/mount -t vfat -o rw,umask=0000 " UMS_INTERNAL_DEV
                    " /contents 2>/dev/null");
        if (fsutil_mount_present("/contents")) ums_log("contents mount restored");
        else ums_log("contents remount failed");
    }
    if (!fsutil_mount_present("/data") &&
        access("/contents/musicOS/data.ext4", R_OK) == 0) {
        run_cmd(UMS_DATA_MOUNT);
        if (fsutil_mount_present("/data")) ums_log("data mount restored");
        else ums_log("data remount failed");
    }
}

static int ums_free_contents(char *err, size_t errn) {
    /* /data is a loop file on p29.  If it cannot go the host must not get a
     * writable LUN at all, so bail out before touching /contents. */
    if (ums_umount_retry("/data", NULL) != 0) {
        ums_log("/data busy; internal LUN stays read-only");
        ums_set_err(err, errn, "@i18n:STOR_RO_INTERNAL");
        return -1;
    }
    run_cmd("/sbin/losetup -d /dev/loop1 2>/dev/null");
    /* A loop device left attached caches blocks of a file the host is about to
     * modify through the FAT, so it must go before the writable export. */
    if (access("/sys/block/loop1/loop/backing_file", F_OK) == 0) {
        ums_log("loop1 still attached; internal LUN stays read-only");
        ums_set_err(err, errn, "@i18n:STOR_RO_INTERNAL");
        ums_remount_state_volumes();
        return -1;
    }
    if (ums_umount_retry("/contents", UMS_INTERNAL_DEV) != 0) {
        ums_log("/contents busy; internal LUN stays read-only");
        ums_set_err(err, errn, "@i18n:STOR_RO_INTERNAL");
        ums_remount_state_volumes();   /* give /data back, it was dropped for nothing */
        return -1;
    }
    return 0;
}

static void ums_start_services(void) {
    if (!storage_adbd_running())
        run_cmd("/etc/init.d/S91adbd start >/dev/null 2>&1");
    run_cmd("/etc/init.d/S92usb start >/dev/null 2>&1");
}

static int ums_restore_adb(void) {
    int ok = ums_write(UMS_USB_DIR "/enable", "0") == 0;
    usleep(200000);
    ok &= ums_write(UMS_LUN_FILE, "") == 0;
    ok &= ums_write(UMS_LUN1_FILE, "") == 0;
    ok &= ums_write(UMS_USB_DIR "/functions", "adb") == 0;
    ok &= ums_write(UMS_USB_DIR "/enable", "1") == 0;
    usleep(300000);
    char funcs[128] = "";
    ums_read(UMS_USB_DIR "/functions", funcs, sizeof(funcs));
    return (!ok || strcmp(funcs, "adb") != 0) ? -1 : 0;   /* exact "adb" */
}
/* Rollback shared by the storage_ums_start() failure paths. */
static int ums_abort_to_adb(void) {
    /* Never remount while the LUN may still be writable by the host. */
    if (ums_restore_adb() != 0) {
        ums_set_fault();
        return -1;
    }
    ums_remount_state_volumes();
    return 0;
}

static void ums_guard_spawn(void) {
    char *const argv[] = { (char *)"sh", (char *)UMS_GUARD, NULL };
    /* Detached: 0 = started, and the script writes its own pid.  The returned
     * value is never a handle on the daemon. */
    if (proc_spawn("/bin/sh", argv, PROC_SPAWN_DETACH | PROC_SPAWN_QUIET) < 0)
        ums_log("guard fork failed: %s", strerror(errno));
    else
        ums_log("guard started");
}

static void ums_guard_stop(void) {
    ums_kill_pidfile(UMS_GUARD_PID);
}

int storage_usb_present(void) {
    char state[32] = "";
    char online[16] = "";
    int cable = 0;
    if (ums_read("/sys/class/power_supply/usb/online", online, sizeof(online)) == 0)
        cable = atoi(online) != 0;
    if (ums_read(UMS_USB_DIR "/state", state, sizeof(state)) != 0) return cable;
    if (!strcmp(state, "DISCONNECTED")) return cable;
    return 1;
}

int storage_ums_supported(void) {
    return access(UMS_USB_DIR "/enable", F_OK) == 0 &&
           access(UMS_LUN_FILE, F_OK) == 0;
}

int storage_ums_active(void) {
    return access(UMS_MARKER, F_OK) == 0;
}

void storage_ums_tick(void) {
    if (storage_ums_active()) ums_write_file(UMS_HEARTBEAT, "1\n");
}

/* The internal music volume is p29.  It is mounted at /contents at boot but
 * UMS unmounts it before handing it to the host, so the device node is the
 * stable source here (the mount may already be gone after an earlier switch). */
static int ums_internal_device(char *out, size_t cap) {
    snprintf(out, cap, UMS_INTERNAL_DEV);
    return access(out, F_OK) == 0 ? 0 : -1;
}

/* usb_mode_lock_acquire()/release() live in usb_mode_lock.c. */
static int g_ums_lock = -1;
/* Set when the gadget could not be proven back in adb-only mode.  While set,
 * mounting or re-exporting must not happen (final review P0). */
static int g_ums_faulted;

static int ums_faulted(void) {
    return g_ums_faulted || access(UMS_FAULT, F_OK) == 0;
}

static void ums_set_fault(void) {
    g_ums_faulted = 1;
    (void)ums_write_file(UMS_FAULT, "1\n");
    ums_log("UMS fault: volumes stay dropped until recovery succeeds");
}

int storage_ums_start(char *err, size_t errn) {
    if (storage_ums_active()) return 0;
    if (!storage_ums_supported()) {
        ums_log("start refused: f_mass_storage sysfs missing");
        ums_set_err(err, errn, "@i18n:STOR_NO_KERNEL_UMS");
        return -1;
    }
    if (!storage_usb_present()) {
        ums_log("start refused: usb not present");
        ums_set_err(err, errn, "@i18n:STOR_NEED_USB");
        return -1;
    }
    if (storage_sd_mounted()) {
        ums_log("start refused: SD still mounted");
        ums_set_err(err, errn, "@i18n:STOR_UNMOUNT_SD");
        return -1;
    }
    char dev[160];
    if (sd_device(dev, sizeof(dev)) != 0) {
        ums_log("start refused: no SD block device");
        ums_set_err(err, errn, "@i18n:STOR_NO_SD");
        return -1;
    }
    char internal[160] = "";
    int has_internal = ums_internal_device(internal, sizeof(internal)) == 0;
    if (mkdir("/run/musicos", 0755) != 0 && errno != EEXIST) {
        ums_log("start refused: mkdir /run/musicos: %s", strerror(errno));
        ums_set_err(err, errn, "@i18n:STOR_RUN_DIR_ERR");
        return -1;
    }
    if (ums_faulted()) {
        ums_set_err(err, errn, "@i18n:STOR_RECOVER_REBOOT");
        usb_mode_lock_release(g_ums_lock);
        g_ums_lock = -1;
        return -1;
    }
    if (ums_write_file(UMS_MARKER, dev) != 0) {
        ums_log("start refused: write %s: %s", UMS_MARKER, strerror(errno));
        ums_set_err(err, errn, "@i18n:STOR_STATE_ERR");
        return -1;
    }
    g_ums_lock = usb_mode_lock_acquire("ums");
    if (g_ums_lock < 0) {
        /* A stale flock here means a long-lived child (historically adbd)
         * inherited the lock fd from usb-recover; see the 2026-11-06 fix. */
        ums_log("start refused: USB mode lock busy (%s)", strerror(errno));
        ums_set_err(err, errn, "@i18n:STOR_USB_BUSY");
        unlink(UMS_MARKER);
        return -1;
    }

    /* The watcher/recovery scripts would restore adb as soon as the gadget
     * briefly leaves CONFIGURED; mark UMS active first, then stop them. */
    int unsafe = 0;
    int advisory = 0;
    ums_stop_services();
    usleep(300000);
    if (ums_write(UMS_USB_DIR "/enable", "0") != 0) unsafe = 1;
    usleep(200000);
    char funcs[128] = "";
    if (ums_write(UMS_NLUNS, has_internal ? "2" : "1") != 0) unsafe = 1;
    if (ums_write(UMS_LUN_RO, "0") != 0) unsafe = 1;
    if (ums_write(UMS_LUN_FILE, dev) != 0) unsafe = 1;
    if (has_internal) {
        /* p29 is exported writable only after its live mount is gone; when
         * some process still holds it we keep the old read-only export. */
        int internal_rw = ums_free_contents(err, errn) == 0;
        char ro[8] = "";
        int internal_ok = 1;
        if (ums_write(UMS_LUN1_RO, internal_rw ? "0" : "1") != 0) internal_ok = 0;
        if (internal_ok &&
            (ums_read(UMS_LUN1_RO, ro, sizeof(ro)) != 0 ||
             atoi(ro) != (internal_rw ? 0 : 1)))
            internal_ok = 0;
        if (internal_ok && ums_write(UMS_LUN1_FILE, internal) != 0)
            internal_ok = 0;
        if (!internal_ok) {
            /* Never expose a half-configured p29.  Give the mount back and
             * fall back to the SD LUN only. */
            ums_log("internal LUN unusable (ro=%s); falling back to SD only", ro);
            if (ums_write(UMS_LUN1_FILE, "") != 0) unsafe = 1;
            if (ums_write(UMS_NLUNS, "1") != 0) unsafe = 1;
            ums_remount_state_volumes();
            has_internal = 0;
            ums_set_err(err, errn, "@i18n:STOR_SD_ONLY");
            advisory = 1;
            if (ums_write(UMS_NLUNS, "1") != 0) unsafe = 1;
        } else {
            ums_log("internal LUN %s (ro=%s)",
                    internal_rw ? "writable" : "read-only", ro);
            /* ums_free_contents() left the read-only hint in err; the UI shows
             * it instead of the plain "shared" toast (REV-07). */
            if (!internal_rw) advisory = 1;
        }
    }
    if (ums_write(UMS_INQUIRY, "musicOS Storage") != 0) unsafe = 1;
    if (ums_write(UMS_USB_DIR "/idVendor", "054C") != 0) unsafe = 1;
    if (ums_write(UMS_USB_DIR "/idProduct", "0B8B") != 0) unsafe = 1;
    if (ums_write(UMS_USB_DIR "/SelfPowered", "0") != 0) unsafe = 1;
    if (ums_write(UMS_USB_DIR "/MaxPower", "500") != 0) unsafe = 1;
    if (ums_write(UMS_USB_DIR "/functions", "mass_storage,adb") != 0) unsafe = 1;
    if (unsafe) {
        /* Do not leave a half-configured gadget behind: restore adb-only and
         * report the failure instead of exposing an unverified LUN. */
        int restored = ums_abort_to_adb() == 0;
        if (restored) {
            unlink(UMS_MARKER);
            unlink(UMS_HEARTBEAT);
            ums_start_services();
        }
        ums_set_err(err, errn, "@i18n:STOR_UMS_CFG_ERR");
        ums_log("start aborted: sysfs write failed");
        usb_mode_lock_release(g_ums_lock);
        g_ums_lock = -1;
        return -1;
    }
    if (ums_write(UMS_USB_DIR "/enable", "1") != 0) {
        int restored = ums_abort_to_adb() == 0;
        if (restored) {
            unlink(UMS_MARKER);
            unlink(UMS_HEARTBEAT);
            ums_start_services();
        }
        ums_set_err(err, errn, "@i18n:STOR_UMS_EN_ERR");
        ums_log("start failed: enable write");
        usb_mode_lock_release(g_ums_lock);
        g_ums_lock = -1;
        return -1;
    }
    usleep(400000);
    ums_read(UMS_USB_DIR "/functions", funcs, sizeof(funcs));
    if (!strstr(funcs, "mass_storage")) {
        int restored = ums_abort_to_adb() == 0;
        if (restored) {
            unlink(UMS_MARKER);
            ums_start_services();
        }
        ums_set_err(err, errn, "@i18n:STOR_UMS_SWITCH_ERR");
        ums_log("start failed functions=%s", funcs);
        usb_mode_lock_release(g_ums_lock);
        g_ums_lock = -1;
        return -1;
    }
    storage_ums_tick();
    ums_guard_spawn();
    ums_log("start dev=%s internal=%s functions=%s", dev,
            has_internal ? internal : "none", funcs);
    if (!advisory) ums_set_err(err, errn, "");   /* keep degraded hint */
    return 0;
}

int storage_ums_stop(char *err, size_t errn) {
    /* Own the lock for the whole transition: a stale g_ums_lock from another
     * path must not be assumed (spec U01). */
    if (g_ums_lock < 0) {
        g_ums_lock = usb_mode_lock_acquire("ums");
        if (g_ums_lock < 0) {
            ums_set_err(err, errn, "@i18n:STOR_UMS_LOCKED");
            return -1;
        }
    }
    if (!storage_ums_active()) {
        usb_mode_lock_release(g_ums_lock);
        g_ums_lock = -1;
        ums_set_err(err, errn, "");
        return 0;
    }
    if (ums_restore_adb() != 0) {
        ums_set_fault();
        usb_mode_lock_release(g_ums_lock);
        g_ums_lock = -1;
        ums_set_err(err, errn, "@i18n:STOR_ADB_RESTORE_ERR");
        ums_log("stop restore failed");
        return -1;
    }
    g_ums_faulted = 0;
    unlink(UMS_FAULT);
    ums_write(UMS_LUN1_FILE, "");
    ums_remount_state_volumes();
    unlink(UMS_MARKER);
    unlink(UMS_HEARTBEAT);
    ums_guard_stop();
    ums_start_services();
    usb_mode_lock_release(g_ums_lock);
    g_ums_lock = -1;
    ums_log("stop");
    ums_set_err(err, errn, "");
    return 0;
}

void storage_ums_recover(void) {
    usb_mode_lock_release(g_ums_lock);
    g_ums_lock = usb_mode_lock_acquire("ums");
    if (g_ums_lock < 0) return;
    char funcs[128] = "";
    ums_read(UMS_USB_DIR "/functions", funcs, sizeof(funcs));
    if (!storage_ums_active() && !strstr(funcs, "mass_storage")) {
        usb_mode_lock_release(g_ums_lock);
        g_ums_lock = -1;
        return;
    }
    ums_guard_stop();
    if (ums_restore_adb() != 0) {   /* marker stays for the next boot */
        ums_set_fault();
        usb_mode_lock_release(g_ums_lock);
        g_ums_lock = -1;
        ums_log("recover: adb restore failed");
        return;
    }
    g_ums_faulted = 0;
    unlink(UMS_FAULT);
    ums_write(UMS_LUN1_FILE, "");
    ums_remount_state_volumes();
    unlink(UMS_MARKER);
    unlink(UMS_HEARTBEAT);
    ums_start_services();
    if (storage_sd_present()) (void)storage_sd_mount();
    usb_mode_lock_release(g_ums_lock);
    g_ums_lock = -1;
    ums_log("recover: previous UMS session restored");
}

#endif

