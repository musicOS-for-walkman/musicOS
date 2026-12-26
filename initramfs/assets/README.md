# Stock Assets Staging

No vendor binaries are committed to this directory. `initramfs/build.sh` requires only your device's stock `p8` boot image (`STOCK_BOOT`) and unpacked base ramdisk (`BASE_ROOT`).

Use [`scripts/fetch-device-assets.sh`](../../scripts/fetch-device-assets.sh) to extract both automatically from a live device or local `p8` backup instead of populating this directory by hand.

Proprietary modules and graphics libraries (`lcd.ko`, `wm_key.ko`, `libMali_linux.so`) are loaded read-only from `p19` (`/system`) at boot and do not belong here. Stock `init`, `ueventd`, `adbd`, busybox, and glibc come directly from the base ramdisk.
