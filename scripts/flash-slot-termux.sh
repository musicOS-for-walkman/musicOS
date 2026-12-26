#!/usr/bin/env bash
#
# flash-slot-termux.sh - fetch a gzipped rootfs from the dev host and write it
# to an A/B slot on the Walkman using termux-adb (or adb) from Termux.
#
# Usage:
#   ./scripts/flash-slot-termux.sh a
#   ./scripts/flash-slot-termux.sh b --default --reboot
#
# What it does:
#   1. scp rootfs-<slot>.ext4.gz, its .gz.sha256 and the uncompressed
#      .sha256 from ROOTFS_HOST;
#   2. verify the local gzip checksum;
#   3. adb push the .gz to /contents/musicOS/rootfs-<slot>.ext4.gz.new;
#   4. verify the device-side gzip checksum;
#   5. gunzip it on the device to rootfs-<slot>.ext4.new;
#   6. verify the uncompressed sha256, then move the old image to .prev
#      (timestamping an existing .prev), atomically rename and sync;
#   7. optionally set boot.default and/or reboot.
#
# Only the compressed image crosses scp/adb; the 128 MiB expansion happens on
# the device.  The build host must provide .gz + .gz.sha256 (buildroot.sh does
# this automatically; otherwise run `./scripts/buildroot.sh pack`).
#
# Environment (all optional):
#   ROOTFS_HOST=                   # remote build host (required unless ROOTFS_LOCAL is set)
#   ROOTFS_USER=                   # remote ssh user (default: $USER)
#   ROOTFS_REMOTE_DIR=Projects/walkman/musicOS/out/musicos/images
#   ROOTFS_REMOTE_IMAGE=...        # exact remote .ext4 path; overrides DIR/rootfs-<slot>
#   ROOTFS_LOCAL=...               # local .ext4 or .ext4.gz, skip scp
#   ADB=termux-adb                 # explicit override; default tries termux-adb,
#                                  # then adb
#   ADB_SERIAL=...                 # pass -s to the selected adb command
#   DEVICE_DIR=/contents/musicOS
#   WORKDIR=$HOME/.cache/musicos-flash
#   EXPECT_DEVICE=...              # zx300a|wm1a; overrides the manifest's device=
#
# The script refuses to touch the slot if any checksum is missing or mismatched,
# if the target slot is the one the device is currently running from, or if the
# image was built for the other model (2026-11-24 review BLD-01).

set -euo pipefail

ROOTFS_HOST="${ROOTFS_HOST:-}"
ROOTFS_USER="${ROOTFS_USER:-${USER:-}}"
ROOTFS_REMOTE_DIR="${ROOTFS_REMOTE_DIR:-Projects/walkman/musicOS/out/musicos/images}"
DEVICE_DIR="${DEVICE_DIR:-/contents/musicOS}"
WORKDIR="${WORKDIR:-${HOME}/.cache/musicos-flash}"
ADB_SERIAL="${ADB_SERIAL:-}"
ROOTFS_LOCAL="${ROOTFS_LOCAL:-}"
ROOTFS_REMOTE_IMAGE="${ROOTFS_REMOTE_IMAGE:-}"
MANIFEST_DEVICE=""

usage() {
    awk 'NR > 1 && /^set / { exit } NR > 1 { sub(/^# ?/, ""); print }' "$0"
}

die() {
    printf 'flash-slot: %s\n' "$*" >&2
    exit 1
}

SET_DEFAULT=0
DO_REBOOT=0
SLOT=""

while [ $# -gt 0 ]; do
    case "$1" in
        -h|--help) usage; exit 0 ;;
        --default) SET_DEFAULT=1; shift ;;
        --reboot) DO_REBOOT=1; shift ;;
        -*) die "unknown option: $1 (try --help)" ;;
        *)
            [ -z "$SLOT" ] || die "slot already set to '$SLOT'"
            SLOT="$1"
            shift
            ;;
    esac
done

case "$SLOT" in
    a|b) ;;
    *) die "usage: $0 <a|b> [--default] [--reboot]" ;;
esac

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

