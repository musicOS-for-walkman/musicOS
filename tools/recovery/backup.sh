#!/usr/bin/env bash
# ---------------------------------------------------------------------------
# walkman-backup.sh  --  full firmware backup of a Sony NW-ZX300 / ZX300A
#
# Tested against: NW-ZX300Series, fw 3.02, MT8590, Android 5.0 userdebug,
#                 adb shell running as uid 0.
#
# What it does
#   Pulls every firmware partition (p1..p28 of the internal eMMC), the two
#   eMMC boot partitions, the MBR/EBR head of the disk, and verifies each
#   copy against an md5 computed on the device itself.
#
# Why `adb pull` and not `exec-out`/`nc`
#   * `adb exec-out` is rejected by this adbd ("error: closed").
#   * `adb pull` of a block device works (~8-9 MB/s over USB2) but adbd uses
#     the old sync protocol: the file size field is 32-bit, so anything
#     >= 4 GiB is silently truncated. All firmware partitions are <= 1 GiB,
#     so they are safe; the 12.4 GiB /contents partition is copied as files.
#   * A TCP stream over `adb forward` also works but measured ~125 KB/s here,
#     so it is not used.
#
# Toolbox quirks handled below
#   * `dd` on Android 5 does not understand size suffixes: use plain numbers.
#   * `rm -f` does not exist: use `busybox rm -f`.
#   * adb shell inherits stdin, which would eat the partition list, hence
#     every adb call below gets </dev/null and the list is kept in an array.
#
# Output directory
#   parts/<name>.img      raw partition images (p1..p28, ~2.4 GiB)
#   boot0.img boot1.img   eMMC boot partitions (4 MiB each)
#   disk_head.img         first 4 MiB of mmcblk0 (MBR + partition table)
#   contents/             optional copy of the music library
#   meta/                 getprop, /proc/emmc, hashes, logs
#   manifest.json         everything needed to restore / verify later
#
# Usage
#   ./backup.sh                  # firmware + boot partitions + disk head
#   ./backup.sh --with-contents  # also copy /contents (music library)
#   ./backup.sh --with-data      # also tar /data (settings, app data)
# ---------------------------------------------------------------------------
set -euo pipefail

HERE="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
STAMP="$(date +%Y%m%d-%H%M%S)"
OUT="${OUT:-$HERE/../../../backup/$STAMP}"
WITH_CONTENTS=0
WITH_DATA=0
for a in "$@"; do
  case "$a" in
    --with-contents) WITH_CONTENTS=1 ;;
    --with-data)     WITH_DATA=1 ;;
    *) echo "unknown argument: $a" >&2; exit 2 ;;
  esac
done

log() { printf '[%s] %s\n' "$(date +%H:%M:%S)" "$*" >&2; }
die() { log "ERROR: $*"; exit 1; }
sh_() { adb shell "$@" </dev/null | tr -d '\r'; }

log "checking device"
adb get-state 2>/dev/null | grep -qx device || die "no adb device (check 'adb devices')"
sh_ id | grep -q 'uid=0' || die "adb shell is not root; this backup needs root adb"

MODEL="$(sh_ getprop ro.model.number)"
FW="$(sh_ getprop ro.sony.version)"
SERIAL="$(sh_ getprop ro.serialno)"
[[ "$MODEL" == NW-ZX300* ]] || die "unexpected model: $MODEL (script written for NW-ZX300 series)"
log "device: $MODEL  fw=$FW  serial=$SERIAL"

mkdir -p "$OUT"/{parts,meta}
exec > >(tee -a "$OUT/backup.log") 2>&1

# --- metadata --------------------------------------------------------------
log "collecting metadata"
{
  adb version </dev/null
  echo; adb shell getprop </dev/null
  echo; echo "== /proc/emmc ==";      sh_ cat /proc/emmc
  echo; echo "== /proc/partitions =="; sh_ cat /proc/partitions
  echo; echo "== df ==";               sh_ df
  echo; echo "== eMMC ids =="
  for f in size device/name device/cid device/fwrev device/hwrev device/manfid device/serial; do
    printf '%s: %s\n' "$f" "$(sh_ cat "/sys/block/mmcblk0/$f")"
  done
  echo; echo "== cmdline ==";          sh_ cat /proc/cmdline
  echo; echo "== mounts ==";           sh_ cat /proc/mounts
} > "$OUT/meta/device.txt" 2>&1

sh_ cat /proc/emmc > "$OUT/meta/proc_emmc.txt"
sed -n 's/^emmc_p\([0-9]*\): \([0-9a-f]*\) \([0-9a-f]*\) "\(.*\)"/\4\t\2\t\3\t\1/p' \
    "$OUT/meta/proc_emmc.txt" > "$OUT/meta/partitions.tsv"
[[ -s "$OUT/meta/partitions.tsv" ]] || die "could not parse /proc/emmc"
mapfile -t PARTS < "$OUT/meta/partitions.tsv"
printf '%s\n' "${PARTS[@]}"

TOTAL_SECTORS="$(sh_ cat /sys/block/mmcblk0/size)"
DISK_BYTES=$(( TOTAL_SECTORS * 512 ))
log "eMMC user area: $DISK_BYTES bytes ($TOTAL_SECTORS sectors)"

sh_ sync || true

