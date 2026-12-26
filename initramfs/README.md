# musicOS initramfs (p8)

可复现的 p8 启动镜像构建。构建结果替换 `p8 bootimg`，不修改 Sony 的
`/system`、`/data` 或 boot0/LK。

## 组成

```text
initramfs/
  build.sh        # 组装 root + cpio + boot image
  mkboot.py       # 复用 p8 的 boot header/kernel，替换 ramdisk
  Makefile
  root/           # 我们自己的 init selector / boot.sh
  src/bootshow.c  # bootui 失败时的纯色 fallback
  assets/         # 旧的本地 Sony ramdisk 资源（.gitignore，不提交）
  build/          # 中间目录（.gitignore）
  out/            # 产物（.gitignore）
```

Sony 的 `init`、`ueventd`、`adbd`、busybox、glibc 来自 **stock ramdisk**，
stock `init.rc` 也保留；我们的 `/init` 只是最小 selector。

`lcd.ko`、`wm_key.ko`、`libMali_linux.so` **不再打进 initramfs**。启动时
`/init` 只读挂载 p19 `/system`，从下面这些 stock 路径加载：

```text
/system/lib/modules/lcd.ko
/system/lib/modules/wm_key.ko
/system/lib/libEGL.so      -> ... -> libMali_linux.so
/system/lib/libGLESv2.so   -> ... -> libMali_linux.so
```

这些闭源/GPL 二进制不入库，也不随镜像分发。构建只需 p8 的 kernel/header 和
一份基础 ramdisk。

## 构建

首次从设备取 p8（或使用已有备份）：

```sh
cd musicOS
./scripts/fetch-device-assets.sh
# 或：./scripts/fetch-device-assets.sh --p8 backup/<date>/parts/bootimg.img
. .tmp/device-assets/env.sh
./initramfs/build.sh
```

`fetch-device-assets.sh` 产出：

```text
.tmp/device-assets/boot-p8.img      # STOCK_BOOT
.tmp/device-assets/ramdisk-root/    # BASE_ROOT
.tmp/device-assets/env.sh           # 上面两个变量
```

如果 p8 已经是 musicOS 镜像，脚本会把它标成 `BASE_ROOT`（叠加在 stock Sony
root 上，不是纯净原厂）；`build.sh` 会清掉旧镜像里残留的
`lcd.ko`/`wm_key.ko`/`libMali_linux.so` 及 EGL/GLES 符号链接。

也仍支持旧的 `ASSETS` 方式（只用于已有 `sony-ramdisk.cpio.gz` 的本机）：

```sh
ASSETS=/path/to/stock-dual \
STOCK_BOOT=/path/to/boot-current.img \
./initramfs/build.sh
```

依赖：`cpio`、`gzip`、`python3`、`make`、`zig`。

构建会先用 `scripts/gen-egl-stub.sh` 生成只用于链接的 `libEGL.so` /
`libGLESv2.so` 桩库；真实库在运行时由 `/system/lib` 提供，桩库不进镜像。

产物：

```text
out/boot-initramfs.img        # 实际 7.5 MB 左右
out/boot-initramfs-16m.img    # 补齐到 16 MB，给 flash_tool 用
```

## NW-WM1A

WM1A 与 ZX300A 的 p8/p19/p29 偏移相同，构建只需换 WM1A 的 stock p8/ramdisk：

```sh
# 默认读取 workspace/.tmp/wm1a/{p8-stock.img,rd-stock}
./scripts/build-initramfs-wm1a.sh

# 或显式指定
STOCK_BOOT=/path/to/p8-stock.img BASE_ROOT=/path/to/rd-stock \
  ./scripts/build-initramfs-wm1a.sh
```

产物：

```text
initramfs/out/wm1a/boot-initramfs-wm1a.img
initramfs/out/wm1a/boot-initramfs-wm1a-16m.img
```

WM1A 构建会把 `PANEL_H=854` 传给 bootui/bootshow，bootui 使用 480×854
原生布局，触摸 raw 范围从 `EVIOCGABS` 读取（WM1A 959×1707）。布局决策见
ADR-0062，真机启动与触摸
验收见 TODO WM1A-03/06。

刷写（p8，preloader，从工作区根目录执行）：

```sh
tools/flash_tool -n -d tools/DA.bin -a 0x2180000 -l 0x1000000 \
  -R -F musicOS/initramfs/out/wm1a/boot-initramfs-wm1a-16m.img
```

rootfs 现在优先放 p27 `/opt3/musicOS/rootfs-a.ext4` / `rootfs-b.ext4`，
`/contents/musicOS/` 下的同名文件保留为迁移期回退；没有 rootfs 时 bootui 按
`boot.default` 回退 Sony。

