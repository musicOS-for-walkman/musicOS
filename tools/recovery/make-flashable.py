#!/usr/bin/env python3
"""Build a preloader-flashable firmware_area.img and restore scripts from a
walkman backup directory (manifest.json + parts/*.img + disk_head.img).

Usage: make-flashable.py <backup-dir> [--skeleton OLD_FIRMWARE_AREA]

A plain parts-concatenation misses the EBR sectors of the extended partitions
(0x400000 / 0x480000 on ZX300A), which live in gaps between partition images.
Pass an existing firmware_area.img of the same layout as --skeleton: its gaps
(EBR chain, MBR padding) are kept, every p1..p28 region is overwritten by the
fresh dump.  Without --skeleton those gaps stay zero and the kernel will not
see the extended partitions.
"""
import json
import os
import subprocess
import sys

def md5_of(path):
    h = subprocess.run(["md5sum", path], capture_output=True, text=True, check=True)
    return h.stdout.split()[0]

def main():
    args = sys.argv[1:]
    skeleton = None
    if "--skeleton" in args:
        i = args.index("--skeleton")
        skeleton = os.path.abspath(args[i + 1])
        del args[i:i + 2]
    if len(args) != 1:
        sys.exit(__doc__)
    d = os.path.abspath(args[0])
    man = json.load(open(os.path.join(d, "manifest.json")))
    parts = {p["part"]: p for p in man["partitions"]}
    last = max(parts.values(), key=lambda p: p["start_sector"] + p["sectors"])
    area_end = (last["start_sector"] + last["sectors"]) * 512

    area = os.path.join(d, "firmware_area.img")
    print(f"firmware area: 0x0 .. 0x{area_end:X} ({area_end} bytes)")
    with open(area, "wb") as f:
        f.truncate(area_end)
        if skeleton:
            with open(skeleton, "rb") as sk:
                while True:
                    chunk = sk.read(1 << 22)
                    if not chunk:
                        break
                    f.write(chunk)
            print(f"  skeleton prefill from {skeleton}")
        head = os.path.join(d, "disk_head.img")
        if os.path.exists(head):
            with open(head, "rb") as h:
                data = h.read()
            f.seek(0)
            f.write(data)
            print(f"  disk_head.img @ 0x0 ({len(data)} bytes)")
        for p in sorted(parts.values(), key=lambda x: x["start_sector"]):
            path = os.path.join(d, p["file"])
            if not os.path.exists(path):
                print(f"  skip p{p['part']} {p['name']}: missing")
                continue
            f.seek(p["start_sector"] * 512)
            with open(path, "rb") as src:
                while True:
                    chunk = src.read(1 << 22)
                    if not chunk:
                        break
                    f.write(chunk)
            print(f"  p{p['part']:>2} {p['name']:<9} @ 0x{p['start_sector']*512:09X} ({p['bytes']} bytes)")
        # A skeleton (or a partition image) that runs past area_end would leave
        # the file longer than manifest.json and the flash -l length claim.
        f.truncate(area_end)

    man["firmware_area"] = {
        "file": "firmware_area.img",
        "address": "0x00000000",
        "length": hex(area_end),
        "bytes": area_end,
        "md5": md5_of(area),
    }
    with open(os.path.join(d, "manifest.json"), "w") as f:
        json.dump(man, f, indent=2, ensure_ascii=False)
        f.write("\n")
    print("firmware_area md5:", man["firmware_area"]["md5"])

    restore = os.path.join(d, "restore")
    os.makedirs(restore, exist_ok=True)
    with open(os.path.join(restore, "restore-firmware-area.sh"), "w") as f:
        f.write(f"""#!/bin/bash
# Write the whole firmware area (MBR + p1..p{last['part']}) back with MTK preloader.
# Device: power off, hold Volume- + Play, plug USB, keep holding while this runs.
set -e
HERE="$(cd "$(dirname "$0")/.." && pwd)"
FLASH="${{FLASH_TOOL:-$HOME/Projects/walkman/tools/flash_tool}}"
DA="${{DA_BIN:-$HOME/Projects/walkman/tools/DA.bin}}"
exec "$FLASH" -n -d "$DA" -a 0x00000000 -l {hex(area_end)} -R -F "$HERE/firmware_area.img"
""")
    lines = ["#!/bin/bash", "# Write individual partitions with MTK preloader (one per run).",
             "set -e",
             'HERE="$(cd "$(dirname "$0")/.." && pwd)"',
             'FLASH="${FLASH_TOOL:-$HOME/Projects/walkman/tools/flash_tool}"',
             'DA="${DA_BIN:-$HOME/Projects/walkman/tools/DA.bin}"',
             'case "$1" in']
    for p in sorted(parts.values(), key=lambda x: x["part"]):
        lines.append(f'  p{p["part"]}) A=0x{p["start_sector"]*512:08X}; L=0x{p["sectors"]*512:08X}; F="$HERE/{p["file"]}";;')
    lines.append('  *) echo "usage: $0 p<number>"; exit 1;;')
    lines.append('esac')
    lines.append('exec "$FLASH" -n -d "$DA" -a "$A" -l "$L" -R -F "$F"')
    with open(os.path.join(restore, "restore-partition.sh"), "w") as f:
        f.write("\n".join(lines) + "\n")
    for name in ("restore-firmware-area.sh", "restore-partition.sh"):
        os.chmod(os.path.join(restore, name), 0o755)
    print("restore scripts written to", restore)

if __name__ == "__main__":
    main()
