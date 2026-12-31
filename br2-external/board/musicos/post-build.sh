#!/bin/sh
#
# musicOS post-build: prune development files and record what was built.
# Called by Buildroot with the target directory as the first argument.

set -eu

TARGET_DIR="$1"
BOARD_DIR="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
MUSICOS_DIR="$(CDPATH= cd -- "$BOARD_DIR/../../.." && pwd)"
BR_VERSION="$(cat "$BOARD_DIR/buildroot-version")"
# buildroot.sh exports both names; accept either so a manual invocation cannot
# disagree with the tree that built us (2026-11-26 review P0-08).
DEVICE="${DEVICE:-${MUSICOS_DEVICE:-zx300a}}"
export DEVICE
export MUSICOS_DEVICE="$DEVICE"
if [ "$DEVICE" = "wm1a" ]; then
	BOARD_NAME="NW-WM1A (MT8590)"
else
	BOARD_NAME="NW-ZX300A (MT8590)"
fi

# --- release identity -----------------------------------------------------
GIT_REV="$(git -C "$MUSICOS_DIR" describe --always --dirty 2>/dev/null || echo unknown)"
cat > "$TARGET_DIR/etc/musicos-release" <<EOF
name=musicOS
board=$BOARD_NAME
device=$DEVICE
buildroot=$BR_VERSION
git=$GIT_REV
EOF



# --- mount points baked into the read-only image --------------------------
# The rootfs is mounted ro, so neither the initramfs nor S00 can create these
# directories at boot. Missing /contents was the cause of a slot-A boot hang.
# opt3 is the p27 slot/state mount (ADR-0095/0096): the image must carry the
# mount point because the initramfs can only bind an existing directory in a
# read-only root.  It used to exist on the ZX300A tree by hand, which made the
# WM1A image silently run with state=tmpfs (2026-12-01).
for d in contents contents_ext data opt3 system mnt run tmp var; do
	mkdir -p "$TARGET_DIR/$d"
done

# --- split stack verification ---------------------------------------------
# The split binaries come from the same Buildroot package as the player: a
# clean tree must produce all four, and their hashes go into the release
# manifest so the flasher cannot pair a ZX300A daemon with a WM1A shell
# (2026-12-03 split review P0-01).
for b in musicosd musicos-airplayd musicos-launcher musicos-shell musicos-ui-classic musicos-ctl; do
		if [ ! -x "$TARGET_DIR/usr/bin/$b" ]; then
			echo "post-build: split stack incomplete: /usr/bin/$b missing" >&2
			echo "post-build: the package must build daemon airplayd-dev launcher-dev shell-dev ui-classic-dev ctl-dev" >&2
			exit 1
		fi
		printf '%s=%s\n' "$b" \
			"$(md5sum "$TARGET_DIR/usr/bin/$b" | cut -d' ' -f1)" \
			>> "$TARGET_DIR/etc/musicos-release"
	done
	WATCHDOG="$TARGET_DIR/etc/init.d/S96musicosd-watchdog"
	if [ ! -x "$WATCHDOG" ]; then
		echo "post-build: split watchdog missing: $WATCHDOG" >&2
		exit 1
	fi
	printf 'watchdog=%s\n' "$(md5sum "$WATCHDOG" | cut -d' ' -f1)" \
		>> "$TARGET_DIR/etc/musicos-release"
echo "post-build: split stack installed from the Buildroot package ($DEVICE)"

# --- musicos-webd (ADR-0103) verification ---------------------------------
if grep -q '^BR2_PACKAGE_MUSICOS_WEBD=y' "$TARGET_DIR/../.config" 2>/dev/null; then
	if [ ! -x "$TARGET_DIR/usr/bin/musicos-webd" ]; then
		echo "post-build: /usr/bin/musicos-webd missing" >&2
		exit 1
	fi
	printf 'musicos-webd=%s\n' \
		"$(md5sum "$TARGET_DIR/usr/bin/musicos-webd" | cut -d' ' -f1)" \
		>> "$TARGET_DIR/etc/musicos-release"
fi

# --- Avahi dynamic service dir on read-only rootfs (ADR-0102 / ADR-0103) --
if [ -d "$TARGET_DIR/etc/avahi" ]; then
	rm -rf "$TARGET_DIR/etc/avahi/services"
	ln -s /run/avahi/services "$TARGET_DIR/etc/avahi/services"
fi