command -v scp >/dev/null 2>&1 || die "scp not found (Termux: pkg install openssh)"
command -v gzip >/dev/null 2>&1 || die "gzip not found"
command -v sha256sum >/dev/null 2>&1 || die "sha256sum not found"
command -v "$ADB_CMD" >/dev/null 2>&1 ||
    die "$ADB_CMD not found (Termux: install termux-adb or adb)"

mkdir -p "$WORKDIR"
printf '==> using adb: %s\n' "$ADB_CMD"
IMAGE_NAME="rootfs-${SLOT}.ext4"
GZ_NAME="$IMAGE_NAME.gz"
LOCAL_GZ="$WORKDIR/$GZ_NAME"
LOCAL_GZ_SHA="$LOCAL_GZ.sha256"
LOCAL_RAW_SHA="$WORKDIR/$IMAGE_NAME.sha256"
REMOTE_IMAGE="${ROOTFS_REMOTE_IMAGE:-$ROOTFS_REMOTE_DIR/$IMAGE_NAME}"
REMOTE_GZ="$REMOTE_IMAGE.gz"

normalize_sha() {
    # normalize_sha <sidecar> <expected-name> <dest>
    src="$1"
    name="$2"
    dst="$3"
    [ -s "$src" ] || die "missing checksum: $src"
    sum="$(awk 'NR==1 {print $1}' "$src")"
    case "$sum" in
        [0-9a-f][0-9a-f][0-9a-f][0-9a-f]*) ;;
        *) die "bad sha256 line: $src" ;;
    esac
    [ "${#sum}" -eq 64 ] || die "sha256 is not 64 hex chars in $src"
    printf '%s  %s\n' "$sum" "$name" >"$dst"
}

if [ -n "$ROOTFS_LOCAL" ]; then
    [ -f "$ROOTFS_LOCAL" ] || die "local image not found: $ROOTFS_LOCAL"
    printf '==> using local image %s\n' "$ROOTFS_LOCAL"
    # Same manifest check as the remote path: flashing a wm1a image (854-panel
    # build) onto a ZX300A leaves a black screen, and the local copy is exactly
    # the case where nobody looks at the file name (2026-11-26 review P1-07).
    local_manifest="$(dirname "$ROOTFS_LOCAL")/musicos-rootfs.manifest"
    if [ -f "$local_manifest" ]; then
        MANIFEST_DEVICE="$(sed -n 's/^device=//p' "$local_manifest" | head -n1)"
        [ -n "$MANIFEST_DEVICE" ] &&
            printf '==> local manifest device=%s\n' "$MANIFEST_DEVICE"
    fi
    case "$ROOTFS_LOCAL" in
        *.gz)
            cp -f "$ROOTFS_LOCAL" "$LOCAL_GZ"
            if [ -f "$ROOTFS_LOCAL.sha256" ]; then
                normalize_sha "$ROOTFS_LOCAL.sha256" "$GZ_NAME" "$LOCAL_GZ_SHA"
            else
                (cd "$WORKDIR" && sha256sum "$GZ_NAME") >"$LOCAL_GZ_SHA"
            fi
            raw_side="${ROOTFS_LOCAL%.gz}.sha256"
            [ -f "$raw_side" ] ||
                die "need uncompressed checksum next to local gzip: $raw_side"
            normalize_sha "$raw_side" "$IMAGE_NAME" "$LOCAL_RAW_SHA"
            ;;
        *)
            gzip -9 -n -c "$ROOTFS_LOCAL" >"$LOCAL_GZ"
            (cd "$WORKDIR" && sha256sum "$GZ_NAME") >"$LOCAL_GZ_SHA"
            if [ -f "$ROOTFS_LOCAL.sha256" ]; then
                normalize_sha "$ROOTFS_LOCAL.sha256" "$IMAGE_NAME" "$LOCAL_RAW_SHA"
            else
                (cd "$(dirname "$ROOTFS_LOCAL")" && sha256sum "$(basename "$ROOTFS_LOCAL")") >"$LOCAL_RAW_SHA"
                normalize_sha "$LOCAL_RAW_SHA" "$IMAGE_NAME" "$LOCAL_RAW_SHA"
            fi
            ;;
    esac
