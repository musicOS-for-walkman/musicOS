# kernel/ — Out-of-Tree Modules & Patches for Stock 3.10.26

Out-of-tree GPLv2 kernel modules and patches targeting Sony's stock Linux 3.10.26 kernel (MT8590) without replacing `boot.img`:

| Directory | Description |
|---|---|
| `hci_stp/` | GPL-2.0 `hci_stp.ko`: bridges MTK STP/WMT Bluetooth packets into Linux HCI core (`hci0`) |
| `cxd3778gf_tone_apply/` | GPL-2.0 `cxd3778gf_tone_apply.ko`: exposes `/proc/cxd3778gf_tone_apply` to flush CXD3778GF hardware 5-band tone RAM (loaded by `S89eq`) |
| `touch60/` | GPL-2.0 `touch60.ko`: optional replacement input driver for Himax/Synaptics ICX panels removing first-frame drop and WM1A decimation |
| `wifi/` | WEXT-free out-of-tree patches, `build.sh`, and `verify.py` ABI gate for `cfg80211.ko`, `mtk_wmt_wifi_soc.ko`, and `wlan_mt.ko` (2.4 GHz CONSYS Wi-Fi on ZX300A & WM1A) |
| `patches/` | Patches against Sony's 3.10.26 kernel source (`max_page` cap for MT8590 BT, L2CAP MTU 895 for LDAC, GCC 14 header shim) |
| `verify-modules.py` | Static verification gate checking `vermagic`, `__mcount_loc`, GPL license, and per-device forbidden symbols (`__raw_spin_lock_init`, WM1A `__dynamic_*`) |

## Unified Build & Rootfs Packaging

`scripts/build-kernel-modules.sh` fetches Sony's GPL 3.10.26 kernel tarball (SHA-256 verified), builds all seven modules plus `touchinfo` for a target device (`zx300a` using `BBDMP3_linux_debug_defconfig` or `wm1a` using `BBDMP2_linux_debug_defconfig`), and runs both `kernel/wifi/verify.py` and `kernel/verify-modules.py` before and after `--strip-debug`:

```sh
./scripts/build-kernel-modules.sh zx300a
./scripts/build-kernel-modules.sh wm1a
```

Outputs are written to `out/kernel-modules/<device>/` and installed into the rootfs by `br2-external/board/musicos/post-build.sh` (automatically run and enforced via `MUSICOS_REQUIRE_KERNEL_MODULES=1` in `.github/workflows/rootfs.yml`):

- `/usr/lib/musicos/cxd3778gf_tone_apply.ko` (`S89eq`)
- `/usr/lib/musicos/bt/{bluetooth.ko,hci_stp.ko}` (`S35bt`)
- `/usr/bin/wmt_setup` + `/usr/lib/musicos/wmt-shim/*.so` (`S34wmt` runs `/system/bin/6620_launcherA` directly from read-only `/system`)
- `/usr/lib/musicos/wifi/{cfg80211.ko,mtk_wmt_wifi_soc.ko,wlan_mt.ko}` (`S36wifi`)
- `/usr/lib/musicos/touch60/{touch60.ko,touchinfo,apply.sh}` (opt-in via `S91musicos-ui` / Settings)

## Safety Boundaries

- None of these modules write to Sony NVRAM, `p22` (`nvp`), or `p28` (`usrdata`), and none require reflashing the stock kernel.
- `cxd3778gf_tone_apply` writes codec tone RAM only when explicitly triggered via `/proc`.
- `touch60` unbinds the built-in touchscreen driver at runtime; keep ADB or wireless SSH available when testing, and revert via `rollback.sh` + reboot.
