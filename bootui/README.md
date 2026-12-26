# bootui

musicOS initramfs 的文本启动菜单 / 日志控制台。

## Screenshot

<img src="screenshot.png" width="360" alt="bootui menu">

在 host 上直接包含 `bootui.c` 的 `draw_menu()` 与 `font8x16.h` 渲染到内存
后导出（不走 EGL/fbdev）。截图中的日志区使用有代表性的启动记录。

- EGL fbdev（Mali-450）全屏 480×800（ZX300A）或 480×854（WM1A）；由 `PANEL_H` / `MUSICOS_PANEL_H` 选择，见 ADR-0062
- 8×16 PSF 字体（`font8x16.h`，由 `lat1-16.psfu` 生成）
- 菜单：`musicOS Slot-A` / `musicOS Slot-B` / `Sony Walkman`，
  外加 `Boot log` / `UMS mode` / `Shutdown`
- 默认聚焦 `/contents/musicOS/boot.default`（`a` / `b` / `sony`）；
  选择后把该值持久化，下一次开机直接聚焦上次选的系统
- 打开 `event0..15` 全部输入节点；触摸可用，硬件键当前无事件（见下）
- 触摸 raw 范围从 evdev `EVIOCGABS` 读取（ZX300A 959×1599，WM1A 959×1707），
  再映射到当前面板高度
- 10 秒倒计时；选择写入 `/tmp/boot.choice`（一次性）和 `boot.default`（持久）
- **不再使用 HOLD 决定默认系统**；HOLD 只保留为硬件键状态
- 槽位按 `/opt3/musicOS/rootfs-*.ext4` 优先、`/contents/musicOS/` 回退判断可用性
- A/B 镜像缺失时菜单显示 `(missing)`，倒计时会落到可用目标 / Sony
- 单实例锁 `/tmp/bootui.lock`；成功后写 `/tmp/bootui.ok`
- 日志写 `/contents/musicOS/bootui.log`
- 退出用 `_exit()`，避免 EGL teardown 卡住
- 每帧 `present_frame` 3 次，兼容 Mali fbdev 三缓冲
- 共用 `present.c` 的 `present_frame` 仍走 RGBA `g_tex`；BGRA 直传只影响
  LVGL 的 `g_update_tex` / crossfade（ADR-0012），
  bootui 的 RGBA 全屏帧不受影响；`present_init` 会打印 `[present] bgra=...`
- `Boot log` 合并显示 `/contents/musicOS/boot.log`（历史）和
  `/tmp/boot.log`（本次 init）
- `Shutdown` 写 `shutdown`，由 `/boot.sh` 执行 `poweroff -f`

## UMS mode

`UMS mode`（在 `Shutdown` 上面）是二级菜单，把设备作为 USB 大容量存储交给 PC，
全程不启动 stock init、不启动 musicOS：

```text
Internal storage
  [ ] Internal storage   (p29 /contents)
  [ ] Whole eMMC         (raw mmcblk0)
SD card
  [ ] SD card            (mmcblk1, whole card)
  [ Enable USB LUN ] / [ Stop UMS mode ]
  [ Back ]
```

- LUN 映射固定：LUN0=`/dev/block/mmcblk0p29`，LUN1=`/dev/block/mmcblk0`，
  LUN2=`/dev/block/mmcblk1`；只填被勾选的 LUN，`nluns` 设为最大被选索引 +1。
- internal storage 与整 eMMC 互斥（数据重叠）；默认全不勾，必须显式选择。
- internal storage 与 SD 卡以 `ro=0`（可写）导出，FAT/ext4 由主机决定挂载方式；
- 整 eMMC 可写，界面刷红字警告：主机写入即永久生效，没有任何保护。
- **挂载安全**：暴露 p29 前先 `umount /contents`，卸不掉就拒绝启动并回滚。整盘模式
  先卸 `/opt3`(p27，槽位与状态根所在)，卸不掉同样拒绝启动——否则主机写完 p27、
  停在 bootui 直接启槽位时，`boot.sh` 会对着带旧缓存的那份挂载 `remount,rw`；
  再尝试 `umount /system`，但 bootui 自己把 EGL/GLESv2/Mali 映射在 `/system/lib`
  上，这个挂载在进程存活期间卸不掉，于是退回「`/system` 保持只读挂载 + 红字警告
  `p19 /system stays mounted (ro): do not write it`」。`Stop` 后重新挂回 `/contents`、
  `/opt3`（`ro`）以及真正卸掉的 `/system` 并校验 `/proc/mounts`，失败时 `Back`
  保持禁用，可再按一次 `Stop` 重试。
