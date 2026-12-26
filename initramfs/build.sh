#!/bin/sh
# Build the musicOS p8 initramfs image from a stock/previous ramdisk + p8 kernel.
#
# Device binaries are no longer embedded: lcd.ko / wm_key.ko / libMali_linux.so
# are loaded at boot from the stock /system partition (p19).  The build only
# needs the p8 kernel/header and a base ramdisk, both obtainable with
# scripts/fetch-device-assets.sh.
set -eu

HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
REPO=$(dirname "$HERE")
ASSETS=${ASSETS:-"$HERE/../../.tmp/m1/dual"}
STOCK_BOOT=${STOCK_BOOT:-"$HERE/../../.tmp/m1/boot-current.img"}
BASE_ROOT=${BASE_ROOT:-}
BUILD=${BUILD:-"$HERE/build"}
OUT=${OUT:-"$HERE/out"}
ZIG=${ZIG:-zig}
PANEL_H=${PANEL_H:-800}
CC="$ZIG cc -target arm-linux-gnueabihf.2.23"

# Keep all compiler temporaries inside build/; some sandboxes/HOME setups make
# ~/.cache read-only, which otherwise breaks zig before the first compile.
mkdir -p "$BUILD/tmp" "$BUILD/zig-cache"
BUILD=$(CDPATH= cd -- "$BUILD" && pwd)
export TMPDIR="$BUILD/tmp"
export ZIG_GLOBAL_CACHE_DIR="$BUILD/zig-cache"
export ZIG_LOCAL_CACHE_DIR="$BUILD/zig-cache"

die() { echo "build.sh: $*" >&2; exit 1; }
need() { [ -e "$1" ] || die "missing $1 (set STOCK_BOOT/BASE_ROOT/ASSETS)"; }

SONY_RAMDISK="$ASSETS/sony-ramdisk.cpio.gz"
need "$STOCK_BOOT"
if [ -n "$BASE_ROOT" ]; then
    [ -d "$BASE_ROOT" ] || die "BASE_ROOT is not a directory: $BASE_ROOT"
else
    need "$SONY_RAMDISK"
fi
echo "==> stock boot: $STOCK_BOOT"
if [ -n "$BASE_ROOT" ]; then
    echo "==> base root:  $BASE_ROOT"
else
    echo "==> base root:  $SONY_RAMDISK"
fi

for c in cpio gzip python3 make "$ZIG"; do
    command -v "$c" >/dev/null 2>&1 || die "missing command: $c"
done

echo "==> generating EGL/GLES link stubs"
"$REPO/scripts/gen-egl-stub.sh" --cc "$CC" --out "$BUILD/egl-stub" \
    "$REPO/bootui/bootui.c" \
    "$REPO/player/platform/device/present_fbdev.c" \
    "$REPO/player/platform/device/present_fbdev_upload.c" \
    "$HERE/src/bootshow.c"

echo "==> building bootui"
make -B -C "$REPO/bootui" EGL_LIBS="$BUILD/egl-stub" CROSS_CC="$CC" PANEL_H="$PANEL_H"
[ "$(file -b "$REPO/bootui/bootui" | cut -d, -f1)" = "ELF 32-bit LSB executable" ] || die "bootui is not an ARM 32-bit binary"

echo "==> preparing root"
rm -rf "$BUILD/root"
mkdir -p "$BUILD/root" "$OUT"
if [ -n "$BASE_ROOT" ]; then
    cp -a "$BASE_ROOT"/. "$BUILD/root"/
else
    # Selector architecture: start from the real stock Sony ramdisk so the
    # stock init.rc and Sony root layout are preserved.
    gzip -dc "$SONY_RAMDISK" | (cd "$BUILD/root" && cpio -idm --quiet)
fi
[ -f "$BUILD/root/init" ] || die "base root has no /init"

# If starting from a stock or early musicOS ramdisk, Sony init becomes init.real.
if [ ! -f "$BUILD/root/init.real" ]; then
    mv "$BUILD/root/init" "$BUILD/root/init.real"
fi
chmod 700 "$BUILD/root/init.real"

cp "$HERE/root/init" "$HERE/root/boot.sh" "$BUILD/root/"
chmod 755 "$BUILD/root/init" "$BUILD/root/boot.sh"

# ueventd is the Sony init binary, NOT the shell /init (recursion bug).
rm -f "$BUILD/root/sbin/ueventd"
ln -s /init.real "$BUILD/root/sbin/ueventd"

# A base root may be an older musicOS image that still embeds the device blobs.
# Drop them unconditionally: the current image loads them from /system.
rm -f "$BUILD/root/lcd.ko" "$BUILD/root/wm_key.ko" \
      "$BUILD/root/lib/libMali_linux.so" \
      "$BUILD/root/lib/libEGL.so" "$BUILD/root/lib/libEGL.so.1" "$BUILD/root/lib/libEGL.so.1.4" \
      "$BUILD/root/lib/libGLESv2.so" "$BUILD/root/lib/libGLESv2.so.2" "$BUILD/root/lib/libGLESv2.so.2.0"

echo "==> installing musicOS binaries"
cp "$REPO/bootui/bootui" "$BUILD/root/bootui"
chmod 755 "$BUILD/root/bootui"

"$ZIG" cc -target arm-linux-gnueabihf.2.23 -O2 \
    -DMUSICOS_PANEL_H="$PANEL_H" \
    -o "$BUILD/root/bootshow" "$HERE/src/bootshow.c" \
    -L"$BUILD/egl-stub" -lEGL -lGLESv2 -lm
chmod 755 "$BUILD/root/bootshow"

echo "==> packing cpio"
(cd "$BUILD/root" && find . -mindepth 1 -printf '%P\0' | \
    cpio --null -o -H newc -R 0:0 --quiet) | gzip -9 -n > "$BUILD/ramdisk.cpio.gz"

echo "==> making boot image"
python3 "$HERE/mkboot.py" "$STOCK_BOOT" "$BUILD/ramdisk.cpio.gz" \
    "$OUT/boot-initramfs.img" "$OUT/boot-initramfs-16m.img"

ls -lh "$OUT/boot-initramfs.img" "$OUT/boot-initramfs-16m.img"
md5sum "$OUT/boot-initramfs.img" "$OUT/boot-initramfs-16m.img"
