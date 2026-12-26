#!/usr/bin/env python3
"""Static ABI, vermagic, ftrace, and symbol verification gate for ZX300A Wi-Fi modules."""

import argparse
import os
import re
import subprocess
import sys


EXPECTED_VERMAGIC = "3.10.26 SMP preempt mod_unload ARMv7 "
EXPECTED_NETDEV_OFFSETS = {
    "netdev_ops": 0xE0,
    "ieee80211_ptr": 0x180,
    "last_rx": 0x184,
    "dev_addr": 0x188,
}
EXPECTED_NETDEV_SIZE = 1152


def run(cmd):
    return subprocess.check_output(cmd, text=True, errors="replace")


def check_vermagic(ko_path):
    with open(ko_path, "rb") as f:
        data = f.read()
    m = re.search(rb"vermagic=([^\x00]+)\x00", data)
    if not m:
        raise AssertionError(f"{ko_path}: missing vermagic")
    vm = m.group(1).decode("ascii", errors="replace")
    if vm != EXPECTED_VERMAGIC:
        raise AssertionError(f"{ko_path}: vermagic mismatch: got {vm!r}, expected {EXPECTED_VERMAGIC!r}")
    return vm


def check_mcount_section(readelf, ko_path):
    out = run([readelf, "-SW", ko_path])
    if "__mcount_loc" not in out:
        raise AssertionError(f"{ko_path}: missing __mcount_loc section (stock kernel has CONFIG_DYNAMIC_FTRACE=y)")


def parse_dwarf_struct(readelf, ko_path, struct_name, fields):
    out = run([readelf, "--debug-dump=info", ko_path])
    lines = out.splitlines()
    for i, line in enumerate(lines):
        if "DW_TAG_structure_type" not in line:
            continue
        hdr = "\n".join(lines[i : i + 6])
        if re.search(rf"DW_AT_name.*:\s*{re.escape(struct_name)}\s*$", hdr, re.M) and "DW_AT_byte_size" in hdr:
            m_depth = re.search(r"<([0-9a-f]+)><", line)
            d0 = int(m_depth.group(1), 16)
            sz_m = re.search(r"DW_AT_byte_size\s*:\s*(\d+)", hdr)
            size = int(sz_m.group(1))
            found = {}
            j = i + 1
            while j < len(lines):
                md = re.match(r"\s*<([0-9a-f]+)><", lines[j])
                if md and int(md.group(1), 16) <= d0:
                    break
                if "DW_TAG_member" in lines[j]:
                    blk = "\n".join(lines[j : j + 8])
                    nm = re.search(r"DW_AT_name.*:\s*(\S+)\s*$", blk, re.M)
                    loc = re.search(r"DW_AT_data_member_location\s*:\s*(\d+)", blk)
                    if nm and loc and nm.group(1) in fields:
                        found[nm.group(1)] = int(loc.group(1))
                j += 1
            return size, found
    return None, {}


def extract_exported_symbols(nm, ko_path):
    out = run([nm, ko_path])
    syms = set()
    for line in out.splitlines():
        parts = line.split()
        if len(parts) >= 3 and parts[2].startswith("__kstrtab_"):
            syms.add(parts[2][len("__kstrtab_") :])
    return syms


def extract_undefined_symbols(nm, ko_path):
    out = run([nm, "-u", ko_path])
    syms = []
    for line in out.splitlines():
        parts = line.strip().split()
        if parts:
            syms.append(parts[-1])
    return sorted(set(syms))


def check_cfg80211_notifier_disasm(objdump, ko_path):
    out = run([objdump, "-d", "--disassemble=cfg80211_netdev_notifier_call", ko_path])
    # Look for first load from r2 (dev pointer passed as 3rd arg in ARM AAPCS)
    m = re.search(r"ldr\s+r\d+,\s*\[r2,\s*#(\d+)\]", out)
    if not m:
        raise AssertionError("Could not find dev->ieee80211_ptr load in cfg80211_netdev_notifier_call")
    off = int(m.group(1))
    if off != EXPECTED_NETDEV_OFFSETS["ieee80211_ptr"]:
        raise AssertionError(
            f"cfg80211_netdev_notifier_call reads [r2, #{off} ({hex(off)})], "
            f"expected #{EXPECTED_NETDEV_OFFSETS['ieee80211_ptr']} (0x180)!"
        )
    return off


def check_wlan_netcreate_disasm(objdump, ko_path):
    # wlanNetCreate is static and typically inlined into wlanProbe
    out = run([objdump, "-d", "--disassemble=wlanNetCreate", ko_path])
    if "str" not in out:
        out = run([objdump, "-d", "--disassemble=wlanProbe", ko_path])
    # Must contain store of ieee80211_ptr at #384 (0x180) and netdev_ops at #224 (0xe0)
    has_180 = bool(re.search(r"str\s+\w+,\s*\[\w+,\s*#384\]", out))
    has_e0 = bool(re.search(r"str\s+\w+,\s*\[\w+,\s*#224\]", out))
    if not (has_180 and has_e0):
        raise AssertionError(
            f"wlanProbe/wlanNetCreate disassembly check failed (netdev_ops@#224={has_e0}, ieee80211_ptr@#384={has_180})"
        )