## 关键配置

- 我们的 `/init` 是 **最小 shell selector（PID 1）**，原 Sony init 改名为 `/init.real`
- 选 Sony 时 **在原始 root 上直接 `exec /init.real`**，不解压到 `/sonyroot`、不 switch_root
- stock Sony `init.rc` 必须保留，不能覆盖成 musicOS fallback rc
- `/sbin/ueventd` 必须指向 `/init.real`，**不能**指向 shell `/init`，否则会递归启动 init/bootui
- 本内核 **没有 `CONFIG_DEVTMPFS`**；`/dev` 是 tmpfs + 手工基础节点，Sony 路径让 Sony init 自己重新挂载
- `/init` 在启动菜单前 `mount -t ext4 -o ro /dev/block/mmcblk0p19 /system`；
  挂载失败时 `bootui` 会加载失败，`/boot.sh` 仍会按 `boot.default` 静默启动
  可用 rootfs（或回 Sony），不会 reboot 循环
- `wm_key` 必须按 stock 参数加载：
  ```text
  insmod /system/lib/modules/wm_key.ko eint_num_key_wake=6
  ```
  否则音量/播放键没有 key wake EINT（电源键走 PMIC，不受影响）
- **HOLD 不再决定启动目标**；HOLD 只保留为 `wm_key` 的硬件状态
- `bootui` 打开 `event0..15`，触摸、音量、播放都可用
- `/newroot/dev` 用 **tmpfs + 手写节点**，不要二次 mount devtmpfs
- `/contents` 是 vfat，放 Sony ramdisk、boot 标志与曲库；musicOS 槽位与状态都在 p27
  `/opt3/musicOS/`（ext4，`/init` 以 ro 挂载，`boot.sh` 在启动 musicOS 前 remount rw，
  `switch_root` 前 bind 进新 root）
- musicOS rootfs：读 `/contents/musicOS/boot.default`（`a`/`b`/`sony`），
  先试首选槽，再试另一槽（`rootfs-a.ext4` / `rootfs-b.ext4`），最后
  `rootfs.ext4`；每个槽位先查 `/opt3/musicOS/`，再回退 `/contents/musicOS/`；
  `switch_root` 目标是 `/sbin/init`（Buildroot/BusyBox）。
  失败时清理挂载并 `exec /init.real` 回 Sony，不自动 reboot。
  镜像生成见 ../docs/buildroot.md。

## 启动选择

- bootui 菜单：`musicOS Slot-A` / `musicOS Slot-B` / `Sony Walkman` /
  `Boot log` / `UMS mode` / `Shutdown`
- `UMS mode` 是二级菜单：勾选 internal storage(p29) / 整 eMMC / SD 卡后
  `Enable USB LUN` 把设备交给 PC；internal 与 SD 以 `ro=0` 可写导出（内部 LUN
  导出前必须先卸 `/contents`），整 eMMC 可写但界面红字警告；激活期间只能
  `Stop UMS mode`，`Back` 禁用
  （[bootui/README.md](../bootui/README.md)、ADR-0094）
- 槽位可用性按 `/opt3/musicOS/rootfs-*.ext4` 优先、`/contents/musicOS/` 回退判断
- 默认聚焦 `/contents/musicOS/boot.default`；选中后持久化，下次开机直接聚焦
- 10 秒倒计时；A/B 镜像缺失会显示 `(missing)`，并落到可用目标 / Sony
- `Boot log` 合并显示历史 `/contents/musicOS/boot.log` 和本次 `/tmp/boot.log`
- `Shutdown` 由 `/boot.sh` 执行 `poweroff -f`
- 触摸点菜单，或音量 +/- + 播放确认
- 选 Sony 走 `boot.once=sony` + 重启，下一次由 `/init` 直接 `exec /init.real`
- 改 `root/boot.sh` / `bootui` 后要重新 `make` 并刷 p8；只换
  `/opt3/musicOS/rootfs-a/b.ext4`（或迁移期的 `/contents/musicOS/` 同名文件）
  不需要动 p8

## 刷写 / 回滚

只写 p8：

```sh
tools/flash_tool -d tools/DA.bin -a 0x2180000 -l 0x1000000 \
  -F musicOS/initramfs/out/boot-initramfs-16m.img -R -n
```

回滚到 stock p8：

```sh
tools/flash_tool -d tools/DA.bin -a 0x2180000 -l 0x1000000 \
  -F .tmp/m1/boot-current.img -R -n
```

preloader 进入方式：强制关机后按住 **音量- + 播放/暂停** 再插 USB。
