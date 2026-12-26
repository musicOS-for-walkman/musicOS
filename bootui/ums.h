/* ums.h - USB mass storage (LUN) control for the bootui UMS submenu.
 *
 * bootui runs from the p8 initramfs, before the stock init and before any
 * musicOS service.  It therefore drives Sony's legacy android_usb gadget
 * directly (the same gadget the player later reconfigures for adb/UAC), so a
 * PC can mount the internal storage, read/repair the raw eMMC or read the SD
 * card without booting either OS.
 *
 * The gadget/LUN details live behind this interface so bootui.c only deals
 * with the menu state.  Host tests set UMS_SYSFS_ROOT / UMS_DEV_ROOT /
 * UMS_SKIP_* to exercise the sequence without a device.
 */
#ifndef MUSICOS_BOOTUI_UMS_H
#define MUSICOS_BOOTUI_UMS_H

#include <stddef.h>

/* Block devices behind the three selectable LUNs.  Internal storage is p29
 * (/contents, the VFAT music volume); p27 carries the musicOS slots and state
 * root under /opt3 (ADR-0095/0096) but is only reachable through the raw eMMC
 * LUN, never as its own LUN. */
#define UMS_DEV_INTERNAL "/dev/block/mmcblk0p29"
#define UMS_DEV_EMMC     "/dev/block/mmcblk0"
#define UMS_DEV_SD       "/dev/block/mmcblk1"

/* Fill the availability flags.  mmcblk0 is mknod'ed on demand; the SD card
 * probe loads Sony's card-detect module once when the node is missing. */
int ums_probe(int *has_internal, int *has_emmc, int *has_sd);

/* Expose the selected LUNs.  internal and emmc are mutually exclusive in the
 * UI; this layer only rejects an empty selection.  On failure err holds a
 * short user-facing reason and nothing is left configured/mounted.
 *
 * Safety contract: the LUNs share their block devices with /contents (p29),
 * /system (p19) and /opt3 (p27), so every mount over the exported device is
 * dropped before the LUN is attached and restored by ums_stop().  /system is
 * best-effort (bootui keeps the Mali/EGL libraries mapped there) and reported
 * through ums_warning(); /contents and /opt3 must go or the start fails. */
int ums_start(int internal, int emmc, int sd, char *err, size_t errlen);

/* Detach all LUNs, flush and restore the mounts dropped by ums_start().  Safe
 * to call when nothing is active; idempotent on a half-started gadget. */
int ums_stop(char *err, size_t errlen);

/* 1 while LUNs are attached. */
int ums_active(void);

/* Non-fatal condition of the running session, or NULL.  Currently: the raw
 * eMMC LUN is attached while /system could not be unmounted (bootui itself
 * keeps libEGL/libGLESv2 mapped from /system/lib), so /system stays mounted
 * read-only.  The UI shows this as a warning. */
const char *ums_warning(void);

#endif
