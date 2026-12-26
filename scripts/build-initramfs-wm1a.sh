#!/bin/sh
# Build the musicOS p8 initramfs for NW-WM1A from a stock p8 + stock ramdisk.
#
# Defaults assume the 2026-11-01 device assets extracted under
#   <workspace>/.tmp/wm1a/p8-stock.img
#   <workspace>/.tmp/wm1a/rd-stock/
# Override STOCK_BOOT / BASE_ROOT when using another dump.
#
# Output: initramfs/out/wm1a/boot-initramfs-wm1a[-16m].img
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
WS=$(CDPATH= cd -- "$ROOT/.." && pwd)
STOCK_BOOT=${STOCK_BOOT:-"$WS/.tmp/wm1a/p8-stock.img"}
BASE_ROOT=${BASE_ROOT:-"$WS/.tmp/wm1a/rd-stock"}
OUT=${OUT:-"$ROOT/initramfs/out/wm1a"}

[ -f "$STOCK_BOOT" ] || { echo "missing STOCK_BOOT=$STOCK_BOOT" >&2; exit 1; }
[ -d "$BASE_ROOT" ] || { echo "missing BASE_ROOT=$BASE_ROOT" >&2; exit 1; }

echo "==> WM1A stock p8: $STOCK_BOOT"
echo "==> WM1A ramdisk: $BASE_ROOT"
mkdir -p "$OUT"

STOCK_BOOT="$STOCK_BOOT" BASE_ROOT="$BASE_ROOT" OUT="$OUT" PANEL_H=854 \
    "$ROOT/initramfs/build.sh"

mv "$OUT/boot-initramfs.img" "$OUT/boot-initramfs-wm1a.img"
mv "$OUT/boot-initramfs-16m.img" "$OUT/boot-initramfs-wm1a-16m.img"

echo
echo "==> WM1A initramfs outputs"
ls -lh "$OUT/boot-initramfs-wm1a.img" "$OUT/boot-initramfs-wm1a-16m.img"
md5sum "$OUT/boot-initramfs-wm1a.img" "$OUT/boot-initramfs-wm1a-16m.img"