else
    REMOTE="$ROOTFS_USER@$ROOTFS_HOST:$REMOTE_GZ"
    printf '==> scp %s\n' "$REMOTE"
    scp -p "$REMOTE" "$WORKDIR/"
    scp -p "$REMOTE.sha256" "$WORKDIR/"
    scp -p "$ROOTFS_USER@$ROOTFS_HOST:$REMOTE_IMAGE.sha256" "$WORKDIR/"
    # The build records device=/player= next to the images; use it to catch a
    # wm1a image flashed onto a ZX300A (or the reverse).
    if scp -q -p "$ROOTFS_USER@$ROOTFS_HOST:${REMOTE_IMAGE%/*}/musicos-rootfs.manifest" \
            "$WORKDIR/musicos-rootfs.manifest" 2>/dev/null; then
        MANIFEST_DEVICE="$(sed -n 's/^device=//p' "$WORKDIR/musicos-rootfs.manifest" |
            head -n1)"
    fi
    normalize_sha "$WORKDIR/$GZ_NAME.sha256" "$GZ_NAME" "$LOCAL_GZ_SHA"
    normalize_sha "$WORKDIR/$IMAGE_NAME.sha256" "$IMAGE_NAME" "$LOCAL_RAW_SHA"
fi

[ -s "$LOCAL_GZ" ] || die "empty gzip: $LOCAL_GZ"
[ -s "$LOCAL_GZ_SHA" ] || die "missing gzip checksum: $LOCAL_GZ_SHA"
[ -s "$LOCAL_RAW_SHA" ] || die "missing uncompressed checksum: $LOCAL_RAW_SHA"

printf '==> verify local gzip checksum\n'
(cd "$WORKDIR" && sha256sum -c "$(basename "$LOCAL_GZ_SHA")")
EXPECTED_GZ="$(awk 'NR==1 {print $1}' "$LOCAL_GZ_SHA")"
EXPECTED_RAW="$(awk 'NR==1 {print $1}' "$LOCAL_RAW_SHA")"

adb_cmd() {
    if [ -n "$ADB_SERIAL" ]; then
        "$ADB_CMD" -s "$ADB_SERIAL" "$@"
    else
        "$ADB_CMD" "$@"
    fi
}

device_sha() {
    adb_cmd shell "sha256sum '$1'" | tr -d '\r' | awk 'NR==1 {print $1}'
}

# The panel framebuffer height is a hardware property, so it identifies the
# model even when the wrong rootfs is already installed (docs/devices.md).
device_model() {
    vs="$(adb_cmd shell "cat /sys/class/graphics/fb0/virtual_size 2>/dev/null" |
        tr -d '\r' | head -n1)"
    case "$vs" in
        480,2592) echo wm1a ;;
        480,2400) echo zx300a ;;
        *) echo "unknown(${vs:-?})" ;;
    esac
}

# The running root is a loop over /contents/musicOS/rootfs-<slot>.ext4, so the
# slot we must not overwrite is visible in losetup (S00 uses loop1 for /data).
running_slot() {
    adb_cmd shell "losetup -a 2>/dev/null" | tr -d '\r' |
        grep -o 'rootfs-[ab]' | head -n1 | sed 's/rootfs-//'
}

adb_cmd get-state >/dev/null 2>&1 ||
    die "$ADB_CMD has no device (check USB debugging / authorization)"

# Refuse to overwrite the image the device booted from: the swap would rename
# a file whose blocks are still the mounted root.
LIVE_SLOT="$(running_slot || true)"
if [ -n "$LIVE_SLOT" ] && [ "$LIVE_SLOT" = "$SLOT" ]; then
    die "slot $SLOT is the running root; switch to the other slot (or boot Sony) first"
fi

HW_MODEL="$(device_model)"
# The build writes device=<model> into musicos-rootfs.manifest; flashing a
# wm1a image (854-panel build) onto a ZX300A leaves a black screen.
WANT_DEVICE="${EXPECT_DEVICE:-${MANIFEST_DEVICE:-}}"
if [ -n "$WANT_DEVICE" ]; then
    printf '==> image device=%s, running device=%s\n' "$WANT_DEVICE" "$HW_MODEL"
