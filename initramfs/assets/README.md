# Stock assets

这个目录不提交二进制。`initramfs/build.sh` 现在只需要 p8 的 kernel/header 和
一份基础 ramdisk：

```text
sony-ramdisk.cpio.gz     # 旧路径：stock p8 的 ramdisk（也可用 BASE_ROOT 目录）
```

推荐用 [`scripts/fetch-device-assets.sh`](../../scripts/fetch-device-assets.sh)
从设备或备份 p8 生成 `STOCK_BOOT` + `BASE_ROOT`，不需要手工准备本目录。

`lcd.ko`、`wm_key.ko`、`libMali_linux.so` **不再需要**：启动时从设备 p19
`/system/lib/modules` 和 `/system/lib` 加载，见
ADR-0049。

仍支持旧的本地路径（只用于已有 `sony-ramdisk.cpio.gz` 的本机）：

```text
ASSETS=../../.tmp/m1/dual
STOCK_BOOT=../../.tmp/m1/boot-current.img
```

Sony 的 `init`/`ueventd`/`adbd`/busybox/glibc 由 ramdisk 提供，不需要单独放。