# --- out-of-tree kernel modules + helpers ---------------------------------
# All modules target Sony's stock 3.10.26 kernel (not a Buildroot kernel) and
# are built per device by scripts/build-kernel-modules.sh into
# out/kernel-modules/$DEVICE/ (override via MUSICOS_KERNEL_MOD_DIR).
# Remove stale copies from reused target trees first so a zx300a build can
# never leak CONFIG_DYNAMIC_DEBUG modules into a wm1a image.
KMOD_DIR="${MUSICOS_KERNEL_MOD_DIR:-$MUSICOS_DIR/out/kernel-modules/$DEVICE}"
REQUIRE_KMODS="${MUSICOS_REQUIRE_KERNEL_MODULES:-0}"
KMOD_MISSING=0

rm -f "$TARGET_DIR/usr/lib/musicos/cxd3778gf_tone_apply.ko" \
      "$TARGET_DIR/usr/lib/musicos/bt/bluetooth.ko" \
      "$TARGET_DIR/usr/lib/musicos/bt/hci_stp.ko" \
      "$TARGET_DIR/usr/lib/musicos/wifi/cfg80211.ko" \
      "$TARGET_DIR/usr/lib/musicos/wifi/mtk_wmt_wifi_soc.ko" \
      "$TARGET_DIR/usr/lib/musicos/wifi/wlan_mt.ko" \
      "$TARGET_DIR/usr/lib/musicos/touch60/touch60.ko" \
      "$TARGET_DIR/usr/lib/musicos/touch60/touchinfo" \
      "$TARGET_DIR/usr/lib/musicos/touch60/apply.sh"

# 1. EQ tone apply helper + stock table loader
EQ_KO="$KMOD_DIR/cxd3778gf_tone_apply.ko"
[ -f "$EQ_KO" ] || EQ_KO="$MUSICOS_DIR/kernel/cxd3778gf_tone_apply/cxd3778gf_tone_apply.ko"
EQ_TOOL="$MUSICOS_DIR/tools/eq/musicos-eq-stock"
if [ -f "$EQ_KO" ]; then
	install -D -m 0644 "$EQ_KO" \
		"$TARGET_DIR/usr/lib/musicos/cxd3778gf_tone_apply.ko"
	echo "post-build: installed CXD3778GF tone apply module"
else
	echo "post-build: EQ module missing; run scripts/build-kernel-modules.sh $DEVICE first" >&2
	KMOD_MISSING=1
fi
if [ -x "$EQ_TOOL" ]; then
	install -D -m 0755 "$EQ_TOOL" "$TARGET_DIR/usr/bin/musicos-eq-stock"
	echo "post-build: installed musicos-eq-stock"
else
	echo "post-build: musicos-eq-stock missing; build tools/eq first" >&2
fi

# 2. Bluetooth HCI over MTK STP modules + WMT runtime helpers
BT_KO_DIR="$KMOD_DIR/bt"
if [ -f "$BT_KO_DIR/bluetooth.ko" ] && [ -f "$BT_KO_DIR/hci_stp.ko" ]; then
	install -D -m 0644 "$BT_KO_DIR/bluetooth.ko" \
		"$TARGET_DIR/usr/lib/musicos/bt/bluetooth.ko"
	install -D -m 0644 "$BT_KO_DIR/hci_stp.ko" \
		"$TARGET_DIR/usr/lib/musicos/bt/hci_stp.ko"
	echo "post-build: installed $DEVICE Bluetooth kernel modules"
else
	echo "post-build: Bluetooth modules missing; run scripts/build-kernel-modules.sh $DEVICE first" >&2
	KMOD_MISSING=1
fi

WMT_SETUP="$MUSICOS_DIR/tools/bt/wmt_setup"
if [ -x "$WMT_SETUP" ]; then
	install -D -m 0755 "$WMT_SETUP" "$TARGET_DIR/usr/bin/wmt_setup"
	echo "post-build: installed wmt_setup"
else
	echo "post-build: wmt_setup missing; build tools/bt first" >&2
	KMOD_MISSING=1
fi

WMT_SHIM_DIR="$MUSICOS_DIR/tools/bt/shim"
wmt_shim_ok=1
for so in libcutils.so libglibc_bridge.so libcxxrt.so.1 libc++.so.1; do
	if [ ! -f "$WMT_SHIM_DIR/$so" ]; then
		wmt_shim_ok=0
		break
	fi
