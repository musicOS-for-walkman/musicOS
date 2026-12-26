# touch60 — musicOS 触摸投递内核模块

`touch60.ko` 在 stock Sony 3.10.26 内核上**替换**内置触摸驱动
（`himax-hx8526-icx` / `synaptics-icx`），保留 IC 协议与电源处理，但改掉
下面这些“投递层”行为：

| stock 行为 | touch60 |
|---|---|
| 距上一帧 ≥30 ms 时整帧丢弃（`IGNORE_PERIOD`，每个手势丢首帧） | 不丢；resume 后读一帧并丢弃（用于释放 IC INT） |
| WM1A `synaptics_icx` 每 4 帧只发 3 帧（75%） | 每帧都发 |
| 释放靠 IC 的 `finger_num == 0` 帧；30 ms delayed work 只是兜底 | 同样立即释放，但不注册 30 ms 兜底 work |
| 只走 EINT | **默认 EINT**（WM1A 修好 pdata 布局 + 首次读帧后已验证）；`poll_ms=16` 保留为回退 |

它**不改变**触摸 IC 的扫描/上报率——那是 IC 固件决定的。模块解决的是
“IC 已经采到的帧被内核丢掉/延迟”的问题。

- 许可证：GPL-2.0（派生自 Sony `himax_hx8526_icx.c` / `synaptics_icx.c`，
  Copyright 2015–2017 Sony Corporation）
- 状态（2026-11-03）：**NW-WM1A 真机 EINT 已验证**。根因确认是运行内核
  `ts_icx_platform_data` 多一个 4 字节字段，导致 `irqflags` 被读成 5
  （rising）而不是 2（falling），同时 `xrst_gpio` 被读成 0（真实 239）；
  模块改为运行时识别布局，EINT 自动注册为 falling，用户确认点击/拖动正常。
  16 ms 轮询保留为回退。**未做** 定量帧率/30 min soak；ZX300A（himax）未验证
- 已验证设备：NW-WM1A（`synaptics-icx`，raw 959×1707）

## 实测发现（2026-11-02，WM1A）

1. **31 字节整帧 `i2c_transfer` 会被 MTK i2c 驱动拒绝**：
   `non-WRRD transfer length is not right. trans_len=1f` → `-EINVAL`。
   stock 用 DMA 路径绕开；本模块改用 stock 的非 DMA 回退路径
   `mt_i2c_master_send/recv`（每次 1–5 字节，见 `syn_read_frame()`），
   稳定可用。
2. **`ts_icx_platform_data` 布局与 OSS 头文件不一致**：运行内核里
   `min_x` 之前多了一个 4 字节字段，`pdata->max_x/max_y` 读出来是
   `0 / 959`。因此模块不信任 pdata 的最大值，改由 `max_x`/`max_y`
   参数传入；`deploy.sh` 在 unbind 前用 `touchinfo` 读 stock 的
   `EVIOCGABS` 得到真实值。
3. **EINT 不触发的根因（2026-11-03 确认）**：运行内核的
   `ts_icx_platform_data` 在 `flags` 与 `xrst_gpio` 之间多了一个 4 字节字段，
   OSS 头文件的 offset 全部错位：
   - 我们读到的 `irqflags` 实际是 `xint_eint=5`（0x5 = rising），所以永远
     等不到下降沿；
   - 我们读到的 `xrst_gpio` 实际是 0，reset 打到了 GPIO0 而不是 239。
   `debug=1` 的 pdata dump 一次定位：
   `... 000000ef 00000000 00000005 00000002 ... 000003bf 000006ab`
   （xrst=239、xint=5、flags=2、max=959/1707）。
   模块现在用 **init 函数指针位置** 自动识别布局（第 11 个 word = WM1A，
   第 10 个 = OSS），并据此取 `xrst_gpio`/`irqflags`/min/max；也可用
   `eint_flags`/`xrst_gpio` 参数显式覆盖。
   另外保留 gpt-6-astra 建议的 **首次读帧**：注册 EINT 后、resume 后各
   `touch60_flush()` 一次，释放 IC 的 INT。
4. `syn_reset()` 在早期版本里被“每次读失败”调用，曾把 IC 反复复位；
   现在只有连续 3 次读失败才 reinit。

## 构建

工作区里 `.tmp/kernel-src/linux`（3.10.26）和 `.tmp/kbuild`（已
`modules_prepare`）可直接用；交叉编译器用 Buildroot 的 GCC 14.3：

```sh
cd musicOS/kernel/touch60
./build.sh
# 产物：<workspace>/.tmp/touch60build/touch60.ko
#       <workspace>/.tmp/touch60build/touchinfo
```

`build.sh` 的环境变量（都有默认值）：

| 变量 | 默认 |
|---|---|
| `KERNEL_SRC` | `<workspace>/.tmp/kernel-src/linux` |
| `KERNEL_OUT` | `<workspace>/.tmp/kbuild` |
| `CROSS` | `<workspace>/musicOS/out/musicos/host/bin/arm-buildroot-linux-gnueabihf-` |
| `OUT` | `<workspace>/.tmp/touch60build` |

检查：

```sh
modinfo .tmp/touch60build/touch60.ko | grep vermagic
# 期望：3.10.26 SMP preempt mod_unload ARMv7
```

模块参数：

- `poll_ms`（默认 0）：0 = EINT；>0 = 每 N ms 轮询（16 = 62.5 Hz 固定栅格，
  作为 EINT 异常时的回退）。
