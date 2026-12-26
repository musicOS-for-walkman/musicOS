# hci_stp — HCI over MediaTek STP（clean-room）

`hci_stp.ko` 在 stock Sony 3.10.26 内核上注册 `hci0`，把 HCI 命令/事件/ACL
通过 MTK STP 的 BT task 收发。它不依赖 Sony 的 Blueangel 用户态，也不改
`boot.img`；`bluetooth.ko` 以模块方式提供 Linux BT 核心。

- 许可证：GPL-2.0（本目录源码为清稿；**不要**复制 MediaTek 原版
  `hci_stp.c`，它带 proprietary header）
- 状态：POC。HCI 入口、`hci0`、BlueZ 5.79 + BlueALSA 4.3.1 A2DP source
  单设备 48k SBC 出声已验证；close/remove 已加 `stopping` 屏障（先注销
  STP 回调再 `cancel_work_sync`，remove 释放前二次 cancel/purge），
  hci0 反复 up/down 仍需真机长测（Xiaomi Buds 5 Pro，用户确认）；AVRCP/第二设备/
  长测未完成（2026-10-27）
- 上游决策：ADR-0022

## 依赖与前提

- Sony NW-ZX300A stock kernel **3.10.26**（`SMP PREEMPT ARMv7`）；运行内核
  `CONFIG_BT=n`，但可以加载按 `CONFIG_BT=m` 编出的 `bluetooth.ko`。
- stock kernel 源码树（含 MTK `conn_soc`/`common_detect`）和对应
  `kernel.config`。本仓库不包含内核源码或闭源 blob。
- 交叉编译器（POC 用 Buildroot GCC 14.3，并加了只在构建用的
  `include/linux/compiler-gcc14.h` shim）。
- `/system` 中的 MTK 模块与 WMT patch：`mtk_wmt_detect.ko`、
  `mtk_stp_wmt_soc.ko`、`mtk_stp_bt_soc.ko`、`/system/etc/firmware/`；
  WMT patch info 需要一个 userspace "launcher"（POC 暂用 Sony
  `6620_launcherA -m 3 -p /system/etc/firmware/`，产品化要换成最小开源实现）。

## 构建

以下以 `KERNEL_SRC`、`KERNEL_OUT` 表示 stock 内核源码/构建目录，
`CROSS` 为交叉前缀；不要动设备。

```sh
# 1) 复制 stock config，并把 BT 核心变成模块
cp <stock kernel.config> "$KERNEL_OUT/.config"
sed -i 's/^# CONFIG_BT is not set/CONFIG_BT=m/' "$KERNEL_OUT/.config"

# 2) 应用 POC 补丁（MT8590 对 page 2 返回 0x30，3.10 初始化会失败）
patch -d "$KERNEL_SRC" -p1 < kernel/patches/0001-bluetooth-cap-max-page-8590.patch

# 2a) A2DP sink 的 LDAC：3.10 的 L2CAP 默认接收 MTU 672，而 LDAC 的
#     RTP/L2CAP PDU 是 673 字节（990 kbps 到 679）。只把默认值调到 895
#     还不够：l2cap_build_conf_req() 在 imtu == 默认值时不发 MTU 选项，
#     对端仍按 672 处理；而 parse_conf_rsp() 又会被对端回包降回 672。
#     补丁同时改三处：默认 895、imtu != 672 时显式发送、协商不缩小。
patch -d "$KERNEL_SRC" -p1 < kernel/patches/0002-l2cap-mtu-895-a2dp-ldac.patch

# 2b) 仅当用 GCC >= 14 时：旧内核没有 compiler-gcc14.h
cp kernel/patches/compiler-gcc14.h "$KERNEL_SRC/include/linux/"

# 3) 生成 headers / scripts；不需要编 vmlinux
make -C "$KERNEL_SRC" ARCH=arm CROSS_COMPILE="$CROSS" \
     O="$KERNEL_OUT" olddefconfig modules_prepare

# 4) 编 bluetooth.ko（输出在源码树的 net/bluetooth/bluetooth.ko）
make -C "$KERNEL_SRC" ARCH=arm CROSS_COMPILE="$CROSS" O="$KERNEL_OUT" \
     KBUILD_MODPOST_WARN=1 M="$KERNEL_SRC/net/bluetooth" modules

# 5) 编 hci_stp.ko
make -C "$KERNEL_SRC" ARCH=arm CROSS_COMPILE="$CROSS" O="$KERNEL_OUT" \
     KBUILD_MODPOST_WARN=1 M="$(pwd)/kernel/hci_stp" modules
```

检查：

```sh
modinfo "$KERNEL_SRC/net/bluetooth/bluetooth.ko" | grep vermagic
modinfo kernel/hci_stp/hci_stp.ko | grep vermagic
# 期望：3.10.26 SMP preempt mod_unload ARMv7
```

## 设备上加载顺序（POC）

1. `insmod /system/lib/modules/mtk_wmt_detect.ko`
2. `insmod /system/lib/modules/mtk_stp_wmt_soc.ko`
3. `insmod /system/lib/modules/mtk_stp_bt_soc.ko`
4. 配 WMT HIF：对 `/dev/stpwmtA` 发 `_IOW(0xa0, 5, int)` = `0x23`
   （`STP_BTIF_FULL | WMT_FM_COMM<<4`），patch 目录
   `/system/etc/firmware/`；启动 patch launcher。