done
if [ "$wmt_shim_ok" -eq 1 ]; then
	for so in libcutils.so libglibc_bridge.so libcxxrt.so.1 libc++.so.1; do
		install -D -m 0755 "$WMT_SHIM_DIR/$so" \
			"$TARGET_DIR/usr/lib/musicos/wmt-shim/$so"
	done
	echo "post-build: installed WMT launcher shims (/usr/lib/musicos/wmt-shim)"
else
	echo "post-build: WMT launcher shims missing; run 'make -C tools/bt wmt-shim' first" >&2
	KMOD_MISSING=1
fi

# 3. CONSYS Wi-Fi out-of-tree kernel modules (ADR-0101, ZX300A & WM1A)
WIFI_KO_DIR="$KMOD_DIR/wifi"
[ -f "$WIFI_KO_DIR/wlan_mt.ko" ] || WIFI_KO_DIR="$MUSICOS_DIR/kernel/wifi/out"
if [ "$DEVICE" = "zx300a" ] || [ "$DEVICE" = "wm1a" ]; then
	wifi_ok=1
	for ko in cfg80211.ko mtk_wmt_wifi_soc.ko wlan_mt.ko; do
		if [ ! -f "$WIFI_KO_DIR/$ko" ]; then
			wifi_ok=0
			break
		fi
	done
	if [ "$wifi_ok" -eq 1 ]; then
		for ko in cfg80211.ko mtk_wmt_wifi_soc.ko wlan_mt.ko; do
			install -D -m 0644 "$WIFI_KO_DIR/$ko" \
				"$TARGET_DIR/usr/lib/musicos/wifi/$ko"
		done
		echo "post-build: installed $DEVICE CONSYS Wi-Fi modules"
	else
		echo "post-build: Wi-Fi modules missing; run scripts/build-kernel-modules.sh $DEVICE first" >&2
		KMOD_MISSING=1
	fi
fi

# 4. Opt-in 60 Hz touch delivery module + helper (off by default unless enabled)
TOUCH60_DIR="$KMOD_DIR/touch60"
TOUCH60_APPLY="$TOUCH60_DIR/apply.sh"
[ -f "$TOUCH60_APPLY" ] || TOUCH60_APPLY="$MUSICOS_DIR/kernel/touch60/apply.sh"
if [ -f "$TOUCH60_DIR/touch60.ko" ] && [ -x "$TOUCH60_DIR/touchinfo" ] && [ -f "$TOUCH60_APPLY" ]; then
	install -D -m 0644 "$TOUCH60_DIR/touch60.ko" \
		"$TARGET_DIR/usr/lib/musicos/touch60/touch60.ko"
	install -D -m 0755 "$TOUCH60_DIR/touchinfo" \
		"$TARGET_DIR/usr/lib/musicos/touch60/touchinfo"
	install -D -m 0755 "$TOUCH60_APPLY" \
		"$TARGET_DIR/usr/lib/musicos/touch60/apply.sh"
	echo "post-build: installed $DEVICE touch60 module + helper"
else
	echo "post-build: touch60 module/helper missing; run scripts/build-kernel-modules.sh $DEVICE first" >&2
	KMOD_MISSING=1
fi

if [ "$REQUIRE_KMODS" = "1" ] && [ "$KMOD_MISSING" -ne 0 ]; then
	echo "post-build: MUSICOS_REQUIRE_KERNEL_MODULES=1 but one or more kernel modules are missing" >&2
	exit 1
fi

for pair in \
	"wmt_setup:usr/bin/wmt_setup" \
	"wmt_shim_libcutils:usr/lib/musicos/wmt-shim/libcutils.so" \
	"kmod_cxd3778gf_tone_apply:usr/lib/musicos/cxd3778gf_tone_apply.ko" \
	"kmod_bluetooth:usr/lib/musicos/bt/bluetooth.ko" \
	"kmod_hci_stp:usr/lib/musicos/bt/hci_stp.ko" \
	"kmod_cfg80211:usr/lib/musicos/wifi/cfg80211.ko" \
	"kmod_mtk_wmt_wifi_soc:usr/lib/musicos/wifi/mtk_wmt_wifi_soc.ko" \
	"kmod_wlan_mt:usr/lib/musicos/wifi/wlan_mt.ko" \
	"kmod_touch60:usr/lib/musicos/touch60/touch60.ko"; do
	key="${pair%%:*}"
	rel="${pair#*:}"
	[ -f "$TARGET_DIR/$rel" ] || continue
	printf '%s=%s\n' "$key" "$(md5sum "$TARGET_DIR/$rel" | cut -d' ' -f1)" \
		>> "$TARGET_DIR/etc/musicos-release"
