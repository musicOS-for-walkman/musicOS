#!/usr/bin/env bash
#
# Build and statically verify all out-of-tree kernel modules maintained in
# musicOS/kernel/ against Sony's stock 3.10.26 GPL kernel tree:
#
#   - cxd3778gf_tone_apply.ko  (EQ tone RAM apply helper)
#   - bluetooth.ko             (MT8590 max_page + LDAC 895-byte L2CAP MTU)
#   - hci_stp.ko               (clean-room Linux HCI over MTK STP)
#   - cfg80211.ko              (WEXT-free nl80211 wireless core)
#   - mtk_wmt_wifi_soc.ko      (/dev/wmtWifi chrdev)
#   - wlan_mt.ko               (CONSYS 2.4 GHz FullMAC driver, wlan_mac= param)
#   - touch60.ko + touchinfo   (opt-in 60 Hz touch delivery driver & helper)
#
# Usage:
#   ./scripts/build-kernel-modules.sh [zx300a|wm1a]
#
# Environment overrides:
#   DEVICE          zx300a (default) or wm1a (also accepted as $1)
#   KERNEL_TARBALL  path to Sony linux-kernel-3.10.26.tar.gz
#   STOCK_CONFIG    optional explicit kernel .config (defaults to Sony's
#                   BBDMP3_linux_debug_defconfig for zx300a and
#                   BBDMP2_linux_debug_defconfig for wm1a)
#   CROSS_COMPILE   ARMv7 toolchain prefix (defaults to Buildroot host gcc)
#   WORK_DIR        scratch kbuild tree (default: build/kernel-modules)
#   OUT_DIR         output root (default: out/kernel-modules/$DEVICE)
#   JOBS            parallel make jobs (default: nproc)
#   CLEAN           set to 1 to re-extract and re-patch the kernel source tree
#   STOCK_VMLINUX   optional extracted stock vmlinux for full symbol check
#   STOCK_WMT_KO    optional stock mtk_stp_wmt_soc.ko for full symbol check

set -euo pipefail

ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
WALKMAN_DIR="$(CDPATH= cd -- "$ROOT/.." && pwd)"

DEVICE="${1:-${DEVICE:-${MUSICOS_DEVICE:-zx300a}}}"
case "$DEVICE" in
	zx300a)
		DEFCONFIG_REL="arch/arm/configs/BBDMP3_linux_debug_defconfig"
		BR_OUT_DEFAULT="$ROOT/out/musicos"
		;;
	wm1a)
		DEFCONFIG_REL="arch/arm/configs/BBDMP2_linux_debug_defconfig"
		BR_OUT_DEFAULT="$ROOT/out/musicos-wm1a"
		;;
	*)
		echo "ERROR: DEVICE must be zx300a or wm1a (got '$DEVICE')" >&2
		exit 2
		;;
esac

KERNEL_URL="https://prodgpl.blob.core.windows.net/download/Audio/NW-ZX300/linux-kernel-3.10.26.tar.gz"
KERNEL_SHA256="9ca98ce647656fdc3d8da3d5fdfb9353ac6d230f47e5ff962d244fe060a03442"

if [ -z "${KERNEL_TARBALL:-}" ]; then
	if [ -f "$WALKMAN_DIR/.tmp/kernel-src/linux-kernel-3.10.26.tar.gz" ]; then
		KERNEL_TARBALL="$WALKMAN_DIR/.tmp/kernel-src/linux-kernel-3.10.26.tar.gz"
	else
		KERNEL_TARBALL="$ROOT/build/download/linux-kernel-3.10.26.tar.gz"
	fi
fi

if [ -z "${CROSS_COMPILE:-}" ]; then
	if [ -x "$BR_OUT_DEFAULT/host/bin/arm-buildroot-linux-gnueabihf-gcc" ]; then
		CROSS_COMPILE="$BR_OUT_DEFAULT/host/bin/arm-buildroot-linux-gnueabihf-"
	elif [ -x "$ROOT/out/musicos/host/bin/arm-buildroot-linux-gnueabihf-gcc" ]; then
		CROSS_COMPILE="$ROOT/out/musicos/host/bin/arm-buildroot-linux-gnueabihf-"
	else
		CROSS_COMPILE="arm-buildroot-linux-gnueabihf-"
	fi
fi

