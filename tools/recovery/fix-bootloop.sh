#!/usr/bin/env bash
#
# 修复 bootloop：清除 misc 里的 "boot-recovery" 标记
#
# 背景：Walkman 的 bootloader(LK) 会在启动时读 misc 分区第 0 字节起的
# bootloader_message.command；如果等于 "boot-recovery" 就进 recovery。
# recovery 里的 icx_start_update.sh 校验失败后会 reboot，而 LK 不会清这个标记，
# 于是每次重启都又进 recovery —— 表现出来就是 bootloop。
#
# 用法（在宿主机终端里跑，需要能访问 USB）：
#   MUSICOS_EXPECT_SERIAL=<manifest 里的 serial> \
#       ./fix-bootloop.sh misc backup/20261023-214921
#   MUSICOS_EXPECT_SERIAL=<...> MUSICOS_FULL_RESTORE=1 \
#       ./fix-bootloop.sh full backup/20261023-214921
#
# 安全约束（2026-11-06 评估后加入）：
#   * 不再使用固定备份目录，必须显式传入或设置 MUSICOS_BACKUP；
#   * 必须用 MUSICOS_EXPECT_SERIAL 声明目标设备序列号，并与 manifest 一致；
#   * 写前校验镜像的 bytes/md5 与 manifest 一致，损坏/截断直接停止；
#   * full 额外需要 MUSICOS_FULL_RESTORE=1 显式确认（会覆盖 2.3GB 固件区）。
#
# 进入 preloader 的步骤：
#   1) 长按电源键 10~15 秒，强制关机（bootloop 时多试几次，直到不自动重启）
#   2) 先在终端里运行本脚本（flash_tool 会等设备）
#   3) 按住「音量-」+「播放」不放，插 USB；preloader 只出现约 1 秒
#
set -euo pipefail
cd "$(dirname "$0")"

die() { echo "ERROR: $*" >&2; exit 2; }
run_flash() {
    if [[ "${MUSICOS_DRY_RUN:-0}" == "1" ]]; then
        echo "DRY-RUN: $*"
    else
        "$@"
    fi
}

MODE="${1:-misc}"
B="${2:-${MUSICOS_BACKUP:-}}"
[[ -n "$B" ]] || die "必须显式指定备份目录，例如: $0 misc backup/20261023-214921"
[[ -d "$B" ]] || die "备份目录不存在: $B"
MANIFEST="$B/manifest.json"
[[ -f "$MANIFEST" ]] || die "缺少 manifest.json: $MANIFEST"

MANIFEST_MODEL="$(python3 - "$MANIFEST" <<'PY'
import json, sys
m = json.load(open(sys.argv[1]))
print(m.get("model", ""))
PY
)"
MANIFEST_SERIAL="$(python3 - "$MANIFEST" <<'PY'
import json, sys
m = json.load(open(sys.argv[1]))
print(m.get("serial", ""))
PY
)"
[[ -n "$MANIFEST_SERIAL" ]] || die "manifest 没有 serial，拒绝写入"
[[ "${MUSICOS_EXPECT_SERIAL:-}" == "$MANIFEST_SERIAL" ]] || die \
    "设备序列号未确认：请设置 MUSICOS_EXPECT_SERIAL=$MANIFEST_SERIAL（备份型号 $MANIFEST_MODEL）"

image_meta() {  # name -> "bytes md5"
    python3 - "$MANIFEST" "$1" <<'PY'
import json, sys
m = json.load(open(sys.argv[1]))
name = sys.argv[2]
for p in m.get("partitions", []):
    if p.get("name") == name:
        print(p["bytes"], p["md5"]); break
else:
    for e in m.get("extra", []):
        if e.get("name") == name:
            print(e["bytes"], e["md5"]); break
PY
}

check_image() {  # name path
    local name="$1" path="$2" meta bytes md5 got_bytes got_md5
    meta="$(image_meta "$name")"
    [[ -n "$meta" ]] || die "manifest 中没有 $name"
    read -r bytes md5 <<<"$meta"
    [[ -f "$path" ]] || die "镜像不存在: $path"
    got_bytes="$(stat -c %s "$path")"
    [[ "$got_bytes" == "$bytes" ]] || die \
        "$name 大小不符: $got_bytes != $bytes（镜像被截断或放错）"
    got_md5="$(md5sum "$path" | awk '{print $1}')"
    [[ "$got_md5" == "$md5" ]] || die \
        "$name md5 不符: $got_md5 != $md5（备份已损坏，拒绝写入）"
    echo "OK $name: $bytes bytes, md5 $md5"
}

case "$MODE" in
misc)
    echo "== 写回 misc 分区（清 boot-recovery 标记）=="
    echo "   偏移 0x4780000  长度 0x80000"
    check_image misc "$B/parts/misc.img"
    run_flash ./tools/flash_tool -d tools/DA.bin -a 0x4780000 -l 0x80000 -R -F "$B/parts/misc.img"
    ;;
full)
    [[ "${MUSICOS_FULL_RESTORE:-0}" == "1" ]] || die \
        "full 会覆盖 0~0x92f80000 的固件区；确认后设置 MUSICOS_FULL_RESTORE=1 再执行"
    echo "== 整段恢复 firmware_area.img（0 ~ p29 起点，2.3GB）=="
    check_image firmware_area "$B/firmware_area.img"
    run_flash ./tools/flash_tool -d tools/DA.bin -a 0 -l 0x92f80000 -R -F "$B/firmware_area.img"
    ;;
*)
    echo "用法: $0 [misc|full] <backup-dir>" >&2
    exit 1
    ;;
esac

echo
echo "完成。设备会自动重启；如果提示权限不足，用 sudo 再跑一次。"