done

# --- build identity --------------------------------------------------------
# Written from the binary that was actually installed, so the manifest cannot
# describe a different build than the one in the rootfs.  flash-slot-termux.sh
# compares `device=` with the panel size before touching a slot
# (2026-11-26 review P0-08).
BUILD_INFO="${MUSICOS_BUILD_INFO:-}"
if [ -n "$BUILD_INFO" ]; then
	mkdir -p "$(dirname -- "$BUILD_INFO")" 2>/dev/null || true
	{
		echo "device=$DEVICE"
		echo "board=$BOARD_NAME"
		echo "buildroot=$BR_VERSION"
		echo "git=$GIT_REV"
		for b in musicosd musicos-airplayd musicos-launcher musicos-shell musicos-ui-classic musicos-ctl musicos-webd; do
				[ -x "$TARGET_DIR/usr/bin/$b" ] || continue
				printf '%s=%s\n' "$b" \
					"$(md5sum "$TARGET_DIR/usr/bin/$b" | cut -d' ' -f1)"
			done
		if [ -x "$TARGET_DIR/etc/init.d/S96musicosd-watchdog" ]; then
			printf 'watchdog=%s\n' \
				"$(md5sum "$TARGET_DIR/etc/init.d/S96musicosd-watchdog" | cut -d' ' -f1)"
		fi
		for pair in \
			"wmt_setup:usr/bin/wmt_setup" \
			"wmt_shim_libcutils:usr/lib/musicos/wmt-shim/libcutils.so" \
			"kmod_cxd3778gf_tone_apply:usr/lib/musicos/cxd3778gf_tone_apply.ko" \
			"kmod_bluetooth:usr/lib/musicos/bt/bluetooth.ko" \
			"kmod_hci_stp:usr/lib/musicos/bt/hci_stp.ko" \
			"kmod_cfg80211:usr/lib/musicos/wifi/cfg80211.ko" \
			"kmod_mtk_wmt_wifi_soc:usr/lib/musicos/wifi/mtk_wmt_wifi_soc.ko" \
			"kmod_wlan_mt:usr/lib/musicos/wifi/wlan_mt.ko" \
			"kmod_touch60:usr/lib/musicos/touch60/touch60.ko"; do
			key="${pair%%:*}"
			rel="${pair#*:}"
			[ -f "$TARGET_DIR/$rel" ] || continue
			printf '%s=%s\n' "$key" \
				"$(md5sum "$TARGET_DIR/$rel" | cut -d' ' -f1)"
		done
	} > "$BUILD_INFO"
fi

# --- Persistent SSH authorized_keys symlink on read-only rootfs -----------
mkdir -p "$TARGET_DIR/root"
chmod 0700 "$TARGET_DIR/root"
rm -rf "$TARGET_DIR/root/.ssh"
ln -s /opt3/musicOS/data/ssh "$TARGET_DIR/root/.ssh"

# --- device GL blobs are runtime-only -------------------------------------
# The default image loads libEGL/libGLESv2 -> libMali_linux.so from p19
# /system (S90player).  An incremental target tree may still contain an old
# blob from a previous build with BR2_PACKAGE_MALI_BLOB=y; do not carry it into
# the image unless the package is explicitly enabled again.
if ! grep -q '^BR2_PACKAGE_MALI_BLOB=y' "$TARGET_DIR/../.config" 2>/dev/null; then
	rm -f "$TARGET_DIR/usr/lib/libMali_linux.so" \
	      "$TARGET_DIR/usr/lib/libEGL.so" \
	      "$TARGET_DIR/usr/lib/libEGL.so.1" \
	      "$TARGET_DIR/usr/lib/libEGL.so.1.4" \
	      "$TARGET_DIR/usr/lib/libGLESv2.so" \
	      "$TARGET_DIR/usr/lib/libGLESv2.so.2" \
	      "$TARGET_DIR/usr/lib/libGLESv2.so.2.0"
fi