- `eint_flags`（默认 0）：EINT 触发类型覆盖（`EINTF_TRIGGER_FALLING` = 2）；
  0 表示按布局自动取 pdata。
- `xrst_gpio`（默认 -1）：复位 GPIO 覆盖；-1 表示按布局自动取 pdata。
- `max_x` / `max_y`（默认 0）：原始触摸最大值；0 表示取 platform data。
  WM1A 上必须显式传（见上）。
- `rot180`（默认 -1）：-1 按 IC 自动（himax 反转、synaptics 不反转）。
- `reset_on_probe`（默认 1）：加载时复位并唤醒 IC。
- `debug`（默认 0）：打印 EINT/帧活动（每 50 次一条）。

## 部署（已在 WM1A 执行）

前提：**先停 player**，因为它在启动时打开一次 `/dev/input/event1`，之后
不会重新打开。把 `touch60.ko`、`touchinfo` 和 `deploy.sh` 拷到设备：

```sh
adb push .tmp/touch60build/touch60.ko /data/touch60.ko
adb push .tmp/touch60build/touchinfo  /data/touchinfo
adb push musicOS/kernel/touch60/apply.sh  /data/touch60-apply.sh
adb push musicOS/kernel/touch60/deploy.sh /data/deploy-touch60.sh
adb shell 'chmod 755 /data/touchinfo /data/touch60-apply.sh /data/deploy-touch60.sh'
adb shell 'sh /data/deploy-touch60.sh'
```

`deploy.sh` 做的事：

1. 找 `himax-hx8526-icx` / `synaptics-icx` 的 i2c 设备（如 `1-0020`）。
2. 用 `touchinfo` 读当前 `/dev/input/event1` 的 `ABS_MT_X/Y` 最大值。
3. 若 touch60 已加载则 `rmmod`；若设备还绑在 stock 驱动上则停 player 并
   `unbind`。
4. `insmod touch60.ko max_x=... max_y=... poll_ms=0 debug=0`（EINT）。
5. 校验绑定、输入设备名、event1；打印 `touchinfo` 与 dmesg。
6. 启动 player。

开机自动加载：在 `/etc/init.d/S89touch60` 里做同样的 unbind + insmod，必须在
`S90player` 之前。**不要**让模块在 player 启动后再 unbind。

## 高级设置集成

设置 → 关于本机 → 高级设置 → 输入 → **开启 60Hz 触屏输入**（见
advanced-settings §9）。开关写
`/data/musicos/touch60.conf`；重启后 player 启动钩子
（`player/app/touch60.c`）在打开 `event1` 前执行 `apply.sh`，完成
unbind + insmod。rootfs 只读，所以没有 init 脚本；换驱动发生在 player
启动阶段。

## 回滚（重要）

**不能把内置驱动 bind 回来。** 内置驱动的 `remove()` 会
`destroy_workqueue()` 自己的静态 workqueue 且不清指针，而它的
`module_init` 不会再次执行；重新 bind 会往已释放的 workqueue 上排队，
大概率 oops。

唯一安全的回滚：

```sh
rmmod touch60
reboot      # 重启后内置驱动重新 probe，触摸恢复
```

`rollback.sh` 只做 `rmmod` 并提示重启；带 `--reboot` 会直接重启。

## 风险

- 触摸是唯一指针输入：模块 probe 失败/绑定错设备 = 界面不可点。确保 adb 或
  SSH 可用，且能重启。
- 模块依赖内置驱动已经初始化过 IC；加载时会 reset + wake 一次。
- 没有实现 stock 的 sysfs 调试属性（`regp`/`regv`/`sleep`/`ignore_num`）。
- ESD 恢复：himax 走完整 reset + 重新初始化；synaptics 只做 GPIO reset
  （与 stock keepalive 一致）。
- 16 ms 轮询在熄屏时会停（early suspend 里 `syn_sleep(1)` + 停 timer），
  但未做长时间功耗测量。

## 验证计划（待做）

已完成（2026-11-02/03，WM1A）：

- 模块绑定 `1-0020`，`event1` 仍是 `synaptics-icx`，abs 959×1707；
- 16 ms 轮询下帧日志出现 `f=01 00`（真实手指），用户确认点击/拖动正常；
- **2026-11-03 EINT 确认**：布局自动识别为 layout=1、xrst=239、
  flags=0x2（falling），`touch60: eint` 持续增长，用户确认点击/拖动正常。

待做：

1. suspend/resume、熄屏唤醒后 EINT 是否恢复（`late_resume` 已 flush），
   30 min 无丢失；异常时回退 `poll_ms=16`；
2. `dd if=/dev/input/event1 bs=16 | od -An -tu4 -w16` 定量测帧率，
   确认 ≤16 ms，并对比 stock 的 75% 抽帧；
3. 长按封面、双击退出可视化、拖动列表等完整手势；
4. 30 min 连续触摸 + 播放，无 oops / ESD 死锁；
5. ZX300A（himax）与 WM1A 的 himax 变体未验证。

## 文件

- `touch60.c` — 模块源码
- `touchinfo.c` — 读输入设备 abs 范围的小工具（部署用）
- `Makefile` — `obj-m`
- `build.sh` — 可复现构建（模块 + touchinfo）
- `deploy.sh` — 设备侧部署
- `apply.sh` — 启动钩子执行的换驱动脚本（安装到 `/data/touch60-apply.sh`）
- `rollback.sh` — `rmmod` + 提示重启