5. `insmod bluetooth.ko`
6. `insmod hci_stp.ko`（会注册并自动打开 `hci0`）

**不要**在活系统上 `rmmod mtk_stp_wmt_soc`（2026-10-27 曾导致设备重启）；
WMT 卡在 "already powered on" 时用整机 reboot 复位，不要反复 insmod/rmmod。

## 模块参数

| 参数 | 默认 | 作用 |
|---|---|---|
| `filter_vendor_events` | `1` | 丢弃 MTK vendor HCI event `0xff`；该事件在 POC 中约 50 次/s、243 B，BlueZ 不需要 |
| `keep_powered` | `1` | `open()` 时清 `HCI_AUTO_OFF`，避免没有 mgmt 客户端时 hci0 在 2 s 后自动关闭；正式 BlueZ 接管后可设 0 |

## 已知问题 / 未完成

- **BD 地址**：控制器上电默认是 `00:00:46:85:90:01`，所有 POC 机器相同。
  真实地址在 Sony p28 `/data/BT_Addr` 前 6 字节（MSB-first；WM1A
  `8c 57 9b 4b 97 98` = `8C:57:9B:4B:97:98`，ZX300A `e0 37 bf 4b be 34` =
  `E0:37:BF:4B:BE:34`，均为 WNC OUI）。2026-11-02 起 `S35bt` 把 p28
  只读挂到 `/run/p28`，player 从 `/run/p28/BT_Addr`（兼容
  `/data/BT_Addr`）读取并用 MTK vendor command `0xFC1A` 写入控制器；独立
  监视线程每 2 s 用 `Read_BD_Addr` 校验，控制器 reset 后自动重写
  （ADR-0064）。只读复制，
  不写 p28/NVRAM；`hci_stp` 自身仍未在 init 序列里设置地址。
- **WMT launcher**：仍依赖 Sony `6620_launcherA` + ramdisk 里的 glibc 2.23
  库；最小开源 launcher 未实现。
- **A2DP**：Xiaomi Buds 5 Pro 单设备已配对/连接/48k SBC 出声，profile 级
  断连/重连一次通过；AVRCP/音量、第二设备、30 min 长测、hci0 整卡 power
  off/on、异常恢复未验证。
- **LDAC sink 需要两处运行时配置（2026-10-28）**：BlueALSA 4.3.1 的 LDAC
  SEP 在代码里没有 `.enabled = true`（只有 SBC/AAC 有），`S41bluealsa` 必须
  显式带 `-c ldac`，否则 BlueZ 根本看不到 LDAC 端点；另外 3.10 的 L2CAP
  默认接收 MTU 是 672，而 LDAC 的 RTP/L2CAP PDU 是 673 字节，必须应用
  [`0002-l2cap-mtu-895-a2dp-ldac.patch`](../patches/0002-l2cap-mtu-895-a2dp-ldac.patch)
  并重编 `bluetooth.ko`。补丁不只是调大默认值：还要在
  `imtu != 672` 时**显式发送 MTU 选项**（否则对端按 spec 默认 672 处理，
  手机干脆不发 LDAC 包），以及协商时**不被对端回包缩小**（否则本端
  `chan->imtu` 又变 672，673 字节包在 `l2cap_data_channel()` 被静默丢）。
  只刷 rootfs 不带这个模块时，表现是 LDAC 协商成功、`Running: true`，
  但 `Delay` 0、示波器永远平、dmesg 也没有丢包日志；SBC/AAC 正常。
  2026-10-28 真机验证：`l2cap ready ... imtu=895`、ACL RX 682 字节包持续
  到达，接收页显示 LDAC 96 kHz 波形，38 s / 14 MB、dropped 0、underrun 10。
- **2026-11-03 WM1A 漏补丁**：WM1A 首版模块是在只应用 0001 的树上编的
  （sha256 `773ff72e…`），`imtu` 仍 672；LDAC 协商成功但媒体 ACL 一个都没有。
  应用 0002 重编后（`e49b4f24…`）实测 Configure Request `MTU: 895`、
  ACL RX 677 字节包持续。按设备重建模块时，重编后务必在模块/btmon 里确认
  895，不要只看补丁文件是否存在。
- **vendor event**：`filter_vendor_events=1` 版本已在 2026-10-27 rootfs 冷启动
  实机加载：dmesg 无 `rx event ff` 洪泛，`hciconfig` events 5 s 保持 40
  （旧模块约 265/5 s），无 tx timeout/coredump；A2DP 播放下的过滤版本还需
  再测一次，确认不丢必需 MTK 事件。
- **rootfs/defconfig**：BlueZ/BlueALSA 已进版本化 `musicos_defconfig`，
  `S35bt`/`S41bluealsa` 已随 rootfs 冷启动/切槽重启验证；但 stock launcher、
  Sony glibc 2.23 和两个 `.ko` 仍从 `/contents/musicOS/bt` staging，未做成
  自包含 rootfs 包。
- **功耗/长测**：5 h 空载稳定（无 tx timeout/coredump）已记录；A2DP 播放
  功耗、WDT、暂停/恢复未测。

## 开源边界

本目录只包含清稿源码、构建脚本和补丁。不要把 MediaTek 原版驱动、Sony
`libbtdrv`/Blueangel 库、WMT 固件或本机 BT 校准数据提交进仓库。