# --- disk head (MBR + EBR chain) ------------------------------------------
log "dumping first 4 MiB of the disk (MBR/EBR)"
sh_ 'dd if=/dev/block/mmcblk0 of=/contents/.disk_head.bin bs=1048576 count=4'
adb pull /contents/.disk_head.bin "$OUT/disk_head.img" </dev/null
sh_ 'busybox rm -f /contents/.disk_head.bin'
[[ "$(stat -c %s "$OUT/disk_head.img")" == "4194304" ]] || die "disk head dump is short"
echo "disk_head.img: 4194304 bytes"

# --- partitions ------------------------------------------------------------
declare -A MD5
pull_part() {
  local name="$1" partno="$2" bytes="$3" attempt got dev_md5 host_md5
  local dst="$OUT/parts/$name.img"
  for attempt in 1 2 3; do
    adb pull "/dev/block/mmcblk0p$partno" "$dst" </dev/null > "$OUT/meta/pull_p$partno.log" 2>&1 || true
    got="$(stat -c %s "$dst" 2>/dev/null || echo 0)"
    if [[ "$got" != "$bytes" ]]; then
      log "p$partno $name: got $got bytes, expected $bytes (attempt $attempt)"
      rm -f "$dst"; continue
    fi
    host_md5="$(md5sum "$dst" | awk '{print $1}')"
    dev_md5="$(sh_ md5sum "/dev/block/mmcblk0p$partno" | awk '{print $1}')"
    if [[ "$dev_md5" == "$host_md5" ]]; then
      MD5[$partno]="$host_md5"
      printf 'p%-2s %-10s %10s bytes  %s  OK\n' "$partno" "$name" "$bytes" "$host_md5"
      return 0
    fi
    log "p$partno $name: md5 mismatch (dev=$dev_md5 host=$host_md5) attempt $attempt"
    rm -f "$dst"
  done
  printf 'p%-2s %-10s %10s bytes  FAILED\n' "$partno" "$name" "$bytes"
  return 1
}

FAILED=0
for line in "${PARTS[@]}"; do
  IFS=$'\t' read -r name start_hex nsec_hex partno <<< "$line"
  if [[ "$name" == "contents" ]]; then
    log "skip p$partno contents (12.4 GiB music storage -> use --with-contents)"
    continue
  fi
  bytes=$(( 16#$nsec_hex * 512 ))
  pull_part "$name" "$partno" "$bytes" || FAILED=1
done

# --- eMMC boot partitions --------------------------------------------------
for b in boot0 boot1; do
  for attempt in 1 2 3; do
    adb pull "/dev/block/mmcblk0$b" "$OUT/$b.img" </dev/null >/dev/null 2>&1 || true
    [[ "$(stat -c %s "$OUT/$b.img" 2>/dev/null || echo 0)" == "4194304" ]] && break
    rm -f "$OUT/$b.img"
  done
  [[ "$(stat -c %s "$OUT/$b.img" 2>/dev/null || echo 0)" == "4194304" ]] || FAILED=1
  echo "$b.img: $(stat -c %s "$OUT/$b.img" 2>/dev/null || echo missing) bytes"
done

# --- optional: /contents as files -----------------------------------------
if [[ "$WITH_CONTENTS" -eq 1 ]]; then
  log "copying /contents (music library)"
  mkdir -p "$OUT/contents"
  adb pull /contents/ "$OUT/contents/" </dev/null || true
fi

# --- optional: /data as tarball -------------------------------------------
if [[ "$WITH_DATA" -eq 1 ]]; then
  log "archiving /data"
  sh_ 'cd /data && busybox tar -czf /contents/.data.tar.gz .' || true
  adb pull /contents/.data.tar.gz "$OUT/data.tar.gz" </dev/null >/dev/null 2>&1 || true
  sh_ 'busybox rm -f /contents/.data.tar.gz'
fi

# --- manifest --------------------------------------------------------------
log "writing manifest"
{
  printf '{\n'
  printf '  "created": "%s",\n' "$(date -Iseconds)"
  printf '  "model": "%s",\n' "$MODEL"
  printf '  "firmware": "%s",\n' "$FW"
  printf '  "serial": "%s",\n' "$SERIAL"
  printf '  "emmc_bytes": %s,\n' "$DISK_BYTES"
  printf '  "note": "p29/contents is not dumped as a raw image; it holds the music library",\n'
  printf '  "partitions": [\n'
  first=1
  for line in "${PARTS[@]}"; do
    IFS=$'\t' read -r name start_hex nsec_hex partno <<< "$line"
    [[ -f "$OUT/parts/$name.img" ]] || continue
    [[ $first -eq 1 ]] || printf ',\n'
    first=0
    printf '    {"part": %s, "name": "%s", "start_sector": %s, "sectors": %s, "bytes": %s, "md5": "%s", "file": "parts/%s.img"}' \
      "$partno" "$name" "$(( 16#$start_hex ))" "$(( 16#$nsec_hex ))" "$(( 16#$nsec_hex * 512 ))" "${MD5[$partno]:-}" "$name"
  done
  printf '\n  ],\n'
  printf '  "extra": [\n'
  efirst=1
  for b in boot0 boot1 disk_head; do
    f="$OUT/$b.img"; [[ -f "$f" ]] || continue
    [[ $efirst -eq 1 ]] || printf ',\n'
    efirst=0
    printf '    {"name": "%s", "bytes": %s, "md5": "%s"}' "$b" "$(stat -c %s "$f")" "$(md5sum "$f" | awk '{print $1}')"
  done
  printf '\n  ]\n}\n'
} > "$OUT/manifest.json"

du -sh "$OUT"
[[ "$FAILED" -eq 0 ]] || die "some partitions failed; see $OUT/meta/"
log "done -> $OUT"
