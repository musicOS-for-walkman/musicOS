#!/usr/bin/env bash
#
# Build the musicOS rootfs with Buildroot.
#
#   ./scripts/buildroot.sh                 # defconfig + build
#   ./scripts/buildroot.sh menuconfig      # edit the config
#   ./scripts/buildroot.sh savedefconfig   # dump config for review
#   ./scripts/buildroot.sh legal-info
#   ./scripts/buildroot.sh clean
#
# Environment:
#   JOBS        parallel make jobs (default: nproc)
#   OUT         output directory (default: out/musicos)
#   BR2_DL_DIR  download cache (default: build/dl)
#
# Buildroot is fetched from buildroot.org and verified against the sha256
# pinned below. The source tree lives in build/ and is not part of git;
# br2-external/ is the only part that is versioned.

set -euo pipefail

ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
BR_VERSION="$(tr -d '[:space:]' < "$ROOT/br2-external/board/musicos/buildroot-version")"
BR_SHA256="65528a544f1e07c2f5ec487beca483bd380a6af8351a45f3649a19a0e8b63de2"
BR_URL="https://buildroot.org/downloads/buildroot-$BR_VERSION.tar.gz"

BUILD_DIR="${BUILD_DIR:-$ROOT/build}"
BR_TARBALL="${BR_TARBALL:-$BUILD_DIR/download/buildroot-$BR_VERSION.tar.gz}"
BR_SRC="${BR_SRC:-$BUILD_DIR/buildroot-$BR_VERSION}"
HOST_TOOLS="$BUILD_DIR/host-tools"
# Two targets share this script; each needs its own output tree or the images
# overwrite each other (2026-11-24 review BLD-01).  out/musicos keeps the
# ZX300A tree that the player Makefile's staging paths already point at.
# The device comes in as a positional argument, $DEVICE or $MUSICOS_DEVICE, and
# leaves as BOTH environment variables: post-build.sh used to read only
# MUSICOS_DEVICE while this script exported only DEVICE, so `DEVICE=wm1a` built
# a wm1a image around the ZX300A player and then stamped `device=wm1a` into the
# manifest, fooling the flasher's model check (2026-11-26 review P0-08).
# The device may be the first argument (`buildroot.sh wm1a`) or the second
# (`buildroot.sh menuconfig wm1a`); either way it is consumed here so
# Buildroot's make never receives it as a target (P0-08).
DEVICE_ARG=""
if [ "$#" -ge 1 ] && { [ "$1" = "zx300a" ] || [ "$1" = "wm1a" ]; }; then
	DEVICE_ARG="$1"
	shift
elif [ "$#" -ge 2 ] && { [ "$2" = "zx300a" ] || [ "$2" = "wm1a" ]; }; then
	DEVICE_ARG="$2"
	_keep="$1"
	shift 2
	set -- "$_keep" "$@"
fi
DEVICE="${DEVICE:-${MUSICOS_DEVICE:-${DEVICE_ARG:-zx300a}}}"
case "$DEVICE" in
	zx300a) OUT_DEFAULT="$ROOT/out/musicos" ;;
	wm1a)   OUT_DEFAULT="$ROOT/out/musicos-wm1a" ;;
	*)
		echo "buildroot.sh: DEVICE must be zx300a or wm1a (got '$DEVICE')" >&2
		exit 2
		;;
esac
export DEVICE
export MUSICOS_DEVICE="$DEVICE"
OUT="${OUT:-$OUT_DEFAULT}"
export OUT
# post-build.sh records what it installed here; the image manifest is assembled
# from it after post-image.sh writes the checksums (P0-08).
export MUSICOS_BUILD_INFO="$OUT/images/musicos-build-info"
JOBS="${JOBS:-$(nproc)}"
BR2_DL_DIR="${BR2_DL_DIR:-$BUILD_DIR/dl}"

export BR2_DL_DIR

