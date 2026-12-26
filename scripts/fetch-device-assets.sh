#!/bin/sh
#
# Fetch the only device asset the initramfs build still needs: the p8 boot
# image (stock kernel + boot header + ramdisk).
#
#   scripts/fetch-device-assets.sh                 # read p8 over adb
#   scripts/fetch-device-assets.sh --p8 FILE       # use a local p8/backup
#   scripts/fetch-device-assets.sh --out DIR       # default .tmp/device-assets
#
# Outputs:
#   boot-p8.img       normalized Android boot image (STOCK_BOOT)
#   ramdisk-root/     extracted ramdisk (BASE_ROOT)
#   ramdisk.cpio.gz   raw ramdisk gzip (diagnostics)
#   meta.json         sizes/hashes/source
#   env.sh            STOCK_BOOT=... / BASE_ROOT=...
#
# lcd.ko / wm_key.ko / libMali_linux.so are NOT fetched: they are loaded from
# the device's /system partition at boot.  This script only solves the
# kernel/ramdisk bootstrap, which cannot be obtained any other way.
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
OUT=${OUT:-"$ROOT/.tmp/device-assets"}
P8=
ADB=${ADB:-}
SERIAL=${SERIAL:-}

usage() {
	cat <<'EOF'
Usage: fetch-device-assets.sh [options]

  --p8 FILE      use a local p8/boot image instead of adb
  --out DIR      output directory (default musicOS/.tmp/device-assets)
  --adb PATH     adb binary (default: termux-adb, then adb)
  --serial SN    adb serial
  -h, --help

The device path is /dev/block/mmcblk0p8.  Reading it requires root adb; the
ZX300A userdebug firmware already runs adbd as root.
EOF
}

while [ $# -gt 0 ]; do
	case "$1" in
		--p8) P8=$2; shift 2 ;;
		--out) OUT=$2; shift 2 ;;
		--adb) ADB=$2; shift 2 ;;
		--serial) SERIAL=$2; shift 2 ;;
		-h|--help) usage; exit 0 ;;
		*) echo "fetch-device-assets.sh: unknown argument: $1" >&2; usage >&2; exit 2 ;;
	esac
done

die() { echo "fetch-device-assets.sh: $*" >&2; exit 1; }
need() { [ -e "$1" ] || die "missing $1"; }

command -v python3 >/dev/null 2>&1 || die "python3 is required"
command -v gzip >/dev/null 2>&1 || die "gzip is required"
command -v cpio >/dev/null 2>&1 || die "cpio is required"

mkdir -p "$OUT"
OUT=$(CDPATH= cd -- "$OUT" && pwd)
RAW="$OUT/boot-p8.raw"
BOOT="$OUT/boot-p8.img"
RD_GZ="$OUT/ramdisk.cpio.gz"
RD_ROOT="$OUT/ramdisk-root"
META="$OUT/meta.json"
ENVFILE="$OUT/env.sh"

if [ -z "$P8" ]; then
	if [ -z "$ADB" ]; then
		if command -v termux-adb >/dev/null 2>&1; then
			ADB=termux-adb
		elif command -v adb >/dev/null 2>&1; then
			ADB=adb
		else
			die "no adb found; install adb/termux-adb or pass --p8 FILE"
		fi
	fi
	adb_run() {
		if [ -n "$SERIAL" ]; then
			"$ADB" -s "$SERIAL" "$@"
		else
			"$ADB" "$@"
		fi
	}
	REMOTE=/contents/.musicos-p8.img
	echo "==> reading p8 from device via $ADB"
	adb_run shell "dd if=/dev/block/mmcblk0p8 of=$REMOTE bs=4096" \
		|| die "dd failed (root adb required)"
	adb_run pull "$REMOTE" "$RAW" || die "adb pull failed"
	adb_run shell "busybox rm -f $REMOTE 2>/dev/null || rm -f $REMOTE" >/dev/null 2>&1 || true
else
	need "$P8"
	echo "==> using local p8: $P8"
	cp -f "$P8" "$RAW"
fi

[ -s "$RAW" ] || die "empty p8 image"

echo "==> validating boot image and extracting ramdisk"
python3 - "$RAW" "$BOOT" "$RD_GZ" "$META" <<'PY'
import hashlib, json, struct, sys, zlib

raw_path, boot_path, rd_path, meta_path = sys.argv[1:]
data = open(raw_path, "rb").read()

