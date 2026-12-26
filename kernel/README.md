# kernel/ — stock-kernel POC 资产

这个目录是 stock Sony 3.10.26 内核上的模块/POC 资产，不是 Buildroot 包，
也不改变仓库里的 rootfs 构建：

| 路径 | 内容 |
|---|---|
| `hci_stp/` | clean-room `hci_stp.ko`：把 MTK STP/WMT 收到的 HCI 包接入 Linux HCI core；GPL-2.0 |
| `cxd3778gf_tone_apply/` | GPL-2.0 ZX300A tone RAM apply helper：从 Sony GPL 源码独立实现，创建 `/proc/cxd3778gf_tone_apply`；由 S89eq 开机自动加载，stock slot 5 自动恢复；20 轮暂停 apply 通过；播放中/听感未验证 |
| `touch60/` | 触摸投递模块 `touch60.ko`：替换内置 himax/synaptics ICX 驱动，去掉首帧丢弃与 WM1A 3/4 抽帧，默认 EINT（16 ms 轮询可回退）；GPL-2.0。**2026-11-02/03 WM1A 真机通过**（EINT、点击/拖动、熄屏唤醒均正常）；回滚只能 `rmmod` + 重启，不能 rebind 内置驱动 |
| `wifi/` | stock 3.10.26 模块化 Wi-Fi 构建资产（补丁 + `build.sh` + `verify.py` 静态 ABI/符号门禁）：无 WEXT 偏移编译 `cfg80211.ko`、`mtk_wmt_wifi_soc.ko`、`wlan_mt.ko`；**2026-12-23 ZX300A 真机通过**（上电/固件加载/`wlan0`/2.4 GHz 扫描 14 AP 最高 -43 dBm/下电均正常，BT `hci0` 未受影响）；联网与休眠待验 |
| `patches/` | 只用于 POC 的 stock kernel 补丁；当前是 `net/bluetooth/hci_event.c` 的 MT8590 `max_page` 修正 |

背景、决策、已知 quirk 和验收见
ADR-0022、
USB DAC / 蓝牙预研 §4.4–§4.5 和
`docs/TODO.md` 的 HW-04e。

**安全边界**：这些脚本/驱动只读写运行内存和 `/data` 下的测试文件；不写
Sony NVRAM、p22 `nvp`、p28 `usrdata`，不重刷 kernel，不启动 Sony 服务树。
`cxd3778gf_tone_apply` 只通过已有 `/proc` 写 codec tone RAM，不写固件或 NVRAM；
加载/卸载本身不改 tone RAM，必须显式写 `apply`。
`touch60` 会 unbind 内置触摸驱动并接管唯一指针输入，属于真机实验；
加载前确认 adb/SSH 可用，回滚只走 `rollback.sh` + 重启（见其 README）。