# Some harnesses point TMPDIR at a read-only path; keep all build temporaries
# inside the (gitignored) build directory instead.
mkdir -p "$BUILD_DIR/tmp"
export TMPDIR="$BUILD_DIR/tmp"

log() { printf '==> %s\n' "$*"; }

download() {
	url="$1"
	dst="$2"
	if [ -f "$dst" ]; then
		return 0
	fi
	mkdir -p "$(dirname -- "$dst")"
	tmp="$dst.part"
	if command -v curl >/dev/null 2>&1; then
		curl -fSL --retry 3 -o "$tmp" "$url"
	elif command -v wget >/dev/null 2>&1; then
		wget -O "$tmp" "$url"
	else
		echo "buildroot.sh: curl or wget required" >&2
		return 1
	fi
	mv "$tmp" "$dst"
}

fetch_buildroot() {
	if [ -d "$BR_SRC" ]; then
		return 0
	fi
	download "$BR_URL" "$BR_TARBALL"
	printf '%s  %s\n' "$BR_SHA256" "$BR_TARBALL" | sha256sum -c - >/dev/null
	log "extracting Buildroot $BR_VERSION"
	tar -xzf "$BR_TARBALL" -C "$BUILD_DIR"
}

# Buildroot requires a host bc binary. It is only used when a kernel is
# built, which musicOS does not do, but the dependency check is unconditional.
# Bootstrap GNU bc locally when it is missing (no root needed); GNU ed is also
# missing on some hosts, so a minimal shim ships in scripts/host-tools/.
ensure_bc() {
	if command -v bc >/dev/null 2>&1; then
		return 0
	fi
	if [ -x "$HOST_TOOLS/bin/bc" ]; then
		export PATH="$HOST_TOOLS/bin:$PATH"
		return 0
	fi

	local bc_version=1.07.1
	local bc_sha=62adfca89b0a1c0164c2cdca59ca210c1d44c3ffc46daf9931cf4942664cb02a
	local bc_tarball="$BUILD_DIR/download/bc-$bc_version.tar.gz"
	local bc_src="$BUILD_DIR/host-src/bc-$bc_version"

	log "host bc not found, bootstrapping GNU bc $bc_version into build/host-tools"
	download "https://ftp.gnu.org/gnu/bc/bc-$bc_version.tar.gz" "$bc_tarball"
	printf '%s  %s\n' "$bc_sha" "$bc_tarball" | sha256sum -c - >/dev/null
	if [ ! -d "$bc_src" ]; then
		mkdir -p "$BUILD_DIR/host-src"
		tar -xzf "$bc_tarball" -C "$BUILD_DIR/host-src"
	fi
	(
		cd "$bc_src"
		./configure --prefix="$HOST_TOOLS" --with-readline=no
		if ! command -v ed >/dev/null 2>&1; then
			export PATH="$ROOT/scripts/host-tools:$PATH"
		fi
		make -j"$JOBS"
		make install
	) >"$BUILD_DIR/host-src/bc-build.log" 2>&1 || {
		echo "buildroot.sh: bootstrap of bc failed, see $BUILD_DIR/host-src/bc-build.log" >&2
		return 1
	}
	export PATH="$HOST_TOOLS/bin:$PATH"
}

BR2_PRIMARY_SITE="${BR2_PRIMARY_SITE:-https://sources.buildroot.net}"

# Compress the A/B images for the Termux flasher.  -n keeps the output
# reproducible (no timestamp/name) and is supported by GNU/busybox gzip.
pack_gz() {
	[ -d "$OUT/images" ] || return 0
	for img in rootfs-a.ext4 rootfs-b.ext4; do
		[ -f "$OUT/images/$img" ] || continue
		log "gzip $img"
		gzip -9 -n -c "$OUT/images/$img" >"$OUT/images/$img.gz.tmp"
		mv "$OUT/images/$img.gz.tmp" "$OUT/images/$img.gz"
		(cd "$OUT/images" && sha256sum "$img.gz" >"$img.gz.sha256")
	done
}


