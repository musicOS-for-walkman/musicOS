# bootui

Text-mode boot menu and rescue console running in musicOS `p8` initramfs.

## Screenshot

<img src="screenshot.png" width="320" alt="bootui menu">

- **Display**: full-screen Mali-450 EGL fbdev at `480×800` (NW-ZX300A) or `480×854` (NW-WM1A), selected via `PANEL_H` / `MUSICOS_PANEL_H`.
- **Font**: 8×16 bitmap PSF font (`font8x16.h`, generated from `lat1-16.psfu`).
- **Menu**: `musicOS Slot-A` / `musicOS Slot-B` / `Sony Walkman` / `Boot log` / `UMS mode` / `Shutdown`.
- **Default selection**: focuses `/contents/musicOS/boot.default` (`a` / `b` / `sony`) with a 10-second countdown; selecting a target persists it and writes `/tmp/boot.choice`.
- **Input**: opens `event0..15`, reads raw touchscreen bounds via `EVIOCGABS` (`959×1599` on ZX300A, `959×1707` on WM1A), and supports side `Volume +/-` + `Play/Pause` keys when `wm_key.ko` is loaded with `eint_num_key_wake=6`.
- **Slot probing**: checks `/opt3/musicOS/rootfs-{a,b}.ext4`; missing slots display `(missing)` and auto-fallback to an available target.
- **Process lifecycle**: single-instance lock `/tmp/bootui.lock`, success marker `/tmp/bootui.ok`, logs to `/contents/musicOS/bootui.log` (falling back to `/tmp/bootui.log` when `/contents` is unmounted), exits via `_exit()` to avoid Mali EGL teardown hangs. Renders 3 frames per update for Mali triple buffering.
- **`Boot log`**: shows combined `/contents/musicOS/boot.log` and current `/tmp/boot.log`.
- **`Shutdown`**: writes `shutdown`, handled by `/boot.sh` (`poweroff -f`).

## UMS Mode

`UMS mode` exposes device block storage over USB Mass Storage without booting either Sony OS or musicOS:

```text
Internal storage
  [ ] Internal storage   (p29 /contents)
  [ ] Whole eMMC         (raw mmcblk0)
SD card
  [ ] SD card            (mmcblk1, whole card)
  [ Enable USB LUN ] / [ Stop UMS mode ]
  [ Back ]
```

- **Fixed LUN mapping**: LUN0=`/dev/block/mmcblk0p29`, LUN1=`/dev/block/mmcblk0`, LUN2=`/dev/block/mmcblk1`. `Internal storage` and `Whole eMMC` are mutually exclusive; all options default to unchecked.
- **Access**: `Internal storage` and `SD card` export writable (`ro=0`). `Whole eMMC` exports writable with a persistent red warning (host writes take effect immediately without protection).
- **Mount safety**:
  - Unmounts `/contents` before exporting `p29`; aborts and rolls back on failure.
  - Unmounts `/opt3` (`p27`) before exporting `Whole eMMC`; aborts on failure. Because `bootui` maps Mali EGL from `/system/lib`, `/system` stays mounted read-only with a red banner (`p19 /system stays mounted (ro): do not write it`).
  - While active, checkboxes lock and `Back` is disabled so you cannot enter `switch_root` with live USB LUNs. `Stop UMS mode` remounts `/contents` and `/opt3` and verifies `/proc/mounts` before re-enabling `Back`.
- **Gadget**: uses Sony's legacy `android_usb` (loading `/system/bin/load_sony_driver_early` if needed); logs to `/tmp/ums.log`.

## Build

Recommended build via `initramfs/build.sh` (generates link-only EGL/GLES stubs automatically):

```sh
cd musicOS
./initramfs/build.sh                 # 480x800 (ZX300A)
PANEL_H=854 ./initramfs/build.sh     # 480x854 (WM1A)
```

Standalone build with manual link-only stubs:

```sh
cd musicOS/bootui
../scripts/gen-egl-stub.sh \
  --cc "zig cc -target arm-linux-gnueabihf.2.23" \
  --out build/egl-stub bootui.c ../player/platform/device/present_fbdev.c
make EGL_LIBS=build/egl-stub PANEL_H=800   # or PANEL_H=854
```

Link stubs are never packaged; at runtime `libEGL.so` / `libGLESv2.so` resolve from `/system/lib` (`libMali_linux.so`).

## Host Tests & Layout Preview

```sh
make -C musicOS/bootui test               # ums.c gadget & mount tests against fake sysfs
make -C musicOS/bootui dump PANEL_H=800   # builds bootui-dump (links present_stub.c)
BOOTUI_DUMP_VIEW=ums BOOTUI_DUMP_PPM=/tmp/ums.ppm ./musicOS/bootui/bootui-dump
```

Supported `BOOTUI_DUMP_VIEW` values: `menu`, `ums`, `ums-emmc`, `ums-active`, `ums-error`, `log`.

## Initramfs Integration

- `/init` (PID 1 shell script) mounts `p19` (`/system`) read-only and loads `/system/lib/modules/lcd.ko` and `wm_key.ko eint_num_key_wake=6`.
- `/sbin/ueventd` **must** remain symlinked to `/init.real` (never to shell `/init`).
- `bootui` runs with `LD_LIBRARY_PATH=/lib:/system/lib`. If `bootui` or `/system` fails, `/boot.sh` falls back to silent default-slot boot or stock `/init.real` without reboot-looping.
