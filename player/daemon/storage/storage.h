/* storage.h - SD card and adb bring-up that the settings page needs.
 *
 * This used to live in ui.c under a `#ifdef MUSICOS_HOST` block, which forced
 * the UI translation unit to include <sys/mount.h> and <sys/sysmacros.h> and to
 * call mknod()/insmod/mount.exfat directly.  It is rootfs plumbing, not UI:
 *   - probe /proc/mounts for /contents_ext;
 *   - find the SD partition without assuming mmcblk1 vs mmcblk3, recreating a
 *     missing device node from sysfs major:minor;
 *   - load icx_carddet.ko, mount via the stock mount.exfat, and undo it;
 *   - detect a running adbd (the USB debugging switch reads this).
 *
 * The desktop build has no mmc/exfat/adb: the mount entry points report the
 * same "unavailable" answers the UI used to hardcode, so the settings rows stay
 * honest instead of pretending a card can be mounted.
 */
#ifndef PLAYER_STORAGE_H
#define PLAYER_STORAGE_H

#include <stddef.h>

/* 1 when /contents_ext is mounted. */
int storage_sd_mounted(void);

/* 1 on success, -1 when the card could not be brought up or mounted. */
int storage_sd_mount(void);

/* 0 when unmounted (or already was), -1 when it is still mounted. */
int storage_sd_unmount(void);

/* 1 when an SD partition exists in sysfs (device build); host: 0. */
int storage_sd_present(void);

/* Persisted "mount SD automatically at boot/hot-plug" flag (storage.conf). */
int storage_auto_mount_get(void);
int storage_auto_mount_set(int enabled);

/* Mount now when enabled and a card is present; throttled to 5 s.
 * Returns 1 when this call mounted the card, 0 otherwise. */
int storage_auto_mount_apply(void);

/* 1 when an adbd process exists. */
int storage_adbd_running(void);

/* ---- USB mass storage (UMS) --------------------------------------- */

/* 1 when a USB cable/host is present (android_usb state).  Host builds return
 * 0 unless MUSICOS_UMS_PREVIEW=1, which only exists for screenshots. */
int storage_usb_present(void);

/* 1 when the stock Android gadget exposes a writable mass-storage LUN. */
int storage_ums_supported(void);

/* 1 while /run/musicos/ums.active exists (also true after a player restart
 * until storage_ums_recover() runs). */
int storage_ums_active(void);

/* Expose the SD partition to the host.  The caller must stop playback, unmount
 * the SD card and drop its library root first.  The gadget is switched to
 * mass_storage only; adbd/adb-watch are stopped because they would otherwise
 * reset the USB functions.  Returns 0 on success, -1 with a reason. */
/* Cross-process USB mode ownership (UMS / USB DAC).  usb-recover uses the
 * same /run/musicos/usb-mode.lock file; acquire returns an fd to release, or
 * -1 when another mode owns the gadget. */
int usb_mode_lock_acquire(const char *owner);
void usb_mode_lock_release(int fd);

/* Expose the SD card and, when p29 can be freed, the internal storage to the
 * host.  Returns 0 when the gadget is active, -1 with a reason.
 *
 * `err` is an output for both outcomes: on -1 it holds the failure reason, and
 * on 0 it is normally empty but may keep a short advisory — the internal LUN
 * is exported read-only because /contents or /data could not be dropped.  The
 * UI must show it, so callers may not clear `err` on success. */
int storage_ums_start(char *err, size_t errn);

/* Switch back to adb-only, clear the LUN and start the USB services again.
 * Does not remount the card; the caller rescans afterwards. */
int storage_ums_stop(char *err, size_t errn);

/* Called once at player startup: restore adb/gadget and remount SD if a
 * previous player died while UMS was active.  It also re-attaches /contents
 * and /data whenever the mount table shows them missing, because the process
 * that dropped them may be a previous instance (ADR-0097). */
void storage_ums_recover(void);

/* Refresh the guard heartbeat while the UMS screen is alive. */
void storage_ums_tick(void);

/* Used/total bytes for the internal music filesystem (sd=0) or the mounted
 * SD card (sd=1).  Returns 0 and leaves both at 0 when the path is not
 * available; callers show "unavailable" rather than inventing a size. */
void storage_usage(int sd, unsigned long long *used, unsigned long long *total);

#ifdef MUSICOS_HOST
/* Host-only: pin storage_usage() to fixed numbers so --dump and --dump-gpu
 * frames do not change when the developer's disk usage does (dump-regress). */
void storage_set_usage_override(int on, unsigned long long used,
                                unsigned long long total);
#endif

#endif /* PLAYER_STORAGE_H */
