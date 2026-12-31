#!/usr/bin/env python3
"""Static ABI, vermagic, ftrace, license, and symbol verification gate for musicOS kernel modules."""

import argparse
import os
import re
import subprocess
import sys


EXPECTED_VERMAGIC = "3.10.26 SMP preempt mod_unload ARMv7 "

# Symbols that indicate an incompatible kernel config vs Sony's stock 3.10.26:
# - __raw_spin_lock_init: CONFIG_DEBUG_SPINLOCK=y (unset on both ZX300A and WM1A)
FORBIDDEN_ALWAYS = {
    "__raw_spin_lock_init",
}

# NW-WM1A (BBDMP2_linux) stock kernel has CONFIG_DYNAMIC_DEBUG=n, so modules
# built for WM1A must not reference dynamic debug helpers.
FORBIDDEN_WM1A = {
    "__dynamic_pr_debug",
    "__dynamic_dev_dbg",
    "__dynamic_netdev_dbg",
}


def run(cmd):
    return subprocess.check_output(cmd, text=True, errors="replace")


def read_modinfo_field(ko_path, field):
    with open(ko_path, "rb") as f:
        data = f.read()
    prefix = (field + "=").encode("ascii")
    m = re.search(re.escape(prefix) + rb"([^\x00]+)\x00", data)
    return m.group(1).decode("ascii", errors="replace") if m else None


def check_vermagic(ko_path):
    vm = read_modinfo_field(ko_path, "vermagic")
    if not vm:
        raise AssertionError(f"{ko_path}: missing vermagic")
    if vm != EXPECTED_VERMAGIC:
        raise AssertionError(
            f"{ko_path}: vermagic mismatch: got {vm!r}, expected {EXPECTED_VERMAGIC!r}"
        )
    return vm


def check_license(ko_path):
    lic = read_modinfo_field(ko_path, "license")
    if not lic or "GPL" not in lic:
        raise AssertionError(f"{ko_path}: unexpected or missing license: {lic!r}")
    return lic


def check_mcount_section(readelf, ko_path):
    out = run([readelf, "-SW", ko_path])
    if "__mcount_loc" not in out:
        raise AssertionError(
            f"{ko_path}: missing __mcount_loc section (stock kernel has CONFIG_DYNAMIC_FTRACE=y)"
        )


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


def check_vmlinux_symbols(vmlinux_path):
    with open(vmlinux_path, "rb") as f:
        data = f.read()
    return set(
        m.group(1).decode("ascii")
        for m in re.finditer(rb"(?:^|\x00)([A-Za-z_][A-Za-z0-9_]{1,96})(?=\x00)", data)
    )


def main():
    ap = argparse.ArgumentParser(
        description="Verify vermagic, ftrace, license, and symbol constraints for musicOS kernel modules."
    )
    ap.add_argument("--device", required=True, choices=["zx300a", "wm1a"])
    ap.add_argument("--readelf", default="readelf")
    ap.add_argument("--nm", default="nm")
    ap.add_argument("--vmlinux", help="Optional stock vmlinux binary for full symbol resolution")
    ap.add_argument(
        "--extra-sym-ko",
        action="append",
        default=[],
        help="Optional extra .ko whose exported symbols are added to the vmlinux symbol table",
    )
    ap.add_argument("modules", nargs="+", help="Paths to .ko files to verify (in dependency order)")
    args = ap.parse_args()

    for p in args.modules:
        if not os.path.isfile(p):
            raise AssertionError(f"Missing module: {p}")

    forbidden = set(FORBIDDEN_ALWAYS)
    if args.device == "wm1a":
        forbidden |= FORBIDDEN_WM1A

    avail = None
    if args.vmlinux and os.path.isfile(args.vmlinux):
        avail = check_vmlinux_symbols(args.vmlinux)
        for extra in args.extra_sym_ko:
            if os.path.isfile(extra):
                avail |= extract_exported_symbols(args.nm, extra)

    exported_by_prev = set()
    for p in args.modules:
        name = os.path.basename(p)
        vm = check_vermagic(p)
        lic = check_license(p)
        check_mcount_section(args.readelf, p)
        undef = extract_undefined_symbols(args.nm, p)
        bad = sorted(s for s in undef if s in forbidden)
        if bad:
            raise AssertionError(
                f"{name} ({args.device}): forbidden undefined symbols for target kernel config: {bad}"
            )
        if name == "hci_stp.ko" and exported_by_prev:
            hci_undef = [s for s in undef if s.startswith("hci_")]
            missing_hci = [s for s in hci_undef if s not in exported_by_prev]
            if missing_hci:
                raise AssertionError(
                    f"hci_stp.ko: HCI symbols not exported by bluetooth.ko: {missing_hci}"
                )
        if avail is not None:
            missing = [s for s in undef if s not in avail]
            if missing:
                raise AssertionError(f"{name} ({args.device}): unresolved symbols: {missing}")

        exp = extract_exported_symbols(args.nm, p)
        exported_by_prev |= exp
        if avail is not None:
            avail |= exp
        sz = os.path.getsize(p)
        print(
            f"  [PASS] {name:26s} size={sz:7d}  license={lic!r}  vermagic={vm!r}  undef={len(undef)}"
        )

    print(f"ALL MODULE VERIFICATION GATES PASSED ({args.device}).")


if __name__ == "__main__":
    try:
        main()
    except Exception as e:
        print(f"\n[FAIL] {e}", file=sys.stderr)
        sys.exit(1)