fi
case "$HW_MODEL" in
    unknown*)
        printf '==> warning: cannot read the panel size; skipping the model check\n' >&2
        ;;
    *)
        if [ -n "$WANT_DEVICE" ] && [ "$HW_MODEL" != "$WANT_DEVICE" ]; then
            die "image is for $WANT_DEVICE but this device is $HW_MODEL"
        fi
        ;;
esac

DEV_IMAGE="$DEVICE_DIR/$IMAGE_NAME"
DEV_NEW="$DEV_IMAGE.new"
DEV_PREV="$DEV_IMAGE.prev"
DEV_GZ="$DEVICE_DIR/$GZ_NAME.new"

printf '==> push %s -> %s\n' "$LOCAL_GZ" "$DEV_GZ"
adb_cmd push "$LOCAL_GZ" "$DEV_GZ"

printf '==> verify device gzip checksum\n'
ACTUAL_GZ="$(device_sha "$DEV_GZ")"
[ "$ACTUAL_GZ" = "$EXPECTED_GZ" ] ||
    die "device gzip checksum mismatch: expected $EXPECTED_GZ, got ${ACTUAL_GZ:-<none>} (leaving $DEV_GZ)"

printf '==> gunzip on device -> %s\n' "$DEV_NEW"
adb_cmd shell "rm -f '$DEV_NEW'; set -e; gunzip -c '$DEV_GZ' > '$DEV_NEW'" ||
    die "gunzip failed on device (leaving $DEV_GZ)"

printf '==> verify uncompressed checksum\n'
ACTUAL_RAW="$(device_sha "$DEV_NEW")"
[ "$ACTUAL_RAW" = "$EXPECTED_RAW" ] ||
    die "device image checksum mismatch: expected $EXPECTED_RAW, got ${ACTUAL_RAW:-<none>} (leaving $DEV_NEW)"

adb_cmd shell "rm -f '$DEV_GZ'" >/dev/null 2>&1 || true
# Make sure the verified .new image is on media before the old name is moved:
# otherwise a power cut can leave neither the old nor a durable new image.
adb_cmd shell "sync"

printf '==> swap %s (old image kept as %s)\n' "$DEV_IMAGE" "$DEV_PREV"
# Compute the timestamp on the host: the old form put \$(date ...) inside
# single quotes on the device, so every rotation produced the same literal
# filename and overwrote the previous rollback copy.
PREV_TS="$(date +%Y%m%d-%H%M%S)-$$"
adb_cmd shell "
set -e
cd '$DEVICE_DIR'
if [ -e '$IMAGE_NAME.prev' ]; then
    if [ -e '$IMAGE_NAME.prev.$PREV_TS' ]; then
        echo 'backup target exists: $IMAGE_NAME.prev.$PREV_TS' >&2
        exit 1
    fi
    mv '$IMAGE_NAME.prev' '$IMAGE_NAME.prev.$PREV_TS'
fi
if [ -e '$IMAGE_NAME' ]; then
    mv '$IMAGE_NAME' '$IMAGE_NAME.prev'
fi
mv '$IMAGE_NAME.new' '$IMAGE_NAME'
sync
sha256sum '$IMAGE_NAME'
"

if [ "$SET_DEFAULT" -eq 1 ]; then
    printf '==> boot.default=%s\n' "$SLOT"
    adb_cmd shell "printf '%s\\n' '$SLOT' > '$DEVICE_DIR/boot.default'; sync"
fi

CURRENT_DEFAULT="$(adb_cmd shell "cat '$DEVICE_DIR/boot.default' 2>/dev/null" |
    tr -d '\r' || true)"
printf '==> done: slot %s installed, boot.default=%s\n' "$SLOT" "${CURRENT_DEFAULT:-<unset>}"
printf '    rollback: mv %s.prev %s && sync\n' "$DEV_IMAGE" "$DEV_IMAGE"

if [ "$DO_REBOOT" -eq 1 ]; then
    printf '==> reboot\n'
    adb_cmd reboot
else
    printf '    reboot the device to use the new image\n'
fi