source_size = len(data)
# Some MTK dumps keep the 512-byte MTK header in front of the Android image.
if len(data) >= 4 and struct.unpack_from("<I", data, 0)[0] == 0x58881688:
    data = data[512:]
if data[:8] != b"ANDROID!":
    sys.exit("not an Android boot image (expected ANDROID! magic)")

kernel_size = struct.unpack_from("<I", data, 8)[0]
ramdisk_size = struct.unpack_from("<I", data, 16)[0]
page = struct.unpack_from("<I", data, 36)[0]
if page not in (2048, 4096, 8192):
    sys.exit(f"unexpected page size {page}")
if kernel_size <= 0 or kernel_size + page > len(data):
    sys.exit(f"bad kernel size {kernel_size} for {len(data)} bytes")

aligned = page + ((kernel_size + page - 1) // page) * page
rd_off = None
for i in range(aligned, min(len(data), aligned + 16 * page)):
    if data[i:i+3] == b"\x1f\x8b\x08":
        rd_off = i
        break
if rd_off is None:
    sys.exit("ramdisk gzip not found after the kernel")
gap = rd_off - aligned
# The stock header's ramdisk size sometimes includes the 512-byte gap and
# sometimes not, so do not trust it for truncation.  Let zlib find the exact end
# of the gzip stream; the partition itself is padded with zeros.
candidate = data[rd_off:]
d = zlib.decompressobj(16 + zlib.MAX_WBITS)
try:
    payload = d.decompress(candidate) + d.flush()
except zlib.error as exc:
    sys.exit(f"ramdisk gzip is corrupt: {exc}")
if not d.eof:
    sys.exit("ramdisk gzip is truncated")
consumed = len(candidate) - len(d.unused_data)
rd = candidate[:consumed]
if not rd.startswith(b"\x1f\x8b\x08"):
    sys.exit("extracted ramdisk is not gzip")
if b"TRAILER!!!" not in payload:
    sys.exit("ramdisk cpio has no TRAILER!!! (incomplete archive)")

open(boot_path, "wb").write(data)
open(rd_path, "wb").write(rd)

kernel = data[page:page + kernel_size]
meta = {
    "source_size": source_size,
    "boot_size": len(data),
    "page": page,
    "kernel_size": kernel_size,
    "kernel_sha256": hashlib.sha256(kernel).hexdigest(),
    "ramdisk_offset": rd_off,
    "header_ramdisk_size": ramdisk_size,
    "gap": gap,
    "ramdisk_size": len(rd),
    "ramdisk_payload_size": len(payload),
    "ramdisk_sha256": hashlib.sha256(rd).hexdigest(),
}
json.dump(meta, open(meta_path, "w"), indent=2, sort_keys=True)
open(meta_path, "a").write("\n")
print(f"    page={page} kernel={kernel_size} ramdisk={len(rd)} gap={gap}")
print(f"    kernel sha256={meta['kernel_sha256']}")
PY

rm -rf "$RD_ROOT"
mkdir -p "$RD_ROOT"
# Device nodes in the stock ramdisk may fail to extract as a normal user; they
# are not needed because /init creates the ones PID1 uses.
if ! gzip -dc "$RD_GZ" | (cd "$RD_ROOT" && cpio -idm --quiet 2>/dev/null); then
	die "ramdisk extraction failed"
fi
[ -f "$RD_ROOT/init" ] || die "extracted ramdisk has no /init"

if [ -e "$RD_ROOT/init.real" ] || [ -e "$RD_ROOT/bootui" ] || \
   [ -e "$RD_ROOT/boot.sh" ] || [ -e "$RD_ROOT/m1.sh" ]; then
	STATE="musicOS ramdisk (layered on the stock Sony root; not pristine)"
else
	STATE="stock Sony ramdisk"
fi

cat >"$ENVFILE" <<EOF
export STOCK_BOOT='$BOOT'
export BASE_ROOT='$RD_ROOT'
EOF

echo
echo "==> done"
echo "    state:  $STATE"
echo "    kernel: $(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["kernel_sha256"])' "$META")"
echo "    output: $OUT"
echo
echo "To build the initramfs:"
echo "    . \"$ENVFILE\""
echo "    ./initramfs/build.sh"
if [ "$STATE" != "stock Sony ramdisk" ]; then
	echo
	echo "note: p8 already contains a musicOS ramdisk.  The build uses it as"
	echo "      BASE_ROOT and keeps the stock Sony userspace; for a pristine"
	echo "      stock base, pass --p8 backup/<date>/parts/bootimg.img."
fi