WORK_DIR="${WORK_DIR:-$ROOT/build/kernel-modules}"
OUT_DIR="${OUT_DIR:-$ROOT/out/kernel-modules/$DEVICE}"
JOBS="${JOBS:-$(nproc)}"
STOCK_CONFIG="${STOCK_CONFIG:-}"
STOCK_VMLINUX="${STOCK_VMLINUX:-}"
STOCK_WMT_KO="${STOCK_WMT_KO:-}"

die() { echo "ERROR: $*" >&2; exit 1; }
log() { printf '==> [kmods:%s] %s\n' "$DEVICE" "$*"; }

command -v "${CROSS_COMPILE}gcc" >/dev/null 2>&1 || die "Cross compiler not found: ${CROSS_COMPILE}gcc"

fetch_kernel_tarball() {
	if [ ! -f "$KERNEL_TARBALL" ]; then
		mkdir -p "$(dirname -- "$KERNEL_TARBALL")"
		log "downloading Sony GPL 3.10.26 kernel tarball -> $KERNEL_TARBALL"
		local tmp="$KERNEL_TARBALL.part"
		if command -v curl >/dev/null 2>&1; then
			curl -fSL --retry 3 -o "$tmp" "$KERNEL_URL"
		elif command -v wget >/dev/null 2>&1; then
			wget -O "$tmp" "$KERNEL_URL"
		else
			die "curl or wget required to fetch $KERNEL_URL"
		fi
		mv "$tmp" "$KERNEL_TARBALL"
	fi
	log "verifying kernel tarball sha256"
	printf '%s  %s\n' "$KERNEL_SHA256" "$KERNEL_TARBALL" | sha256sum -c - >/dev/null
}

set_cfg() {
	local cfg="$1" sym="$2" val="$3"
	sed -i -E "/^(# )?${sym}( is not set|=.*)\$/d" "$cfg"
	if [ "$val" = "n" ]; then
		echo "# ${sym} is not set" >> "$cfg"
	else
		echo "${sym}=${val}" >> "$cfg"
	fi
}

fetch_kernel_tarball

SRC_DIR="$WORK_DIR/src"
PATCH_STAMP="$SRC_DIR/.musicos_all_patched_v1"

log "compiler: $("${CROSS_COMPILE}gcc" --version | head -n1)"
log "work dir: $WORK_DIR"
log "out dir:  $OUT_DIR"

