#!/bin/sh
#
# musicOS post-image: produce the A/B slot images and their checksums.
#
# Buildroot names the ext4 image rootfs.ext2 (with a rootfs.ext4 symlink).
# The initramfs selector looks for /contents/musicOS/rootfs-a.ext4 or
# rootfs-b.ext4, so publish both names plus sha256 files.
#
# This does NOT implement the update/rollback state machine yet (RFS-06):
# both slots initially contain the same image.

set -eu

BINARIES_DIR="$1"
BOARD_DIR="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
BR_VERSION="$(cat "$BOARD_DIR/buildroot-version")"
ROOTFS="$BINARIES_DIR/rootfs.ext2"

[ -f "$ROOTFS" ] || {
	echo "post-image: $ROOTFS not found" >&2
	exit 1
}

for slot in a b; do
	cp --sparse=always -f "$ROOTFS" "$BINARIES_DIR/rootfs-$slot.ext4"
	(
		cd "$BINARIES_DIR"
		sha256sum "rootfs-$slot.ext4" > "rootfs-$slot.ext4.sha256"
	)
done

(
	cd "$BINARIES_DIR"
	{
		echo "buildroot=$BR_VERSION"
		echo "size=$(wc -c < rootfs-a.ext4)"
		cat rootfs-a.ext4.sha256
		cat rootfs-b.ext4.sha256
	} > musicos-rootfs.manifest
)

echo "post-image: wrote rootfs-a.ext4 and rootfs-b.ext4 (Buildroot $BR_VERSION)"
