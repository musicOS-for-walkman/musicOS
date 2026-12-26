#!/bin/sh
# Build touch60.ko against the kernel tree already prepared in this workspace.
# Does not touch the device.
set -e

HERE=$(cd "$(dirname "$0")" && pwd)
WS=$(cd "$HERE/../../.." && pwd)

KERNEL_SRC=${KERNEL_SRC:-$WS/.tmp/kernel-src/linux}
KERNEL_OUT=${KERNEL_OUT:-$WS/.tmp/kbuild}
CROSS=${CROSS:-$WS/musicOS/out/musicos/host/bin/arm-buildroot-linux-gnueabihf-}
OUT=${OUT:-$WS/.tmp/touch60build}
JOBS=${JOBS:-4}

[ -d "$KERNEL_SRC" ] || { echo "missing KERNEL_SRC=$KERNEL_SRC" >&2; exit 1; }
[ -d "$KERNEL_OUT" ] || { echo "missing KERNEL_OUT=$KERNEL_OUT" >&2; exit 1; }
[ -x "${CROSS}gcc" ] || { echo "missing cross gcc: ${CROSS}gcc" >&2; exit 1; }

mkdir -p "$OUT"
cp "$HERE/touch60.c" "$HERE/Makefile" "$OUT/"

make -C "$KERNEL_SRC" O="$KERNEL_OUT" ARCH=arm CROSS_COMPILE="$CROSS" \
	M="$OUT" -j"$JOBS" modules

# Helper used by deploy.sh to capture the stock driver's abs maxima.
"${CROSS}gcc" -static -O2 -Wall -o "$OUT/touchinfo" "$HERE/touchinfo.c"

echo
echo "built: $OUT/touch60.ko"
strings "$OUT/touch60.ko" | grep '^vermagic=' || true
echo "built: $OUT/touchinfo" 
