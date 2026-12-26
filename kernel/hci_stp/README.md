# hci_stp — Clean-Room Linux HCI over MediaTek STP

`hci_stp.ko` registers a standard Linux `hci0` adapter on Sony's stock 3.10.26 kernel by bridging HCI commands, events, and ACL packets through MediaTek's STP Bluetooth task. It avoids Sony's proprietary Blueangel userland and requires no `boot.img` kernel replacement; `bluetooth.ko` is loaded as an out-of-tree module.

- **License**: GPL-2.0-only (clean-room implementation; do **not** copy MediaTek's proprietary `hci_stp.c`).

## Prerequisites

- Stock Sony 3.10.26 kernel (`SMP PREEMPT ARMv7`) with `CONFIG_BT=n` (capable of loading a `CONFIG_BT=m` `bluetooth.ko`).
- Matching Sony GPL 3.10.26 kernel source tree and `kernel.config` (not stored in this repository).
- ARMv7 cross-toolchain (Buildroot GCC 14.3 uses `kernel/patches/compiler-gcc14.h` during build).
- Stock MTK modules and WMT firmware on `/system`: `mtk_wmt_detect.ko`, `mtk_stp_wmt_soc.ko`, `mtk_stp_bt_soc.ko`, `/system/etc/firmware/`, plus `6620_launcherA`.

## Build

Let `KERNEL_SRC` and `KERNEL_OUT` point to the stock kernel source/build trees and `CROSS` to your ARMv7 toolchain prefix:

```sh
# 1. Copy stock config and enable modular Bluetooth core
cp <stock kernel.config> "$KERNEL_OUT/.config"
sed -i 's/^# CONFIG_BT is not set/CONFIG_BT=m/' "$KERNEL_OUT/.config"

# 2. Apply MT8590 patches
# - Cap max_page for MT8590 (page 2 returns 0x30, which breaks 3.10 init)
patch -d "$KERNEL_SRC" -p1 < kernel/patches/0001-bluetooth-cap-max-page-8590.patch
# - Raise L2CAP default/negotiated IMTU to 895 for LDAC A2DP sink (673–679 B PDUs)
patch -d "$KERNEL_SRC" -p1 < kernel/patches/0002-l2cap-mtu-895-a2dp-ldac.patch

# 2b. Only if building with GCC >= 14
cp kernel/patches/compiler-gcc14.h "$KERNEL_SRC/include/linux/"

# 3. Prepare module headers (no full vmlinux build needed)
make -C "$KERNEL_SRC" ARCH=arm CROSS_COMPILE="$CROSS" \
     O="$KERNEL_OUT" olddefconfig modules_prepare

# 4. Build bluetooth.ko
make -C "$KERNEL_SRC" ARCH=arm CROSS_COMPILE="$CROSS" O="$KERNEL_OUT" \
     KBUILD_MODPOST_WARN=1 M="$KERNEL_SRC/net/bluetooth" modules

# 5. Build hci_stp.ko
make -C "$KERNEL_SRC" ARCH=arm CROSS_COMPILE="$CROSS" O="$KERNEL_OUT" \
     KBUILD_MODPOST_WARN=1 M="$(pwd)/kernel/hci_stp" modules
```

Verify `vermagic` matches `3.10.26 SMP preempt mod_unload ARMv7`:

```sh
modinfo "$KERNEL_SRC/net/bluetooth/bluetooth.ko" | grep vermagic
modinfo kernel/hci_stp/hci_stp.ko | grep vermagic
```

## Runtime Load Sequence

Handled automatically by rootfs init scripts `S34wmt` and `S35bt`:

1. Load `mtk_wmt_detect.ko`, `mtk_stp_wmt_soc.ko`, and `mtk_stp_bt_soc.ko`.
2. Configure WMT HIF (`_IOW(0xa0, 5, int)` = `0x23`) via `wmt_setup` and start `6620_launcherA -m 3 -p /system/etc/firmware/`.
3. Load `bluetooth.ko` and `hci_stp.ko` (registers and brings up `hci0`).

> **Never `rmmod mtk_stp_wmt_soc` on a live system** — it can trigger an immediate device reboot.

## Module Parameters

| Parameter | Default | Purpose |
|---|---|---|
| `filter_vendor_events` | `1` | Drops noisy MTK vendor HCI `0xff` events (~50/s) unused by BlueZ |
| `keep_powered` | `1` | Clears `HCI_AUTO_OFF` on `open()` so `hci0` does not power down after 2 s without an mgmt client |

## Notes

- **Real Bluetooth address**: the controller boots with default address `00:00:46:85:90:01`. At boot, `S34wmt` mounts `p28` read-only (`ro,noload`) at `/run/p28` and the daemon programs the device's real 6-byte address from `/run/p28/BT_Addr` using MTK vendor HCI command `0xFC1A` without ever writing to `p28` or NVRAM.
- **LDAC A2DP sink**: requires both `bluealsa -c ldac` (`S41bluealsa`) and `0002-l2cap-mtu-895-a2dp-ldac.patch` in `bluetooth.ko`. Without the 895-byte L2CAP MTU patch, LDAC negotiates cleanly but 673-byte media PDUs are silently dropped by `l2cap_data_channel()`.

## Open-Source Boundary

This directory holds clean-room source, build rules, and patches only. Never commit MediaTek proprietary drivers, Sony `libbtdrv`/Blueangel libraries, WMT firmware, or device calibration data.
