#!/usr/bin/env bash
# ---------------------------------------------------------------------------
# restore.sh  --  write partition images from a backup.sh dump back to the
#                 player over adb (use this only when the player still boots
#                 far enough to run adbd; for a dead player use the MediaTek
#                 preloader tools described in README.md).
#
# Usage:
#   ./restore.sh <backup-dir> <part> [<part> ...]
#   ./restore.sh <backup-dir> all        # every part except contents/usrdata
#   ./restore.sh <backup-dir> list
#
# Examples:
#   ./restore.sh backup/20261023-214921 bootimg recovery
#   ./restore.sh backup/20261023-214921 all
#
# Safety:
#   * refuses to run unless the device serial matches the backup manifest
#   * validates every target image against manifest bytes/md5 BEFORE writing
#   * refuses to write a partition that is mounted on the device
#   * asks for confirmation (type "yes")
#   * verifies every written partition with md5 read back from the device
# ---------------------------------------------------------------------------
set -euo pipefail

DIR="${1:-}"; shift || true
[[ -n "$DIR" && -d "$DIR" ]] || { echo "usage: $0 <backup-dir> <part...|all|list>"; exit 2; }
[[ -f "$DIR/manifest.json" ]] || { echo "no manifest.json in $DIR"; exit 2; }

log() { printf '[%s] %s\n' "$(date +%H:%M:%S)" "$*" >&2; }
die() { log "ERROR: $*"; exit 1; }
sh_() { adb shell "$@" </dev/null | tr -d '\r'; }

mapfile -t PARTS < "$DIR/meta/partitions.tsv"

part_of() {  # name -> "partno start_hex nsec_hex"
  local want="$1" name s n p
  for line in "${PARTS[@]}"; do
    IFS=$'\t' read -r name s n p <<< "$line"
    [[ "$name" == "$want" ]] && { echo "$p $s $n"; return 0; }
  done
  return 1
}

part_meta() {  # name -> "partno bytes md5 file"
  python3 -c '
import json, sys
m = json.load(open(sys.argv[1]))
for p in m.get("partitions", []):
    if p.get("name") == sys.argv[2]:
        print(p["part"], p["bytes"], p["md5"], p["file"])
        break
' "$DIR/manifest.json" "$1"
}

if [[ "${1:-}" == "list" ]]; then
  for line in "${PARTS[@]}"; do
    IFS=$'\t' read -r name s n p <<< "$line"
    printf 'p%-2s %-10s %s\n' "$p" "$name" "$( [[ -f "$DIR/parts/$name.img" ]] && echo present || echo - )"
  done
  exit 0
fi

[[ $# -ge 1 ]] || die "no partitions given"
TARGETS=()
if [[ "$1" == "all" ]]; then
  for line in "${PARTS[@]}"; do
    IFS=$'\t' read -r name s n p <<< "$line"
    case "$name" in contents|usrdata|cache|var|db|android) continue ;; esac
    [[ -f "$DIR/parts/$name.img" ]] && TARGETS+=("$name")
  done
else
  TARGETS=("$@")
fi
[[ ${#TARGETS[@]} -gt 0 ]] || die "nothing to restore"
if [[ "$1" == "all" ]]; then log "note: 'all' skips android/contents/usrdata/cache/var/db; write android explicitly or use the preloader route"; fi

MAP_MODEL="$(grep -o '"model": "[^"]*"' "$DIR/manifest.json" | cut -d'"' -f4)"
MAP_SERIAL="$(grep -o '"serial": "[^"]*"' "$DIR/manifest.json" | cut -d'"' -f4)"
DEV_MODEL="$(sh_ getprop ro.model.number)"
DEV_SERIAL="$(sh_ getprop ro.serialno)"
[[ "$DEV_MODEL" == "$MAP_MODEL" ]] || die "model mismatch: backup=$MAP_MODEL device=$DEV_MODEL"
[[ "$DEV_SERIAL" == "$MAP_SERIAL" ]] || die "serial mismatch: backup=$MAP_SERIAL device=$DEV_SERIAL"
sh_ id | grep -q 'uid=0' || die "adb shell is not root"

# Preflight every target before the first write.  A truncated/corrupted image
# must never reach a boot partition just because the earlier targets looked OK.
declare -A TARGET_PART TARGET_MD5 TARGET_IMAGE
for name in "${TARGETS[@]}"; do
  meta="$(part_meta "$name")"
  [[ -n "$meta" ]] || die "unknown partition $name"
  read -r partno exp_bytes exp_md5 pfile <<<"$meta"
  img="$DIR/$pfile"
  [[ -f "$img" ]] || die "missing image $img"
  got_bytes="$(stat -c %s "$img")"
  [[ "$got_bytes" == "$exp_bytes" ]] || die \
      "$name size mismatch: $got_bytes != $exp_bytes (truncated or wrong image)"
  got_md5="$(md5sum "$img" | awk '{print $1}')"
  [[ "$got_md5" == "$exp_md5" ]] || die \
      "$name md5 mismatch: $got_md5 != $exp_md5 (backup corrupted)"
  if sh_ "grep -q ' /dev/block/mmcblk0p$partno ' /proc/mounts"; then
    die "p$partno ($name) is mounted; refusing to write a live filesystem (use the preloader/offline route)"
  fi
  TARGET_PART[$name]="$partno"
  TARGET_MD5[$name]="$exp_md5"
  TARGET_IMAGE[$name]="$img"
  log "preflight p$partno $name: $exp_bytes bytes, md5 $exp_md5"
done

log "about to write to $DEV_MODEL ($DEV_SERIAL): ${TARGETS[*]}"
printf 'Type "yes" to continue: '
read -r ans
[[ "$ans" == "yes" ]] || die "aborted"

sh_ 'mkdir -p /contents/.restore'

for name in "${TARGETS[@]}"; do
  img="${TARGET_IMAGE[$name]}"
  partno="${TARGET_PART[$name]}"
  want_md5="${TARGET_MD5[$name]}"
  log "p$partno $name: push $(stat -c %s "$img") bytes"
  adb push "$img" "/contents/.restore/$name.img" </dev/null >/dev/null
  log "p$partno $name: writing /dev/block/mmcblk0p$partno"
  sh_ "dd if=/contents/.restore/$name.img of=/dev/block/mmcblk0p$partno bs=1048576" \
      || die "p$partno $name: dd failed"
  sh_ 'sync'
  got_md5="$(sh_ md5sum "/dev/block/mmcblk0p$partno" | awk '{print $1}')"
  sh_ "busybox rm -f /contents/.restore/$name.img"
  if [[ "$got_md5" == "$want_md5" ]]; then
    log "p$partno $name: OK ($got_md5)"
  else
    die "p$partno $name: md5 mismatch after write (device=$got_md5 expected=$want_md5)"
  fi
done

sh_ 'busybox rmdir /contents/.restore 2>/dev/null'
log "done"
if [[ "${NO_REBOOT:-0}" == "1" ]]; then
  log "NO_REBOOT=1, not rebooting"
else
  log "rebooting"
  sh_ reboot || true
fi
