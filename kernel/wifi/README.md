# wifi — Modular 2.4 GHz Wi-Fi for Stock Sony 3.10.26 (MT8590)

Patches, build script, and static ABI verification gate for building three out-of-tree Wi-Fi modules against Sony's stock 3.10.26 kernel on **NW-ZX300A** and **NW-WM1A** without reflashing `boot.img`:

| Module | Source (Sony GPL 3.10.26 tree) | Role |
|---|---|---|
| `cfg80211.ko` | `net/wireless/` | Linux wireless config framework (`nl80211`, world regdomain, 30 s scan expiry, **WEXT and empty internal regdb disabled**) |
| `mtk_wmt_wifi_soc.ko` | `drivers/misc/mediatek/conn_soc/common/linux/pub/wmt_chrdev_wifi.c` | `/dev/wmtWifi` character device and Wi-Fi reset/debug symbols |
| `wlan_mt.ko` | `drivers/net/wireless/mt_soc/conn_soc/mt_wifi/wlan/` | MT8590 CONSYS 2.4 GHz FullMAC AHB driver (pure `nl80211`, no NVRAM fake AP, supports `wlan_mac=` parameter) |

> No Sony/MediaTek kernel sources or firmware blobs are stored in this repository.

## Critical Kernel ABI Constraints

Stock 3.10.26 disables `CONFIG_WIRELESS_EXT` and `CONFIG_WEXT_CORE`, giving:
- `sizeof(struct net_device) == 1152` (`netdev_ops @ 0xe0`, `ieee80211_ptr @ 0x180`, `last_rx @ 0x184`, `dev_addr @ 0x188`)
- `sizeof(struct net) == 2560` (`gen @ 0x788`, without `wext_nlevents`)

Stock `Kconfig` rules for `MTK_COMBO_WIFI` / `MTK_CONNSYS_WIFI` implicitly `select WIRELESS_EXT` / `WEXT_PRIV`, which shifts `ieee80211_ptr` to `0x188` (colliding with `dev_addr`) and causes an immediate kernel Oops + 20 s WDT reboot when `cfg80211.ko` loads.

## Patches

1. [`patches/0001-mt-soc-wifi-no-wext-and-fw-fallback.patch`](patches/0001-mt-soc-wifi-no-wext-and-fw-fallback.patch):
   - Removes implicit `select WIRELESS_EXT` / `WEXT_PRIV` from `Kconfig`.
   - Stubs out `wireless_send_event()` when `CONFIG_WIRELESS_EXT` is unset and guards `gl_wext.c` / `gl_p2p.c`.
   - Falls back to `/system/etc/firmware/WIFI_RAM_CODE_8590` in `kalFirmwareOpen()` when `/etc/firmware/...` is absent.
2. [`patches/0002-wifi-scan-expiry-and-no-nvram-fake-ap.patch`](patches/0002-wifi-scan-expiry-and-no-nvram-fake-ap.patch):
   - Restores `IEEE80211_SCAN_RESULT_EXPIRE` from MTK's shortened `3 * HZ` back to mainline `30 * HZ`.
   - Disables `CFG_NVRAM_EXISTENCE_CHECK` / `CFG_SW_NVRAM_VERSION_CHECK` to eliminate the bogus `NVRAM WARNING: Err = 0x01` AP entry.
3. [`patches/0003-wlan-mt-mac-param.patch`](patches/0003-wlan-mt-mac-param.patch):
   - Adds a `wlan_mac` module parameter (`0644`) consumed in `kalRetrieveNetworkAddress()` (since `wlan_mt` does not implement `ndo_set_mac_address`), allowing `S36wifi` to inject a deterministic LAA MAC derived from read-only `/run/p28/BT_Addr`.
4. `build.sh` also disables `CONFIG_CFG80211_INTERNAL_REGDB` to avoid empty `db.txt` warnings.

## Build & Static ABI Gate

Requires on the build host:
- Sony GPL 3.10.26 kernel tarball (override via `KERNEL_TARBALL`)
- Stock `kernel.config` (override via `STOCK_CONFIG`)
- Buildroot ARMv7 cross-toolchain (override via `CROSS_COMPILE`)

```sh
./build.sh
CLEAN=1 ./build.sh   # unpack fresh source tree
```

Outputs (`.gitignore`d):
- `out/{cfg80211,mtk_wmt_wifi_soc,wlan_mt}.ko` (`--strip-debug` deployable modules)
- `out/debug/*.ko` (unstripped modules with DWARF info for ABI inspection)

`build.sh` automatically runs [`verify.py`](verify.py) to check:
1. Exact `vermagic` match (`3.10.26 SMP preempt mod_unload ARMv7 `) and `__mcount_loc`.
2. DWARF verification that `struct net_device` and `struct net` sizes and field offsets match stock `bluetooth.ko`.
3. Disassembly check that `dev->ieee80211_ptr` is accessed at offset `#384 (0x180)`.
4. Zero `wireless_send_event` / WEXT undefined symbols.
5. Zero unresolved symbols against stock `vmlinux.bin` + `mtk_stp_wmt_soc.ko`.

## Rootfs Integration Summary

Buildroot `post-build.sh` installs `out/*.ko` into `/usr/lib/musicos/wifi/`:
- `S34wmt` initializes the shared CONSYS WMT base (`mtk_wmt_detect`, `mtk_stp_wmt_soc`, `wmt_setup`, `6620_launcherA`).
- `S36wifi` derives a deterministic LAA MAC from read-only `/run/p28/BT_Addr` and preloads all three modules (`wlan_mt.ko wlan_mac=...`) with radio power **off by default**.
- `musicosd` (`player/daemon/wifi/`) manages `/dev/wmtWifi`, `wpa_supplicant` (`nl80211`), `udhcpc`, and `musicos-ssh` on demand. Measured 802.11n 20 MHz 1×1 throughput on ZX300A/WM1A is ~27 Mbps uplink and ~13 Mbps downlink alongside concurrent Bluetooth `hci0`.