def check_vmlinux_symbols(vmlinux_path):
    with open(vmlinux_path, "rb") as f:
        data = f.read()
    # Match every NUL-terminated identifier in __ksymtab_strings without consuming trailing NUL
    return set(
        m.group(1).decode("ascii")
        for m in re.finditer(rb"(?:^|\x00)([A-Za-z_][A-Za-z0-9_]{1,96})(?=\x00)", data)
    )


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out-dir", required=True)
    ap.add_argument("--objdump", default="objdump")
    ap.add_argument("--readelf", default="readelf")
    ap.add_argument("--nm", default="nm")
    ap.add_argument("--vmlinux")
    ap.add_argument("--stock-wmt-ko")
    ap.add_argument("--ref-bt-ko")
    args = ap.parse_args()

    mods = ["cfg80211.ko", "mtk_wmt_wifi_soc.ko", "wlan_mt.ko"]
    paths = {m: os.path.join(args.out_dir, m) for m in mods}
    for m, p in paths.items():
        if not os.path.isfile(p):
            raise AssertionError(f"Missing built module: {p}")

    print("=== 1. vermagic & __mcount_loc checks ===")
    for m, p in paths.items():
        vm = check_vermagic(p)
        check_mcount_section(args.readelf, p)
        sz = os.path.getsize(p)
        print(f"  [PASS] {m:20s} size={sz:7d}  vermagic={vm!r}  __mcount_loc=OK")

    print("=== 2. struct net_device & struct net DWARF ABI checks ===")
    ref_net_size, ref_net_fields = (None, {})
    if args.ref_bt_ko and os.path.isfile(args.ref_bt_ko):
        bt_sz, bt_fields = parse_dwarf_struct(args.readelf, args.ref_bt_ko, "net_device", set(EXPECTED_NETDEV_OFFSETS))
        ref_net_size, ref_net_fields = parse_dwarf_struct(args.readelf, args.ref_bt_ko, "net", {"gen", "wext_nlevents"})
        print(f"  [REF ] bluetooth.ko         net_device={bt_sz} { {k: hex(v) for k,v in bt_fields.items()} }")
        if ref_net_size:
            print(f"  [REF ] bluetooth.ko         net={ref_net_size} { {k: hex(v) for k,v in ref_net_fields.items()} }")

    check_fields = set(EXPECTED_NETDEV_OFFSETS) | {"wireless_handlers", "wireless_data"}
    for m in mods:
        p = paths[m]
        nd_sz, nd_fields = parse_dwarf_struct(args.readelf, p, "net_device", check_fields)
        if nd_sz is not None:
            if "wireless_handlers" in nd_fields or "wireless_data" in nd_fields:
                raise AssertionError(f"{m}: WEXT fields present in struct net_device: {nd_fields}")
            if nd_sz != EXPECTED_NETDEV_SIZE:
                raise AssertionError(f"{m}: sizeof(struct net_device)={nd_sz}, expected {EXPECTED_NETDEV_SIZE}")
            for k, exp in EXPECTED_NETDEV_OFFSETS.items():
                if nd_fields.get(k) != exp:
                    raise AssertionError(f"{m}: net_device.{k}={nd_fields.get(k)}, expected {exp}")
            print(f"  [PASS] {m:20s} net_device={nd_sz} { {k: hex(v) for k,v in nd_fields.items()} }")

        net_sz, net_fields = parse_dwarf_struct(args.readelf, p, "net", {"gen", "wext_nlevents"})
        if net_sz is not None:
            if "wext_nlevents" in net_fields:
                raise AssertionError(f"{m}: wext_nlevents present in struct net!")
            if ref_net_size is not None and (net_sz != ref_net_size or net_fields.get("gen") != ref_net_fields.get("gen")):
                raise AssertionError(
                    f"{m}: struct net mismatch vs bluetooth.ko: got size={net_sz} {net_fields}, "
                    f"expected size={ref_net_size} {ref_net_fields}"
                )
            print(f"  [PASS] {m:20s} net={net_sz} { {k: hex(v) for k,v in net_fields.items()} }")

    print("=== 3. Disassembly offset checks ===")
    off = check_cfg80211_notifier_disasm(args.objdump, paths["cfg80211.ko"])
    print(f"  [PASS] cfg80211_netdev_notifier_call reads dev->ieee80211_ptr at #{off} ({hex(off)})")
    check_wlan_netcreate_disasm(args.objdump, paths["wlan_mt.ko"])
    print("  [PASS] wlanNetCreate writes netdev_ops@#224 (0xe0) and ieee80211_ptr@#384 (0x180)")

    print("=== 4. Forbidden WEXT symbol checks ===")
    for m, p in paths.items():
        undef = extract_undefined_symbols(args.nm, p)
        bad = [s for s in undef if "wireless_send_event" in s or "wext" in s.lower()]
        if bad:
            raise AssertionError(f"{m}: forbidden WEXT undefined symbols: {bad}")
        print(f"  [PASS] {m:20s} undef_count={len(undef)}  forbidden_wext=0")

    if args.vmlinux and os.path.isfile(args.vmlinux):
        print("=== 5. Full dependency resolution against stock vmlinux + mtk_stp_wmt_soc ===")
        avail = check_vmlinux_symbols(args.vmlinux)
        if args.stock_wmt_ko and os.path.isfile(args.stock_wmt_ko):
            wmt_syms = extract_exported_symbols(args.nm, args.stock_wmt_ko)
            avail |= wmt_syms
            print(f"  [INFO] Loaded {len(wmt_syms)} exported symbols from stock mtk_stp_wmt_soc.ko")
        for m in mods:
            p = paths[m]
            undef = extract_undefined_symbols(args.nm, p)
            missing = [s for s in undef if s not in avail]
            if missing:
                raise AssertionError(f"{m}: unresolved symbols at load order: {missing}")
            exp = extract_exported_symbols(args.nm, p)
            avail |= exp
            print(f"  [PASS] {m:20s} resolved={len(undef)}/{len(undef)}  exports={len(exp)}")

    print("\nALL STATIC ABI & SYMBOL VERIFICATION GATES PASSED.")


if __name__ == "__main__":
    try:
        main()
    except Exception as e:
        print(f"\n[FAIL] {e}", file=sys.stderr)
        sys.exit(1)
