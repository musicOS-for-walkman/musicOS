#!/usr/bin/env bash
#
# Stage the HW-04i POC runtime payload on a connected device.
#
# This copies build artifacts and Sony's stock WMT launcher/libs to
# /contents/musicOS/bt (persistent vfat).  It does NOT put blobs in git and
# does NOT write NVRAM/p28.  Productization replaces the launcher/modules with
# packaged, open equivalents.
#
# Usage:
#   scripts/bt/stage-device.sh
#   BLUETOOTH_KO=... HCI_STP_KO=... LAUNCHER=... SONY_LIB_DIR=... \
#     scripts/bt/stage-device.sh
set -euo pipefail

ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)"
WORKSPACE="$(CDPATH= cd -- "$ROOT/.." && pwd)"
ADB="${ADB:-adb}"
SERIAL="${SERIAL:-0123456789ABCDEF}"
DEST="${DEST:-/contents/musicOS/bt}"

BLUETOOTH_KO="${BLUETOOTH_KO:-$WORKSPACE/.tmp/kernel-src/linux/net/bluetooth/bluetooth.ko}"
HCI_STP_KO="${HCI_STP_KO:-$WORKSPACE/.tmp/btpoc/hci_stp-clean.ko}"
WMT_SETUP="${WMT_SETUP:-$ROOT/tools/bt/wmt_setup}"
LAUNCHER="${LAUNCHER:-$WORKSPACE/.tmp/btpoc/6620_launcherA}"
SONY_LIB_DIR="${SONY_LIB_DIR:-$WORKSPACE/.tmp/btpoc/ramdisk/lib}"

for f in "$BLUETOOTH_KO" "$HCI_STP_KO" "$WMT_SETUP" "$LAUNCHER"; do
	[ -f "$f" ] || { echo "missing: $f" >&2; exit 1; }
done
[ -d "$SONY_LIB_DIR" ] || { echo "missing dir: $SONY_LIB_DIR" >&2; exit 1; }

run_adb() { "$ADB" -s "$SERIAL" "$@"; }

echo "==> creating $DEST"
run_adb shell "mkdir -p '$DEST/bin' '$DEST/lib' '$DEST/modules'"

echo "==> pushing modules"
run_adb push "$BLUETOOTH_KO" "$DEST/modules/bluetooth.ko" >/dev/null
run_adb push "$HCI_STP_KO" "$DEST/modules/hci_stp.ko" >/dev/null

echo "==> pushing wmt_setup and stock launcher"
run_adb push "$WMT_SETUP" "$DEST/bin/wmt_setup" >/dev/null
run_adb push "$LAUNCHER" "$DEST/bin/6620_launcherA" >/dev/null

echo "==> pushing Sony glibc 2.23 libs"
TMP_TAR="$(mktemp)"
TMP_LIB="$(mktemp -d)"
trap 'rm -f "$TMP_TAR"; rm -rf "$TMP_LIB"' EXIT
# vfat cannot store symlinks or hardlinks; materialize every lib as a regular
# file under its original name before packing.
cp -rL --preserve=mode,timestamps "$SONY_LIB_DIR"/. "$TMP_LIB"/
tar -C "$TMP_LIB" -cf "$TMP_TAR" .
run_adb push "$TMP_TAR" "$DEST/libs.tar" >/dev/null
run_adb shell "rm -rf '$DEST/lib' && mkdir -p '$DEST/lib' && tar -xf '$DEST/libs.tar' -C '$DEST/lib' && rm -f '$DEST/libs.tar'"
run_adb shell "chmod 755 '$DEST/bin/wmt_setup' '$DEST/bin/6620_launcherA' '$DEST/lib/ld-linux-armhf.so.3'"

echo "==> staged at $DEST"
run_adb shell "ls -l '$DEST/bin' '$DEST/modules' | head -20"