# ADR-0100 Phase 4 removed the prebuilt single-process `musicos-player` path.
# The player is built only by the Buildroot package (daemon + launcher +
# shell + ctl), so a tree without that package must be reconfigured.

run_make() {
	# MUSICOS_DEVICE is handed to the package build so the split stack uses
	# the same panel profile as the image being built (RFS-13).
	make -C "$BR_SRC" O="$OUT" BR2_EXTERNAL="$ROOT/br2-external" \
		BR2_PRIMARY_SITE="$BR2_PRIMARY_SITE" MUSICOS_DEVICE="$DEVICE" "$@"
}

# Buildroot keeps the live configuration in $OUT/.config. Only seed it from
# br2-external/configs/musicos_defconfig when it is missing; otherwise a
# build after `menuconfig` would silently throw the user's changes away.
configure() {
	force="${1:-}"
	if [ "$force" = force ] || [ ! -f "$OUT/.config" ]; then
		run_make musicos_defconfig
	fi
}

usage() {
	cat <<'EOF'
Build the musicOS rootfs with Buildroot 2026.02.3.

  ./scripts/buildroot.sh [zx300a|wm1a]   build (defconfig if .config is missing)
  DEVICE=wm1a ./scripts/buildroot.sh     same, explicit device
  ./scripts/buildroot.sh menuconfig      edit $OUT/.config
  ./scripts/buildroot.sh savedefconfig   normalize br2-external/configs/musicos_defconfig
  ./scripts/buildroot.sh reconfigure     reset .config from br2-external/configs/musicos_defconfig
  ./scripts/buildroot.sh legal-info      write out/musicos/legal-info/
  ./scripts/buildroot.sh pack            gzip existing rootfs-a/b + sha256
  ./scripts/buildroot.sh clean           remove out/musicos only

Environment:
  DEVICE       zx300a (default) or wm1a; also accepted as $2 after the command
  JOBS         parallel make jobs (default: nproc)
  OUT          output directory (default: out/musicos for zx300a,
               out/musicos-wm1a for wm1a)
  BR2_DL_DIR   download cache (default: build/dl)
  BR2_PRIMARY_SITE  package mirror (default: https://sources.buildroot.net)

The player is built as a Buildroot package (daemon, launcher, shell, ctl);
a pre-Phase package config must be reconfigured with `reconfigure`.

Artifacts: $OUT/images/rootfs-a.ext4, rootfs-b.ext4, their .gz, sha256 files and
musicos-rootfs.manifest (which also records the player md5 + git revision).
Docs: docs/buildroot.md
EOF
}

cmd="${1:-build}"
case "$cmd" in
	build)
		fetch_buildroot
		ensure_bc
		configure
		if [ "${MUSICOS_ENABLE_FDK_AAC:-0}" = "1" ]; then
			log "internal build: enabling BlueALSA FDK-AAC (local/private builds only)"
			if ! grep -q '^BR2_PACKAGE_MUSICOS_BLUEZ_ALSA_AAC=y' "$OUT/.config" 2>/dev/null; then
				sed -i '/BR2_PACKAGE_MUSICOS_BLUEZ_ALSA_AAC/d; /BR2_PACKAGE_FDK_AAC/d' "$OUT/.config"
				printf 'BR2_PACKAGE_FDK_AAC=y\nBR2_PACKAGE_MUSICOS_BLUEZ_ALSA_AAC=y\n' >> "$OUT/.config"
				run_make olddefconfig
				run_make musicos-bluez-alsa-dirclean
			fi
		fi
		if [ "${MUSICOS_ENABLE_LDAC_DEC:-0}" = "1" ]; then
			log "internal build: enabling LDAC A2DP sink decoder (local/private builds only)"
			if ! grep -q '^BR2_PACKAGE_LIBLDAC_DECODER=y' "$OUT/.config" 2>/dev/null; then
				sed -i '/BR2_PACKAGE_LIBLDAC_DECODER/d' "$OUT/.config"
				printf 'BR2_PACKAGE_LIBLDAC_DECODER=y\n' >> "$OUT/.config"
				run_make olddefconfig
				run_make libldac-dirclean
				run_make musicos-bluez-alsa-dirclean
			fi
		fi
		# RFS-13: the player is a Buildroot package now, so the rootfs build
		# owns it.  Buildroot only watches files inside the package directory,
		# and the player's sources live outside it, so a plain `make` would ship
		# whatever object happened to be in the package build dir — exactly the
		# stale-binary bug of P0-08.  Dirclean the package first so every image
		# is built from the current work tree.
		if grep -q '^BR2_PACKAGE_MUSICOS_PLAYER=y' "$OUT/.config" 2>/dev/null; then
			log "player: Buildroot package (forced clean rebuild)"
			run_make musicos-player-dirclean
		elif [ "${MUSICOS_ALLOW_NO_PLAYER:-0}" = "1" ]; then
			log "bootstrap mode: skipping the player build (MUSICOS_ALLOW_NO_PLAYER=1)"
		else
			echo "buildroot.sh: $OUT/.config has no BR2_PACKAGE_MUSICOS_PLAYER=y" >&2
			echo "buildroot.sh: run './scripts/buildroot.sh reconfigure' (ADR-0100 Phase 4 removed the prebuilt musicos-player)" >&2
			exit 1
		fi
		if grep -q '^BR2_PACKAGE_MUSICOS_WEBD=y' "$OUT/.config" 2>/dev/null; then
			log "webd: Buildroot package (forced clean rebuild)"
			run_make musicos-webd-dirclean
		fi
		if [ -f "$OUT/target/usr/bin/adbd" ] && grep -aq "Nexus 4" "$OUT/target/usr/bin/adbd"; then
			log "android-tools: rebuilding adbd with musicOS device-identity patch"
			run_make android-tools-dirclean
		fi
		log "building (jobs=$JOBS, device=$DEVICE, out=$OUT)"
		run_make -j"$JOBS"
		pack_gz
		# Fold the build identity into the image manifest.  post-image.sh
		# truncates it with its checksum block, so the append has to happen
		# here rather than in post-build (P0-08).
		manifest="$OUT/images/musicos-rootfs.manifest"
		if [ -f "$MUSICOS_BUILD_INFO" ]; then
			if [ -f "$manifest" ]; then
				cat "$MUSICOS_BUILD_INFO" >>"$manifest"
			else
				cp "$MUSICOS_BUILD_INFO" "$manifest"
			fi
		fi
		# device=/player= are written by post-build.sh from the file it actually
		# installed, so the manifest can never disagree with the image (P0-08).
		log "artifacts:"
		ls -lh "$OUT/images/"rootfs*.ext* "$OUT/images/"*.gz* "$OUT/images/"*.manifest 2>/dev/null || true
		;;
	menuconfig|nconfig|xconfig|savedefconfig|legal-info|source)
		fetch_buildroot
		ensure_bc
		configure
		run_make "$@"
		if [ "$cmd" = "savedefconfig" ]; then
			chmod 0644 "$ROOT/br2-external/configs/musicos_defconfig"
			log "Buildroot normalized br2-external/configs/musicos_defconfig in place (comments are dropped); review git diff"
		fi
		;;
	reconfigure)
		fetch_buildroot
		ensure_bc
		configure force
		log "reset $OUT/.config from br2-external/configs/musicos_defconfig"
		;;
	pack)
		pack_gz
		;;
	clean)
		rm -rf "$OUT"
		log "removed $OUT"
		;;
	--fetch|fetch)
		fetch_buildroot
		;;
	help|-h|--help)
		usage
		;;
	*)
		# Pass arbitrary make targets through (e.g. `linux-rebuild`, `busybox-menuconfig`).
		fetch_buildroot
		ensure_bc
		run_make "$@"
		;;
esac
