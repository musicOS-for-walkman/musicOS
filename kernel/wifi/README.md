# wifi — stock Sony 3.10.26 内核模块化 Wi-Fi 构建资产（ZX300A）

本目录提供在 **不重刷 `boot.img`** 的前提下，面向 NW-ZX300A（MT8590 CONSYS）stock 3.10.26 内核构建 3 个 out-of-tree Wi-Fi 模块的补丁集、构建脚本与静态 ABI 门禁（完整集成设计见 ADR-0101）：

| 产物 | 来源（Sony GPL 3.10.26 源码树） | 作用 |
|---|---|---|
| `cfg80211.ko` | `net/wireless/` | Linux 无线配置框架（`nl80211`，世界域、30 s 扫描缓存、**关闭 WEXT 与空 internal regdb**） |
| `mtk_wmt_wifi_soc.ko` | `drivers/misc/mediatek/conn_soc/common/linux/pub/wmt_chrdev_wifi.c` | `/dev/wmtWifi` 字符设备及 4 个 Wi-Fi reset/debug 导出符号 |
| `wlan_mt.ko` | `drivers/net/wireless/mt_soc/conn_soc/mt_wifi/wlan/` | MT8590 CONSYS 2.4 GHz FullMAC AHB 驱动（纯 `nl80211`、去 NVRAM 假 AP、支持 `wlan_mac` 参数） |

> 仓库中不包含 Sony/MTK 内核源码与固件 blob，仅保存补丁、构建与校验脚本。

## 关键 ABI 约束

stock 3.10.26 内核关闭了 `CONFIG_WIRELESS_EXT` 和 `CONFIG_WEXT_CORE`，其运行期核心结构体布局为：
- `sizeof(struct net_device) == 1152`，`netdev_ops @ 0xe0`，`ieee80211_ptr @ 0x180`，`last_rx @ 0x184`，`dev_addr @ 0x188`；
- `sizeof(struct net) == 2560`，`gen @ 0x788`（不含 `wext_nlevents`）。

原厂 `Kconfig` 中 `MTK_COMBO_WIFI` 与 `MTK_CONNSYS_WIFI` 均会隐式 `select WIRELESS_EXT` / `WEXT_PRIV`，一旦拉起就会把 `ieee80211_ptr` 推到 `0x188`（撞上 `dev_addr`），导致 `insmod cfg80211.ko` 在 `register_netdevice_notifier` 回放已有网卡时立即 Oops/Panic 并触发 20 s 硬件 WDT 复位。

## 补丁集

1. [`patches/0001-mt-soc-wifi-no-wext-and-fw-fallback.patch`](patches/0001-mt-soc-wifi-no-wext-and-fw-fallback.patch)：
   - 移除 `MTK_COMBO_WIFI` 与 `MTK_CONNSYS_WIFI` 对 `WIRELESS_EXT` / `WEXT_PRIV` 的隐式 `select`；
   - 在 `CONFIG_WIRELESS_EXT` 未定义时将 `wireless_send_event()` 宏化为空操作，为 `gl_wext.c` / `gl_p2p.c` 补条件编译；
   - `kalFirmwareOpen()` 在 `/etc/firmware/WIFI_RAM_CODE_8590` 缺失时自动回退 `/system/etc/firmware/WIFI_RAM_CODE_8590`。
2. [`patches/0002-wifi-scan-expiry-and-no-nvram-fake-ap.patch`](patches/0002-wifi-scan-expiry-and-no-nvram-fake-ap.patch)：
   - 将 `net/wireless/scan.c` 中 MTK 缩短的 `IEEE80211_SCAN_RESULT_EXPIRE`（`3 * HZ`）恢复为主线 `30 * HZ`；
   - 关闭 `CFG_NVRAM_EXISTENCE_CHECK` / `CFG_SW_NVRAM_VERSION_CHECK` 并保护 `wlan_lib.c` 相关代码块，彻底消除缺 NVRAM 时注入的 `NVRAM WARNING: Err = 0x01` 假 AP。
