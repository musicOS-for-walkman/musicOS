#!/usr/bin/env bash
#
# collect-debug-log.sh - pull musicOS logs from the Walkman and scp the bundle
# to the dev host.
#
# Usage:
#   ./scripts/collect-debug-log.sh
#   ./scripts/collect-debug-log.sh --tag usb-reboot
#
# The script:
#   1. adb pulls power.log/player.log/usb.log/adbd.log/rootfs.log and configs;
#   2. grabs dmesg, /proc/last_kmsg, pstore, suspend_stats, wakeup_sources,
#      USB/UDC/battery sysfs snapshots with adb shell;
#   3. tars the bundle and (if ROOTFS_HOST is set) scp's it to the dev host.
#
# Environment:
#   ROOTFS_HOST=                   # optional remote host for scp upload
#   ROOTFS_USER=                   # optional remote ssh user (default: $USER)
#   REMOTE_DIR=             # optional remote directory; empty = scp to $HOME
#   ADB=termux-adb                 # explicit override; default tries termux-adb,
#                                  # then adb
#   ADB_SERIAL=...
#   WORKDIR=$HOME/.cache/musicos-debug
#   SCP=scp / SSH=ssh
#
# The device may reboot during collection; adb pull failures are left in the
# bundle as missing files and do not abort the remaining snapshots.

set -uo pipefail

ROOTFS_HOST="${ROOTFS_HOST:-}"
ROOTFS_USER="${ROOTFS_USER:-${USER:-}}"
REMOTE_DIR="${REMOTE_DIR:-}"
ADB_SERIAL="${ADB_SERIAL:-}"
WORKDIR="${WORKDIR:-${HOME}/.cache/musicos-debug}"
SCP_CMD="${SCP:-scp}"
SSH_CMD="${SSH:-ssh}"
TAG=""

while [ $# -gt 0 ]; do
    case "$1" in
        -h|--help)
            awk 'NR > 1 && /^set / { exit } NR > 1 { sub(/^# ?/, ""); print }' "$0"
            exit 0
            ;;
        --tag) shift; TAG="${1:-}"; shift ;;
        *) echo "collect-debug-log: unknown option: $1" >&2; exit 1 ;;
    esac
done

die() { printf 'collect-debug-log: %s\n' "$*" >&2; exit 1; }

# Prefer termux-adb (USB OTG wrapper); fall back to adb when it is absent.
if [ -n "${ADB:-}" ]; then
    ADB_CMD="$ADB"
elif command -v termux-adb >/dev/null 2>&1; then
    ADB_CMD=termux-adb
elif command -v adb >/dev/null 2>&1; then
    ADB_CMD=adb
else
    die "neither termux-adb nor adb found"
fi

command -v "$ADB_CMD" >/dev/null 2>&1 ||
    die "$ADB_CMD not found (Termux: install termux-adb or adb)"
command -v "$SCP_CMD" >/dev/null 2>&1 || die "$SCP_CMD not found"
command -v tar >/dev/null 2>&1 || die "tar not found"

adb_cmd() {
    if [ -n "$ADB_SERIAL" ]; then
        "$ADB_CMD" -s "$ADB_SERIAL" "$@"
    else
        "$ADB_CMD" "$@"
    fi
}

adb_cmd get-state >/dev/null 2>&1 || die "$ADB_CMD has no device (reboot/reconnect USB first)"

SERIAL="$(adb_cmd get-serialno 2>/dev/null | tr -d '\r' | tr -c 'A-Za-z0-9._-' '_' || true)"
[ -n "$SERIAL" ] || SERIAL="unknown"
STAMP="$(date '+%Y%m%d-%H%M%S')"
[ -n "$TAG" ] && TAG="$(printf '%s' "$TAG" | tr -c 'A-Za-z0-9._-' '_')-"
NAME="musicos-debug-${TAG}${SERIAL}-${STAMP}"
OUT="$WORKDIR/$NAME"
mkdir -p "$OUT"

log() { printf '==> %s\n' "$*"; }

pull_file() {
    src="$1"
    dst="$2"
    if adb_cmd shell "[ -e '$src' ]" >/dev/null 2>&1; then
        adb_cmd pull "$src" "$OUT/$dst" >/dev/null 2>&1 ||
            printf 'missing during pull: %s\n' "$src" >"$OUT/$dst.pull-error"
    else
        printf 'missing: %s\n' "$src" >"$OUT/$dst.missing"
    fi
}

snapshot() {
    name="$1"
    cmd="$2"
    adb_cmd shell "$cmd" >"$OUT/$name" 2>&1 || true
}

log "using adb: $ADB_CMD"
log "collecting into $OUT"
# /data/musicos is where the live logs are; /contents keeps the early-boot
# copies (2026-11-26 review P1-04).  Missing files are not an error.
pull_file /data/musicos/power.log power.log
pull_file /data/musicos/power.log.1 power.log.1
pull_file /data/musicos/player.log player.log
pull_file /data/musicos/ums.log ums.log
pull_file /data/musicos/usbdac.log usbdac.log
pull_file /data/musicos/usbdac-guard.log usbdac-guard.log
pull_file /contents/musicOS/power.log power.contents.log
pull_file /contents/musicOS/player/player.log player.contents.log
pull_file /contents/musicOS/usb.log usb.log
pull_file /contents/musicOS/adbd.log adbd.log
pull_file /contents/musicOS/rootfs.log rootfs.log
pull_file /data/musicos/power.conf power.conf
pull_file /contents/musicOS/boot.default boot.default
pull_file /etc/musicos-release musicos-release
pull_file /run/musicos/power.state power.state
# Bluetooth: the S35/S41 services and bluetoothd log here (all tmpfs, so a
# reboot loses them; collect before power cycling).
pull_file /var/log/bt.log bt.log
pull_file /var/log/bt-launcher.log bt-launcher.log
pull_file /var/log/messages messages.log