if [ "${CLEAN:-0}" = "1" ] || [ ! -f "$PATCH_STAMP" ]; then
	log "extracting clean Sony 3.10.26 kernel tree"
	rm -rf "$SRC_DIR" "$WORK_DIR/build-"* "$WORK_DIR/mod-"*
	mkdir -p "$SRC_DIR"
	tar -xzf "$KERNEL_TARBALL" -C "$SRC_DIR"

	log "installing compiler-gcc14.h shim"
	cp "$ROOT/kernel/patches/compiler-gcc14.h" "$SRC_DIR/include/linux/compiler-gcc14.h"

	log "applying BT and Wi-Fi kernel patches"
	for p in "$ROOT"/kernel/patches/*.patch "$ROOT"/kernel/wifi/patches/*.patch; do
		[ -f "$p" ] || continue
		log "  patch $(basename "$p")"
		patch -d "$SRC_DIR" -p1 < "$p"
	done

	touch "$PATCH_STAMP"
else
	log "reusing patched kernel tree at $SRC_DIR (set CLEAN=1 to re-extract)"
fi

BASE_CONFIG="${STOCK_CONFIG:-$SRC_DIR/$DEFCONFIG_REL}"
[ -f "$BASE_CONFIG" ] || die "Missing base kernel config: $BASE_CONFIG"
log "base config: $BASE_CONFIG"

# Keep two isolated kbuild O= trees per device:
#   1. build-$DEVICE-base: stock config + CONFIG_BT=m only (exact stock ABI
#      for bluetooth.ko, hci_stp.ko, cxd3778gf_tone_apply.ko, touch60.ko).
#   2. build-$DEVICE-wifi: stock config + WEXT-free modular Wi-Fi (exact ABI
#      enforced by kernel/wifi/verify.py).
BUILD_BASE="$WORK_DIR/build-$DEVICE-base"
BUILD_WIFI="$WORK_DIR/build-$DEVICE-wifi"
MOD_WORK="$WORK_DIR/mod-$DEVICE"
DEBUG_DIR="$OUT_DIR/debug"

rm -rf "$MOD_WORK" "$OUT_DIR"
mkdir -p "$BUILD_BASE" "$BUILD_WIFI" "$MOD_WORK" "$DEBUG_DIR/bt" "$DEBUG_DIR/wifi" "$DEBUG_DIR/touch60" \
         "$OUT_DIR/bt" "$OUT_DIR/wifi" "$OUT_DIR/touch60"

KMAKE_BASE=(make -C "$SRC_DIR" ARCH=arm CROSS_COMPILE="$CROSS_COMPILE" O="$BUILD_BASE" -j"$JOBS")
KMAKE_WIFI=(make -C "$SRC_DIR" ARCH=arm CROSS_COMPILE="$CROSS_COMPILE" O="$BUILD_WIFI" -j"$JOBS")

# --- 1. Base tree (BT + EQ + touch60) -------------------------------------
log "preparing base kbuild tree ($BUILD_BASE)"
cp "$BASE_CONFIG" "$BUILD_BASE/.config"
set_cfg "$BUILD_BASE/.config" CONFIG_BT m
set_cfg "$BUILD_BASE/.config" CONFIG_DEBUG_SPINLOCK n
set_cfg "$BUILD_BASE/.config" CONFIG_RFKILL n
set_cfg "$BUILD_BASE/.config" CONFIG_MODVERSIONS n
if [ "$DEVICE" = "wm1a" ]; then
	set_cfg "$BUILD_BASE/.config" CONFIG_DYNAMIC_DEBUG n
fi

"${KMAKE_BASE[@]}" olddefconfig >/dev/null
"${KMAKE_BASE[@]}" modules_prepare >/dev/null

if grep -qE '^#define CONFIG_DEBUG_SPINLOCK\b' "$BUILD_BASE/include/generated/autoconf.h"; then
	die "ABI violation: CONFIG_DEBUG_SPINLOCK enabled in base tree"
fi
if [ "$DEVICE" = "wm1a" ] && grep -qE '^#define CONFIG_DYNAMIC_DEBUG\b' "$BUILD_BASE/include/generated/autoconf.h"; then
	die "ABI violation: CONFIG_DYNAMIC_DEBUG enabled in wm1a base tree"
fi
grep -qE '^#define CONFIG_BT_MODULE 1$' "$BUILD_BASE/include/generated/autoconf.h" || die "CONFIG_BT_MODULE not set"

# Clean stale in-tree artifacts (including hidden .*.cmd files) from any
# previous device build so ZX300A/WM1A objects never mix inside $SRC_DIR.
find "$SRC_DIR/net/bluetooth" \
	\( -name '*.o' -o -name '*.ko' -o -name '*.mod.c' -o -name '.*.cmd' -o -name '*.cmd' -o -name 'Module.symvers' -o -name 'modules.order' \) \
	-delete 2>/dev/null || true
rm -rf "$SRC_DIR/net/bluetooth/.tmp_versions"

log "[1/7] building bluetooth.ko"
"${KMAKE_BASE[@]}" KBUILD_MODPOST_WARN=1 M="$SRC_DIR/net/bluetooth" modules
cp "$SRC_DIR/net/bluetooth/bluetooth.ko" "$DEBUG_DIR/bt/bluetooth.ko"

log "[2/7] building hci_stp.ko"
mkdir -p "$MOD_WORK/hci_stp"
cp "$ROOT/kernel/hci_stp/hci_stp.c" "$ROOT/kernel/hci_stp/Makefile" "$MOD_WORK/hci_stp/"
"${KMAKE_BASE[@]}" KBUILD_MODPOST_WARN=1 \
	KBUILD_EXTRA_SYMBOLS="$SRC_DIR/net/bluetooth/Module.symvers" \
	M="$MOD_WORK/hci_stp" modules
cp "$MOD_WORK/hci_stp/hci_stp.ko" "$DEBUG_DIR/bt/hci_stp.ko"

log "[3/7] building cxd3778gf_tone_apply.ko"
mkdir -p "$MOD_WORK/cxd3778gf_tone_apply"
cp "$ROOT/kernel/cxd3778gf_tone_apply/cxd3778gf_tone_apply.c" \
   "$ROOT/kernel/cxd3778gf_tone_apply/Makefile" "$MOD_WORK/cxd3778gf_tone_apply/"
"${KMAKE_BASE[@]}" KBUILD_MODPOST_WARN=1 M="$MOD_WORK/cxd3778gf_tone_apply" modules
cp "$MOD_WORK/cxd3778gf_tone_apply/cxd3778gf_tone_apply.ko" "$DEBUG_DIR/cxd3778gf_tone_apply.ko"

log "[4/7] building touch60.ko + touchinfo"
mkdir -p "$MOD_WORK/touch60"
cp "$ROOT/kernel/touch60/touch60.c" "$ROOT/kernel/touch60/Makefile" "$MOD_WORK/touch60/"
"${KMAKE_BASE[@]}" KBUILD_MODPOST_WARN=1 M="$MOD_WORK/touch60" modules
cp "$MOD_WORK/touch60/touch60.ko" "$DEBUG_DIR/touch60/touch60.ko"

"${CROSS_COMPILE}gcc" -O2 -Wall -Wextra -o "$OUT_DIR/touch60/touchinfo" "$ROOT/kernel/touch60/touchinfo.c"
"${CROSS_COMPILE}strip" --strip-unneeded "$OUT_DIR/touch60/touchinfo"
install -m 0755 "$ROOT/kernel/touch60/apply.sh" "$OUT_DIR/touch60/apply.sh"

# --- 2. Wi-Fi tree (cfg80211 + mtk_wmt_wifi_soc + wlan_mt) ----------------
log "preparing WEXT-free Wi-Fi kbuild tree ($BUILD_WIFI)"
cp "$BASE_CONFIG" "$BUILD_WIFI/.config"

set_cfg "$BUILD_WIFI/.config" CONFIG_CFG80211 m
set_cfg "$BUILD_WIFI/.config" CONFIG_NL80211_TESTMODE y
set_cfg "$BUILD_WIFI/.config" CONFIG_CFG80211_INTERNAL_REGDB n
set_cfg "$BUILD_WIFI/.config" CONFIG_CFG80211_DEFAULT_PS y
set_cfg "$BUILD_WIFI/.config" CONFIG_CFG80211_DEVELOPER_WARNINGS n
set_cfg "$BUILD_WIFI/.config" CONFIG_CFG80211_REG_DEBUG n
set_cfg "$BUILD_WIFI/.config" CONFIG_CFG80211_CERTIFICATION_ONUS n
set_cfg "$BUILD_WIFI/.config" CONFIG_CFG80211_DEBUGFS n
set_cfg "$BUILD_WIFI/.config" CONFIG_WLAN y
set_cfg "$BUILD_WIFI/.config" CONFIG_MTK_COMBO_WIFI m
set_cfg "$BUILD_WIFI/.config" CONFIG_MTK_CONNSYS_WIFI m
set_cfg "$BUILD_WIFI/.config" CONFIG_MTK_WLAN_SUPPORT y
set_cfg "$BUILD_WIFI/.config" CONFIG_MTK_WLAN_CHIP '"CONSYS"'

# CRITICAL: Keep all ABI-altering options strictly disabled!
set_cfg "$BUILD_WIFI/.config" CONFIG_WIRELESS_EXT n
set_cfg "$BUILD_WIFI/.config" CONFIG_WEXT_CORE n
set_cfg "$BUILD_WIFI/.config" CONFIG_WEXT_PROC n
set_cfg "$BUILD_WIFI/.config" CONFIG_WEXT_PRIV n
set_cfg "$BUILD_WIFI/.config" CONFIG_CFG80211_WEXT n
set_cfg "$BUILD_WIFI/.config" CONFIG_MAC80211 n
set_cfg "$BUILD_WIFI/.config" CONFIG_RFKILL n
set_cfg "$BUILD_WIFI/.config" CONFIG_LIB80211 n
set_cfg "$BUILD_WIFI/.config" CONFIG_DEBUG_SPINLOCK n
set_cfg "$BUILD_WIFI/.config" CONFIG_MODVERSIONS n
if [ "$DEVICE" = "wm1a" ]; then
	set_cfg "$BUILD_WIFI/.config" CONFIG_DYNAMIC_DEBUG n
fi

"${KMAKE_WIFI[@]}" olddefconfig >/dev/null
"${KMAKE_WIFI[@]}" modules_prepare >/dev/null

for forbidden in CONFIG_WIRELESS_EXT CONFIG_WEXT_CORE CONFIG_WEXT_PRIV CONFIG_CFG80211_WEXT CONFIG_RFKILL CONFIG_MAC80211 CONFIG_DEBUG_SPINLOCK; do
	if grep -qE "^#define ${forbidden}\b" "$BUILD_WIFI/include/generated/autoconf.h"; then
		die "ABI violation: ${forbidden} was unexpectedly enabled in Wi-Fi autoconf.h!"
	fi
done
if [ "$DEVICE" = "wm1a" ] && grep -qE '^#define CONFIG_DYNAMIC_DEBUG\b' "$BUILD_WIFI/include/generated/autoconf.h"; then
	die "ABI violation: CONFIG_DYNAMIC_DEBUG enabled in wm1a Wi-Fi tree"
fi
grep -qE '^#define CONFIG_CFG80211_MODULE 1$' "$BUILD_WIFI/include/generated/autoconf.h" || die "CONFIG_CFG80211_MODULE not set"
grep -qE '^#define CONFIG_MTK_COMBO_WIFI_MODULE 1$' "$BUILD_WIFI/include/generated/autoconf.h" || die "CONFIG_MTK_COMBO_WIFI_MODULE not set"
grep -qE '^#define CONFIG_MTK_CONNSYS_WIFI_MODULE 1$' "$BUILD_WIFI/include/generated/autoconf.h" || die "CONFIG_MTK_CONNSYS_WIFI_MODULE not set"

# Clean stale in-tree artifacts (including hidden .*.cmd files) from any previous device build.
find "$SRC_DIR/net/wireless" "$SRC_DIR/drivers/net/wireless/mt_soc/conn_soc/mt_wifi/wlan" \
	\( -name '*.o' -o -name '*.ko' -o -name '*.mod.c' -o -name '.*.cmd' -o -name '*.cmd' -o -name 'Module.symvers' -o -name 'modules.order' \) \
	-delete 2>/dev/null || true
rm -rf "$SRC_DIR/net/wireless/.tmp_versions" \
       "$SRC_DIR/drivers/net/wireless/mt_soc/conn_soc/mt_wifi/wlan/.tmp_versions"
rm -f "$SRC_DIR/net/wireless/regdb.c"

log "[5/7] building cfg80211.ko"
"${KMAKE_WIFI[@]}" KBUILD_MODPOST_WARN=1 M="$SRC_DIR/net/wireless" modules
cp "$SRC_DIR/net/wireless/cfg80211.ko" "$DEBUG_DIR/wifi/cfg80211.ko"

log "[6/7] building mtk_wmt_wifi_soc.ko"
WMT_WIFI_DIR="$MOD_WORK/wmt_wifi"
mkdir -p "$WMT_WIFI_DIR"
ln -s "$SRC_DIR/drivers/misc/mediatek/conn_soc/common/linux/pub/wmt_chrdev_wifi.c" \
      "$WMT_WIFI_DIR/wmt_chrdev_wifi.c"
cat > "$WMT_WIFI_DIR/Makefile" <<EOF
obj-m += mtk_wmt_wifi_soc.o
mtk_wmt_wifi_soc-objs := wmt_chrdev_wifi.o
ccflags-y += -DWMT_CREATE_NODE_DYNAMIC=1 -DWMT_PLAT_ALPS -DMTK_WCN_WMT_STP_EXP_SYMBOL_ABSTRACT
ccflags-y += -I$SRC_DIR/drivers/misc/mediatek/conn_soc/common/include
ccflags-y += -I$SRC_DIR/drivers/misc/mediatek/conn_soc/common/linux/include
ccflags-y += -I$SRC_DIR/drivers/misc/mediatek/conn_soc/common/core/include
ccflags-y += -I$SRC_DIR/drivers/misc/mediatek/common_detect
EOF
"${KMAKE_WIFI[@]}" KBUILD_MODPOST_WARN=1 M="$WMT_WIFI_DIR" modules
cp "$WMT_WIFI_DIR/mtk_wmt_wifi_soc.ko" "$DEBUG_DIR/wifi/mtk_wmt_wifi_soc.ko"

log "[7/7] building wlan_mt.ko"
COMBINED_SYMVERS="$MOD_WORK/wifi-combined.symvers"
cat "$SRC_DIR/net/wireless/Module.symvers" "$WMT_WIFI_DIR/Module.symvers" > "$COMBINED_SYMVERS"
"${KMAKE_WIFI[@]}" KBUILD_MODPOST_WARN=1 \
	KBUILD_EXTRA_SYMBOLS="$COMBINED_SYMVERS" \
	M="$SRC_DIR/drivers/net/wireless/mt_soc/conn_soc/mt_wifi/wlan" \
	modules
cp "$SRC_DIR/drivers/net/wireless/mt_soc/conn_soc/mt_wifi/wlan/wlan_mt.ko" "$DEBUG_DIR/wifi/wlan_mt.ko"

# --- 3. Static ABI & symbol verification (DWARF, before strip) ------------
log "running static ABI & symbol verification (unstripped DWARF)"
WIFI_VERIFY_ARGS=(
	--objdump "${CROSS_COMPILE}objdump"
	--readelf "${CROSS_COMPILE}readelf"
	--nm "${CROSS_COMPILE}nm"
	--ref-bt-ko "$DEBUG_DIR/bt/bluetooth.ko"
)
MOD_VERIFY_ARGS=(
	--device "$DEVICE"
	--readelf "${CROSS_COMPILE}readelf"
	--nm "${CROSS_COMPILE}nm"
)
if [ -n "$STOCK_VMLINUX" ] && [ -f "$STOCK_VMLINUX" ]; then
	WIFI_VERIFY_ARGS+=(--vmlinux "$STOCK_VMLINUX")
	MOD_VERIFY_ARGS+=(--vmlinux "$STOCK_VMLINUX")
fi
if [ -n "$STOCK_WMT_KO" ] && [ -f "$STOCK_WMT_KO" ]; then
	WIFI_VERIFY_ARGS+=(--stock-wmt-ko "$STOCK_WMT_KO")
	MOD_VERIFY_ARGS+=(--extra-sym-ko "$STOCK_WMT_KO")
fi

python3 "$ROOT/kernel/wifi/verify.py" --out-dir "$DEBUG_DIR/wifi" "${WIFI_VERIFY_ARGS[@]}"
python3 "$ROOT/kernel/verify-modules.py" "${MOD_VERIFY_ARGS[@]}" \
	"$DEBUG_DIR/bt/bluetooth.ko" \
	"$DEBUG_DIR/bt/hci_stp.ko" \
	"$DEBUG_DIR/cxd3778gf_tone_apply.ko" \
	"$DEBUG_DIR/touch60/touch60.ko" \
	"$DEBUG_DIR/wifi/cfg80211.ko" \
	"$DEBUG_DIR/wifi/mtk_wmt_wifi_soc.ko" \
	"$DEBUG_DIR/wifi/wlan_mt.ko"

# --- 4. Strip debug sections & re-verify deployable modules ---------------
log "stripping debug sections for rootfs deployment"
for rel in \
	cxd3778gf_tone_apply.ko \
	bt/bluetooth.ko \
	bt/hci_stp.ko \
	wifi/cfg80211.ko \
	wifi/mtk_wmt_wifi_soc.ko \
	wifi/wlan_mt.ko \
	touch60/touch60.ko; do
	"${CROSS_COMPILE}strip" --strip-debug -o "$OUT_DIR/$rel" "$DEBUG_DIR/$rel"
done

log "re-verifying stripped deployment modules"
python3 "$ROOT/kernel/wifi/verify.py" --out-dir "$OUT_DIR/wifi" "${WIFI_VERIFY_ARGS[@]}"
python3 "$ROOT/kernel/verify-modules.py" "${MOD_VERIFY_ARGS[@]}" \
	"$OUT_DIR/bt/bluetooth.ko" \
	"$OUT_DIR/bt/hci_stp.ko" \
	"$OUT_DIR/cxd3778gf_tone_apply.ko" \
	"$OUT_DIR/touch60/touch60.ko" \
	"$OUT_DIR/wifi/cfg80211.ko" \
	"$OUT_DIR/wifi/mtk_wmt_wifi_soc.ko" \
	"$OUT_DIR/wifi/wlan_mt.ko"

log "built and verified kernel modules in $OUT_DIR:"
ls -lh \
	"$OUT_DIR/cxd3778gf_tone_apply.ko" \
	"$OUT_DIR/bt/"*.ko \
	"$OUT_DIR/wifi/"*.ko \
	"$OUT_DIR/touch60/touch60.ko" \
	"$OUT_DIR/touch60/touchinfo" \
	"$OUT_DIR/touch60/apply.sh"