3. [`patches/0003-wlan-mt-mac-param.patch`](patches/0003-wlan-mt-mac-param.patch)：
   - 为 `wlan_mt.ko` 增加 `wlan_mac` 模块参数（`0644`），在 `kalRetrieveNetworkAddress()` 中消费（因为 `wlan_mt` 未实现 `ndo_set_mac_address`），由 `S36wifi` 从 `/run/p28/BT_Addr` 派生确定性 LAA MAC 传入。
4. `build.sh` 同时关闭 `CONFIG_CFG80211_INTERNAL_REGDB`，消除空 `db.txt` 告警，使用 `cfg80211` 内置世界域。

## 构建与静态校验

依赖本机具备：
- Sony 3.10.26 内核源码包（默认 `../../.tmp/kernel-src/linux-kernel-3.10.26.tar.gz`，可通过 `KERNEL_TARBALL` 覆盖）；
- stock `kernel.config`（默认 `../../.tmp/fw/kernel.config`，可通过 `STOCK_CONFIG` 覆盖）；
- Buildroot ARMv7 交叉工具链（默认 `../../out/musicos/host/bin/arm-buildroot-linux-gnueabihf-`，可通过 `CROSS_COMPILE` 覆盖）。

```sh
./build.sh
# 强制重新解压干净源码树：
CLEAN=1 ./build.sh
```

输出：
- `out/{cfg80211,mtk_wmt_wifi_soc,wlan_mt}.ko`：已 `--strip-debug` 的部署模块（`.gitignore` 忽略）；
- `out/debug/*.ko`：保留 DWARF 调试信息的未裁剪模块，用于 ABI 核对与排查。

`build.sh` 会自动执行 [`verify.py`](verify.py) 静态门禁：
1. `vermagic` 严格匹配 `3.10.26 SMP preempt mod_unload ARMv7 `，且含 `__mcount_loc`；
2. DWARF 核实 3 个模块的 `struct net_device` 与 `struct net` 大小和字段偏移与 `bluetooth.ko`（stock ABI）逐字节一致；
3. 反汇编核实 `cfg80211_netdev_notifier_call` 与 `wlanProbe` 访问 `dev->ieee80211_ptr` 的偏移严格为 `#384 (0x180)`；
4. 禁止任何 `wireless_send_event` / WEXT 未定义符号；
5. 对照 stock `vmlinux.bin` + `mtk_stp_wmt_soc.ko` 验证按序加载时未解析符号数为 `0`。

## Buildroot 集成与实测摘要

Buildroot `post-build.sh` 自动将 `out/*.ko` 打包到 `/usr/lib/musicos/wifi/`：
- `S34wmt` 拉起共享 CONSYS WMT 底座（`/system` 只读挂载、`mtk_wmt_detect`、`mtk_stp_wmt_soc`、`wmt_setup`、`6620_launcherA`）；
- `S36wifi` 从只读 `/run/p28/BT_Addr` 派生确定性 LAA MAC，按序 `insmod` 三个模块（`wlan_mt.ko wlan_mac=...`），**启动默认不上电**；
- `musicosd`（`player/daemon/wifi/`）按需控制 `/dev/wmtWifi`、`wpa_supplicant`、`udhcpc` 与 `musicos-ssh`。

真机实测结论（NW-ZX300A / NW-WM1A）：
- 3 个模块全部通过 `verify.py` 静态 ABI 与符号门禁（未解析符号 `0`），零 `db.txt` 告警、零 `NVRAM WARNING` 假 AP；
- 30 s 扫描缓存生效，确定性 LAA MAC 跨重启保持稳定；
- `wpa_supplicant`（`-D nl80211`）+ BusyBox `udhcpc` 支持开放网络与 WPA/WPA2-PSK（含 WPA2/WPA3 混合模式），自动标记 802.1X 企业网与纯 WPA3-SAE 为不支持；
- 802.11n 20 MHz 1×1 实测 TCP 上行约 **27 Mbps**、下行约 **13 Mbps**；蓝牙 `hci0` 并发运行无报错。