# --- open-source license texts & third-party notices ----------------------
# Ship musicOS license texts inside the rootfs so the device About -> Open
# Source Licenses screen and distributed images carry required notices.
LIC_DIR="$TARGET_DIR/usr/share/licenses/musicOS"
mkdir -p "$LIC_DIR"
for pair in \
	"LICENSE.md:LICENSE.md" \
	"THIRD_PARTY_NOTICES.md:THIRD_PARTY_NOTICES.md" \
	"player/COPYING:GPL-3.0-or-later.txt" \
	"player/LICENSE.md:PLAYER-LICENSE.md" \
	"player/LICENSE-EXCEPTION.md:PLAYER-LICENSE-EXCEPTION.md" \
	"player/sdk/LICENSE:SDK-MIT.txt" \
	"player/shared/wire/LICENSE:WIRE-MIT.txt" \
	"webd/LICENSE:WEBD-MIT.txt" \
	"webui/LICENSE:WEBUI-MIT.txt" \
	"LICENSES/GPL-2.0-only.txt:GPL-2.0-only.txt" \
	"LICENSES/MIT.txt:MIT.txt"; do
	src="$MUSICOS_DIR/${pair%%:*}"
	dst="$LIC_DIR/${pair#*:}"
	if [ -f "$src" ]; then
		install -m 0644 "$src" "$dst"
	fi
done

# --- prune build-only files ----------------------------------------------
rm -rf "$TARGET_DIR/usr/share/man" \
       "$TARGET_DIR/usr/share/doc" \
       "$TARGET_DIR/usr/share/info" \
       "$TARGET_DIR/usr/share/aclocal" \
       "$TARGET_DIR/usr/include" \
       "$TARGET_DIR/usr/lib/cmake" \
       "$TARGET_DIR/usr/lib/pkgconfig" \
       "$TARGET_DIR/usr/lib/lvgl" \
       "$TARGET_DIR/usr/share/lvgl"

find "$TARGET_DIR" -name '*.la' -type f -delete 2>/dev/null || true
find "$TARGET_DIR" -name '*.a' -type f -delete 2>/dev/null || true

# Empty documentation/news leftovers from packages are already covered above;
# /usr/share/alsa must stay: alsa-lib reads alsa.conf from there at runtime.

# musicOS manages Wi-Fi/SSH via S36wifi + musicosd; drop Buildroot's generic
# network, cron, and auto-start dropbear scripts.
rm -f "$TARGET_DIR/etc/init.d/S40network" \
      "$TARGET_DIR/etc/init.d/S50crond" \
      "$TARGET_DIR/etc/init.d/S50dropbear"

# Init scripts must stay executable even if the overlay was checked out on a
# filesystem/tool that dropped the mode bits.
chmod 0755 "$TARGET_DIR/etc/init.d/S00musicos" "$TARGET_DIR/etc/init.d/S15nvp" \
	"$TARGET_DIR/etc/init.d/S34wmt" "$TARGET_DIR/etc/init.d/S35bt" \
	"$TARGET_DIR/etc/init.d/S36wifi" "$TARGET_DIR/etc/init.d/S50avahi-daemon" \
	"$TARGET_DIR/etc/init.d/S89eq" \
	"$TARGET_DIR/etc/init.d/S90player" "$TARGET_DIR/etc/init.d/S91adbd" \
	"$TARGET_DIR/etc/init.d/S95player-watchdog" \
	2>/dev/null || true
chmod 0755 "$TARGET_DIR/usr/bin/player-watchdog" \
	"$TARGET_DIR/usr/bin/musicos-ssh" \
	"$TARGET_DIR/usr/bin/usb-watch" \
	"$TARGET_DIR/usr/bin/usb-mode-busy" \
	"$TARGET_DIR/usr/bin/musicos-shutdown" \
	"$TARGET_DIR/usr/bin/usb-recover" \
	"$TARGET_DIR/usr/sbin/musicos-battd" 2>/dev/null || true

# --- sanity checks --------------------------------------------------------
fail=0
for f in bin/busybox sbin/init sbin/mkfs.ext4 usr/bin/aplay \
         etc/init.d/rcS etc/init.d/S00musicos etc/musicos-release; do
	if [ ! -e "$TARGET_DIR/$f" ]; then
		echo "post-build: missing /$f" >&2
		fail=1
	fi
done

if [ ! -e "$TARGET_DIR/lib/ld-linux-armhf.so.3" ] && \
   [ ! -e "$TARGET_DIR/usr/lib/ld-linux-armhf.so.3" ]; then
	echo "post-build: missing ARM glibc loader" >&2
	fail=1
fi

if [ "$fail" -ne 0 ]; then
	echo "post-build: rootfs sanity check failed" >&2
	exit 1
fi

echo "post-build: musicOS rootfs (Buildroot $BR_VERSION, git $GIT_REV) ready"