snapshot bt.txt '{
  echo "== /sys/class/bluetooth"
  ls -l /sys/class/bluetooth 2>/dev/null
  for h in /sys/class/bluetooth/hci*; do
    [ -e "$h" ] || continue
    echo "-- $h"
    for f in address name type bus; do
      printf "%s=" "$f"; cat "$h/$f" 2>/dev/null
    done
  done
  echo "== /data/BT_Addr"
  od -An -tx1 -v /data/BT_Addr 2>/dev/null | head -4
  echo "== controller BD_ADDR (Read_BD_Addr)"
  hcitool cmd 0x04 0x0009 2>&1
  echo "== hciconfig"
  hciconfig -a 2>&1
  echo "== bluetoothctl show"
  bluetoothctl show 2>&1
  echo "== bluetoothctl devices"
  bluetoothctl devices 2>&1
  echo "== bluez storage"
  find /var/lib/bluetooth -maxdepth 2 2>/dev/null
  for f in $(find /var/lib/bluetooth -maxdepth 2 -name settings 2>/dev/null); do
    echo "--- $f"; cat "$f" 2>/dev/null
  done
  echo "== bluealsa"
  ps 2>/dev/null | grep -E "bluealsa|bluetoothd"
  bluealsa-cli list-pcms 2>&1
  echo "== /var/log/bt.log (tail)"
  tail -80 /var/log/bt.log 2>/dev/null
  echo "== /var/log/bt-launcher.log (tail)"
  tail -20 /var/log/bt-launcher.log 2>/dev/null
}'

snapshot dmesg.txt 'dmesg'
snapshot last_kmsg.txt 'cat /proc/last_kmsg 2>/dev/null || echo no-last_kmsg'
snapshot pstore.txt 'ls -l /sys/fs/pstore 2>/dev/null; for f in /sys/fs/pstore/*; do [ -f "$f" ] || continue; echo "--- $f"; cat "$f"; done 2>/dev/null'
adb_cmd pull /sys/fs/pstore "$OUT/pstore" >/dev/null 2>&1 || true

adb_cmd shell 'mount -t debugfs none /sys/kernel/debug 2>/dev/null' >/dev/null 2>&1 || true
snapshot suspend_stats.txt 'cat /sys/kernel/debug/suspend_stats 2>/dev/null'
snapshot wakeup_sources.txt 'cat /sys/kernel/debug/wakeup_sources 2>/dev/null'
snapshot power_sysfs.txt 'for f in state autosleep wake_lock; do printf "%s=" "$f"; cat "/sys/power/$f" 2>/dev/null; done'
snapshot usb_sysfs.txt 'for f in enable state functions udc; do printf "%s=" "$f"; cat "/sys/class/android_usb/android0/$f" 2>/dev/null; done'
snapshot udc_sysfs.txt 'for u in /sys/class/udc/*; do [ -e "$u" ] || continue; echo "$u"; for f in current_speed soft_connect; do printf "  %s=" "$f"; cat "$u/$f" 2>/dev/null; done; done'
snapshot battery.txt 'for f in usb/online dc/online battery/status battery/capacity battery/voltage_now; do printf "%s=" "$f"; cat "/sys/class/power_supply/$f" 2>/dev/null; done'
snapshot cmdline.txt 'cat /proc/cmdline'
snapshot uptime.txt 'cat /proc/uptime'
snapshot ps.txt 'ps'
snapshot mount.txt 'mount'
snapshot df.txt 'df -h'

log "packing $NAME.tgz"
BUNDLE="$WORKDIR/$NAME.tgz"
tar -czf "$BUNDLE" -C "$WORKDIR" "$NAME" || die "tar failed"

REMOTE="$ROOTFS_USER@$ROOTFS_HOST"
if [ -n "$REMOTE_DIR" ]; then
    "$SSH_CMD" "$REMOTE" "mkdir -p '$REMOTE_DIR'" || die "ssh mkdir failed: $REMOTE_DIR"
    log "scp $BUNDLE -> $REMOTE:$REMOTE_DIR/"
    "$SCP_CMD" -p "$BUNDLE" "$REMOTE:$REMOTE_DIR/" || die "scp failed (bundle kept at $BUNDLE)"
    REMOTE_PATH="$REMOTE_DIR/$NAME.tgz"
else
    log "scp $BUNDLE -> $REMOTE:"
    "$SCP_CMD" -p "$BUNDLE" "$REMOTE:" || die "scp failed (bundle kept at $BUNDLE)"
    REMOTE_PATH="$NAME.tgz"
fi

log "done"
printf 'local : %s\n' "$BUNDLE"
printf 'remote: %s:%s\n' "$REMOTE" "$REMOTE_PATH"
printf 'unpack: tar -xzf %s\n' "$NAME.tgz"
