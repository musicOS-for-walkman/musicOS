# musicOS initramfs (p8)

Reproducible `p8` boot image builder. Replaces only the ramdisk inside `p8` (`bootimg`), leaving Sony's stock 3.10.26 kernel, `boot0`, `p7`, `p19` (`/system`), and `p28` (`/data`) untouched.

## Layout

```text
initramfs/
  build.sh        # Assembles root tree, cpio archive, and 16 MiB boot image
  mkboot.py       # Reuses stock p8 header/kernel and swaps the ramdisk
  Makefile
  root/           # PID 1 /init selector and /boot.sh
  src/bootshow.c  # Minimal color fallback if bootui fails
  assets/         # Local stock ramdisk staging (.gitignore)
  build/          # Intermediate build artifacts (.gitignore)
  out/            # Output boot images (.gitignore)
```

Stock Sony binaries (`init`, `ueventd`, `adbd`, busybox, glibc) and stock `init.rc` come from your device's own `p8` ramdisk. Proprietary kernel modules and Mali EGL libraries are **not** bundled into the initramfs — at boot `/init` mounts `p19` (`/system`) read-only and loads:

```text
/system/lib/modules/lcd.ko
/system/lib/modules/wm_key.ko
/system/lib/libEGL.so      -> ... -> libMali_linux.so
/system/lib/libGLESv2.so   -> ... -> libMali_linux.so
```

## Build

Host dependencies: `cpio`, `gzip`, `python3`, `make`, `zig`. Link-only EGL/GLES stubs are generated via `scripts/gen-egl-stub.sh` and excluded from the image.

### NW-ZX300A (480×800)

```sh
cd musicOS
./scripts/fetch-device-assets.sh --p8 /path/to/backup/parts/bootimg.img
. .tmp/device-assets/env.sh
./initramfs/build.sh
```

Outputs:
- `initramfs/out/boot-initramfs.img` (~7.5 MiB)
- `initramfs/out/boot-initramfs-16m.img` (padded to 16 MiB for `flash_tool`)

### NW-WM1A (480×854)

WM1A shares the same `p8`/`p19`/`p29` offsets as ZX300A, using WM1A's stock `p8` and `PANEL_H=854`:

```sh
STOCK_BOOT=/path/to/wm1a-p8-stock.img BASE_ROOT=/path/to/wm1a-rd-stock \
  ./scripts/build-initramfs-wm1a.sh
```

Outputs:
- `initramfs/out/wm1a/boot-initramfs-wm1a.img`
- `initramfs/out/wm1a/boot-initramfs-wm1a-16m.img`

## Key Design Details

- `/init` is a minimal PID 1 shell selector; stock Sony `init` is renamed to `/init.real` (with `/sbin/ueventd` kept pointing at `/init.real`).
- Selecting **Sony Walkman** writes `boot.once=sony` and reboots so `/init` immediately runs `exec /init.real` on the original root.
- Sony's 3.10.26 kernel lacks `CONFIG_DEVTMPFS`; `/dev` is mounted as `tmpfs` with static device nodes.
- `wm_key.ko` must be loaded with `eint_num_key_wake=6` so side volume and playback keys emit evdev events.
- Before `switch_root` into musicOS, `/boot.sh` writes `boot.once=sony` as a WDT anti-bootloop guard; `S00musicos` clears it once the hardware watchdog is disabled via `/proc/wdk`.
- Rootfs slots live on `p27` (`/opt3/musicOS/rootfs-{a,b}.ext4`). `/init` mounts `p27` read-only, `/boot.sh` remounts it read-write and bind-mounts it onto `/newroot/opt3` before `switch_root /newroot /sbin/init`. On failure, `/boot.sh` cleans up mounts and runs `exec /init.real`.
- Updating musicOS rootfs slots on `p27` does **not** require reflashing `p8`; reflash `p8` only when changing `initramfs/root/` or `bootui/`.

See [bootui/README.md](../bootui/README.md) for menu controls and standalone UMS mode.

## Flashing & Rollback

Flash `p8` via MediaTek Preloader (power off, hold **`Volume -` + `Play/Pause`**, plug in USB):

```sh
# Flash musicOS p8 (use initramfs/out/wm1a/boot-initramfs-wm1a-16m.img for WM1A)
flash_tool -n -d DA.bin -a 0x2180000 -l 0x1000000 -R \
  -F musicOS/initramfs/out/boot-initramfs-16m.img

# Revert to backed-up stock p8
flash_tool -n -d DA.bin -a 0x2180000 -l 0x1000000 -R \
  -F /path/to/backup/parts/bootimg.img
```