- 激活后焦点仍可在五项之间移动，但 checkbox 冻结（显示 `locked`），只有
  `Stop UMS mode` 可执行，`Back` 变暗不可点——避免带着 LUN 进入 `boot.sh`
  或 `switch_root`。
- 二级菜单期间 10 秒倒计时取消；返回主菜单后保持 `manual`（与 `Boot log` 一致）。
- gadget 走 Sony 的 legacy `android_usb`；`f_mass_storage` 节点缺失时先跑
  `/system/bin/load_sony_driver_early`。日志在 `/tmp/ums.log`（`/contents` 不可用期间
  bootui 日志也退到 `/tmp/bootui.log`）。
- 决策与风险（WDT 长会话、整盘可写、p27 迁移影响）见
  ADR-0094。

## Build

推荐从 initramfs 构建入口编译；它会先生成只用于链接的 EGL/GLES 桩库：

```sh
cd musicOS
./initramfs/build.sh                 # 480x800
PANEL_H=854 ./initramfs/build.sh     # 480x854 (WM1A)
```

单独编译时，如果没有设备上的 Mali 库，也可以手动生成桩库：

```sh
cd musicOS/bootui
../scripts/gen-egl-stub.sh \
  --cc "zig cc -target arm-linux-gnueabihf.2.23" \
  --out build/egl-stub bootui.c present.c
make EGL_LIBS=build/egl-stub PANEL_H=800   # or PANEL_H=854
```

桩库只满足链接时的符号；运行时由 `/system/lib` 的
`libEGL.so`/`libGLESv2.so`（最终指向 `libMali_linux.so`）提供实现，
不会进镜像。

默认 `CFLAGS` 为 `-O3`（与 player 的默认构建一致）。bootui 只画静态菜单，O3
不是为了帧率，而是保持项目默认优化级别一致。

## Host 测试与布局预览

```sh
make -C musicOS/bootui test            # ums.c 的 gadget/挂载序列，假 sysfs 树
make -C musicOS/bootui dump PANEL_H=800   # 产出可执行布预览：bootui-dump
BOOTUI_DUMP_VIEW=ums BOOTUI_DUMP_PPM=/tmp/ums.ppm ./musicOS/bootui/bootui-dump
```

`test` 只依赖 `ums.c`（无 EGL）；`dump` 链接 `present_stub.c`，把一帧画进内存
后写成 PPM，`BOOTUI_DUMP_VIEW` 支持 `menu` / `ums` / `ums-emmc` /
`ums-active` / `ums-error` / `log`，用于在 480×800 与 480×854 上核对布局。

## Initramfs integration

- `/init` 是 shell 脚本（PID 1），负责挂载/节点/日志
- `/init` 在菜单前只读挂载 p19 `/system`，从
  `/system/lib/modules/lcd.ko`、`wm_key.ko` 加载 stock 模块
- bootui/bootshow 用 `LD_LIBRARY_PATH=/lib:/system/lib` 找 EGL/GLES
- `/sbin/ueventd` **必须**指向 `/init.real`，不能指向 shell `/init`，否则会递归启动 init/bootui
- `/bootui` 退出后 `/boot.sh` 读取 `/tmp/boot.choice`（本次）和
  `/contents/musicOS/boot.default`（下次聚焦）并 switch_root
- A/B 任意目标失败时 `/boot.sh` 清理挂载并回 Sony 原始 root，不再自动 reboot
- bootui 失败时保留颜色/文本 fallback；`/system` 或 GL 不可用时 bootui 会
  启动失败，`/boot.sh` 仍按默认槽静默启动，不会 reboot 循环

## Hardware keys

音量/播放键走 `wm_key`，必须按 stock 的方式从 `/system` 加载：

```text
insmod /system/lib/modules/wm_key.ko eint_num_key_wake=6
```

不传 `eint_num_key_wake=6` 时参数默认为 0，key wake EINT 没注册，evdev 不会产生
`KEY_VOLUMEUP/DOWN` 事件（电源键走 PMIC，所以一直可用）。
bootui 会打开 `event0..15`，因此 `mtk-kpd` / `icx_key` 上的按键都能收到。

**HOLD 不再参与启动选择。** 原来 `hold_key_value=0/1` 决定默认 Sony/musicOS 的
逻辑已删除；HOLD 只保留为 `wm_key` 的硬件状态。

## Controls

- 触摸：直接点选（当前主要方式）
- 音量 +/- / 播放：需要 initramfs 以 eint_num_key_wake=6 加载 wm_key
- Boot log：进入完整日志；任意键/触摸返回
- Shutdown：写 `shutdown`，由 `/boot.sh` 执行 `poweroff -f`
- 选择分支后进入最终交接画面：菜单失焦变暗，显示 `Booting ...`/`Shutting down...`，
  并写 `booting xxx` / `choice shutdown` 日志
