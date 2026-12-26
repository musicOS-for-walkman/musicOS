# kernel/ — Out-of-Tree Modules & Patches for Stock 3.10.26

Out-of-tree GPLv2 kernel modules and patches targeting Sony's stock Linux 3.10.26 kernel (MT8590) without replacing `boot.img`:

| Directory | Description |
|---|---|
| `hci_stp/` | GPL-2.0 `hci_stp.ko`: bridges MTK STP/WMT Bluetooth packets into Linux HCI core (`hci0`) |
| `cxd3778gf_tone_apply/` | GPL-2.0 `cxd3778gf_tone_apply.ko`: exposes `/proc/cxd3778gf_tone_apply` to flush CXD3778GF hardware 5-band tone RAM (loaded by `S89eq`) |
| `touch60/` | GPL-2.0 `touch60.ko`: optional replacement input driver for Himax/Synaptics ICX panels removing first-frame drop and WM1A decimation |
| `wifi/` | WEXT-free out-of-tree patches, `build.sh`, and `verify.py` ABI gate for `cfg80211.ko`, `mtk_wmt_wifi_soc.ko`, and `wlan_mt.ko` (2.4 GHz CONSYS Wi-Fi on ZX300A & WM1A) |
| `patches/` | Patches against Sony's 3.10.26 kernel source (`max_page` cap for MT8590 BT, L2CAP MTU 895 for LDAC, GCC 14 header shim) |

## Safety Boundaries

- None of these modules write to Sony NVRAM, `p22` (`nvp`), or `p28` (`usrdata`), and none require reflashing the stock kernel.
- `cxd3778gf_tone_apply` writes codec tone RAM only when explicitly triggered via `/proc`.
- `touch60` unbinds the built-in touchscreen driver at runtime; keep ADB or wireless SSH available when testing, and revert via `rollback.sh` + reboot.
