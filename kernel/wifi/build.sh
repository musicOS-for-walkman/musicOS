#!/usr/bin/env bash
set -euo pipefail

# Build stock-kernel-ABI-compatible out-of-tree Wi-Fi modules for NW-ZX300A (MT8590):
#   1. cfg80211.ko
#   2. mtk_wmt_wifi_soc.ko
#   3. wlan_mt.ko
#
# All three are compiled against stock kernel.config with CONFIG_WIRELESS_EXT,
# CONFIG_WEXT_CORE, CONFIG_CFG80211_WEXT, and CONFIG_RFKILL strictly disabled
# so struct net_device and struct net match the running stock 3.10.26 kernel.

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
MUSICOS_DIR="$(cd "$SCRIPT_DIR/../.." && pwd)"
WALKMAN_DIR="$(cd "$MUSICOS_DIR/.." && pwd)"

KERNEL_TARBALL="${KERNEL_TARBALL:-$WALKMAN_DIR/.tmp/kernel-src/linux-kernel-3.10.26.tar.gz}"
STOCK_CONFIG="${STOCK_CONFIG:-$WALKMAN_DIR/.tmp/fw/kernel.config}"
STOCK_VMLINUX="${STOCK_VMLINUX:-$WALKMAN_DIR/.tmp/fw/vmlinux.bin}"
STOCK_WMT_KO="${STOCK_WMT_KO:-$WALKMAN_DIR/.tmp/wifiprobe/mtk_stp_wmt_soc.ko}"
REF_BT_KO="${REF_BT_KO:-$WALKMAN_DIR/.tmp/kernel-src/linux/net/bluetooth/bluetooth.ko}"

CROSS_COMPILE="${CROSS_COMPILE:-$MUSICOS_DIR/out/musicos/host/bin/arm-buildroot-linux-gnueabihf-}"
WORK_DIR="${WORK_DIR:-$WALKMAN_DIR/.tmp/wifi-kbuild}"
OUT_DIR="${OUT_DIR:-$SCRIPT_DIR/out}"
JOBS="${JOBS:-$(nproc)}"

die() { echo "ERROR: $*" >&2; exit 1; }

[ -f "$KERNEL_TARBALL" ] || die "Missing KERNEL_TARBALL: $KERNEL_TARBALL"
[ -f "$STOCK_CONFIG" ]   || die "Missing STOCK_CONFIG: $STOCK_CONFIG"
command -v "${CROSS_COMPILE}gcc" >/dev/null 2>&1 || die "Cross compiler not found: ${CROSS_COMPILE}gcc"

SRC_DIR="$WORK_DIR/src"
BUILD_DIR="$WORK_DIR/build"

echo "==> Workspace: $WORK_DIR"
echo "==> Output:    $OUT_DIR"
echo "==> Compiler:  $("${CROSS_COMPILE}gcc" --version | head -n1)"

if [ "${CLEAN:-0}" = "1" ] || [ ! -f "$SRC_DIR/.musicos_wifi_patched" ]; then
    echo "==> Extracting clean Sony 3.10.26 kernel tarball..."
    rm -rf "$SRC_DIR" "$BUILD_DIR"
    mkdir -p "$SRC_DIR" "$BUILD_DIR"
    tar -xzf "$KERNEL_TARBALL" -C "$SRC_DIR"

    echo "==> Installing compiler-gcc14.h shim..."
    cp "$MUSICOS_DIR/kernel/patches/compiler-gcc14.h" "$SRC_DIR/include/linux/compiler-gcc14.h"

    echo "==> Applying musicOS Wi-Fi patches..."
    for p in "$SCRIPT_DIR"/patches/*.patch; do
        echo "    applying $(basename "$p")"
        patch -d "$SRC_DIR" -p1 < "$p"
    done

    touch "$SRC_DIR/.musicos_wifi_patched"
else
    echo "==> Reusing patched source tree at $SRC_DIR (set CLEAN=1 to re-extract)"
    mkdir -p "$BUILD_DIR"
fi

echo "==> Generating stock-ABI-safe .config..."
cp "$STOCK_CONFIG" "$BUILD_DIR/.config"

set_cfg() {
    local sym="$1" val="$2"
    sed -i -E "/^(# )?${sym}( is not set|=.*)\$/d" "$BUILD_DIR/.config"
    if [ "$val" = "n" ]; then
        echo "# ${sym} is not set" >> "$BUILD_DIR/.config"
    else
        echo "${sym}=${val}" >> "$BUILD_DIR/.config"
    fi
}

# Enable modular cfg80211 + MTK WMT Wi-Fi chrdev + MTK CONSYS FullMAC driver
set_cfg CONFIG_CFG80211 m
set_cfg CONFIG_NL80211_TESTMODE y
set_cfg CONFIG_CFG80211_INTERNAL_REGDB n
set_cfg CONFIG_CFG80211_DEFAULT_PS y
set_cfg CONFIG_CFG80211_DEVELOPER_WARNINGS n
set_cfg CONFIG_CFG80211_REG_DEBUG n
set_cfg CONFIG_CFG80211_CERTIFICATION_ONUS n
set_cfg CONFIG_CFG80211_DEBUGFS n
set_cfg CONFIG_WLAN y
set_cfg CONFIG_MTK_COMBO_WIFI m
set_cfg CONFIG_MTK_CONNSYS_WIFI m
set_cfg CONFIG_MTK_WLAN_SUPPORT y
set_cfg CONFIG_MTK_WLAN_CHIP '"CONSYS"'

# CRITICAL: Keep all ABI-altering options strictly disabled!
set_cfg CONFIG_WIRELESS_EXT n
set_cfg CONFIG_WEXT_CORE n
set_cfg CONFIG_WEXT_PROC n
set_cfg CONFIG_WEXT_PRIV n
set_cfg CONFIG_CFG80211_WEXT n
set_cfg CONFIG_MAC80211 n
set_cfg CONFIG_RFKILL n
set_cfg CONFIG_LIB80211 n

# Avoid GCC 14 turning legacy kernel warnings into errors where applicable
KMAKE=(
    make -C "$SRC_DIR"
    ARCH=arm
    CROSS_COMPILE="$CROSS_COMPILE"
    O="$BUILD_DIR"
    -j"$JOBS"
)

echo "==> Running olddefconfig and modules_prepare..."
"${KMAKE[@]}" olddefconfig
"${KMAKE[@]}" modules_prepare

echo "==> Checking autoconf.h ABI guardrails..."
for forbidden in CONFIG_WIRELESS_EXT CONFIG_WEXT_CORE CONFIG_WEXT_PRIV CONFIG_CFG80211_WEXT CONFIG_RFKILL CONFIG_MAC80211; do
    if grep -qE "^#define ${forbidden}\b" "$BUILD_DIR/include/generated/autoconf.h"; then
        die "ABI violation: ${forbidden} was unexpectedly enabled in autoconf.h!"
    fi
done
grep -qE '^#define CONFIG_CFG80211_MODULE 1$' "$BUILD_DIR/include/generated/autoconf.h" || die "CONFIG_CFG80211_MODULE not set"
grep -qE '^#define CONFIG_MTK_COMBO_WIFI_MODULE 1$' "$BUILD_DIR/include/generated/autoconf.h" || die "CONFIG_MTK_COMBO_WIFI_MODULE not set"
grep -qE '^#define CONFIG_MTK_CONNSYS_WIFI_MODULE 1$' "$BUILD_DIR/include/generated/autoconf.h" || die "CONFIG_MTK_CONNSYS_WIFI_MODULE not set"

# Clean previous module build outputs
rm -f "$SRC_DIR/net/wireless/Module.symvers" \
      "$SRC_DIR/drivers/misc/mediatek/conn_soc/common/Module.symvers" \
      "$SRC_DIR/drivers/net/wireless/mt_soc/conn_soc/mt_wifi/wlan/Module.symvers"

echo "==> [1/3] Building cfg80211.ko..."
rm -f "$SRC_DIR/net/wireless/regdb.c" "$SRC_DIR/net/wireless/regdb.o"
"${KMAKE[@]}" KBUILD_MODPOST_WARN=1 M="$SRC_DIR/net/wireless" modules

echo "==> [2/3] Building mtk_wmt_wifi_soc.ko..."
WMT_WIFI_DIR="$WORK_DIR/wmt_wifi_mod"
rm -rf "$WMT_WIFI_DIR"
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
"${KMAKE[@]}" KBUILD_MODPOST_WARN=1 M="$WMT_WIFI_DIR" modules

echo "==> [3/3] Building wlan_mt.ko..."
COMBINED_SYMVERS="$WORK_DIR/combined.symvers"
cat "$SRC_DIR/net/wireless/Module.symvers" \
    "$WMT_WIFI_DIR/Module.symvers" \
    > "$COMBINED_SYMVERS"

"${KMAKE[@]}" KBUILD_MODPOST_WARN=1 \
    KBUILD_EXTRA_SYMBOLS="$COMBINED_SYMVERS" \
    M="$SRC_DIR/drivers/net/wireless/mt_soc/conn_soc/mt_wifi/wlan" \
    modules

mkdir -p "$OUT_DIR/debug"
cp -v "$SRC_DIR/net/wireless/cfg80211.ko" "$OUT_DIR/debug/"
cp -v "$WMT_WIFI_DIR/mtk_wmt_wifi_soc.ko" "$OUT_DIR/debug/"
cp -v "$SRC_DIR/drivers/net/wireless/mt_soc/conn_soc/mt_wifi/wlan/wlan_mt.ko" "$OUT_DIR/debug/"

echo "==> Running static ABI & symbol verification gates (with DWARF)..."
VERIFY_COMMON=(
    --objdump "${CROSS_COMPILE}objdump"
    --readelf "${CROSS_COMPILE}readelf"
    --nm "${CROSS_COMPILE}nm"
)
[ -f "$STOCK_VMLINUX" ] && VERIFY_COMMON+=(--vmlinux "$STOCK_VMLINUX")
[ -f "$STOCK_WMT_KO" ]  && VERIFY_COMMON+=(--stock-wmt-ko "$STOCK_WMT_KO")
[ -f "$REF_BT_KO" ]     && VERIFY_COMMON+=(--ref-bt-ko "$REF_BT_KO")

python3 "$SCRIPT_DIR/verify.py" --out-dir "$OUT_DIR/debug" "${VERIFY_COMMON[@]}"

echo "==> Stripping debug sections for device deployment..."
for ko in cfg80211.ko mtk_wmt_wifi_soc.ko wlan_mt.ko; do
    "${CROSS_COMPILE}strip" --strip-debug -o "$OUT_DIR/$ko" "$OUT_DIR/debug/$ko"
done

echo "==> Re-verifying stripped deployment modules..."
python3 "$SCRIPT_DIR/verify.py" --out-dir "$OUT_DIR" "${VERIFY_COMMON[@]}"
ls -lh "$OUT_DIR"/*.ko
