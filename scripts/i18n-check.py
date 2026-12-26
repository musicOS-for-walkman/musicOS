#!/usr/bin/env python3
"""i18n-check.py - mechanical audit for musicOS bilingual catalogs.

Checks:
  1. Every I18N_ENTRY / I18N_TOKEN in player/shared/i18n/str_*.h has:
     - unique UiStrId and unique token key
     - non-empty zh and en strings (except STR_EMPTY)
     - matching printf format specifiers between zh and en
     - matching {0}..{3} placeholder sets for I18N_TOKEN entries
  2. With --strict-cjk: reports any remaining hardcoded CJK string literals
     outside player/shared/i18n/ and tests/.
"""
from __future__ import annotations

import argparse
import glob
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
I18N_DIR = os.path.join(ROOT, "player", "shared", "i18n")

ENTRY_RE = re.compile(
    r'I18N_ENTRY\(\s*([A-Z0-9_]+)\s*,\s*"((?:[^"\\]|\\.)*)"\s*,\s*"((?:[^"\\]|\\.)*)"\s*\)'
)
TOKEN_RE = re.compile(
    r'I18N_TOKEN\(\s*([A-Z0-9_]+)\s*,\s*"([^"]+)"\s*,\s*"((?:[^"\\]|\\.)*)"\s*,\s*"((?:[^"\\]|\\.)*)"\s*\)'
)
FMT_RE = re.compile(r'%(?:%|[-+ #0]*?(?:\d+|\*)?(?:\.(?:\d+|\*))?(?:hh|h|ll|l|z|t|j)?[diuoxXfFeEgGaAcspn])')
BRACE_RE = re.compile(r'\{([0-3])\}')
CJK_RE = re.compile(r'[\u4e00-\u9fff]')
LIT_RE = re.compile(r'"((?:[^"\\]|\\.)*)"')


def printf_specs(s: str) -> list[str]:
    return [m.group(0) for m in FMT_RE.finditer(s) if m.group(0) != '%%']


def brace_specs(s: str) -> set[str]:
    return set(BRACE_RE.findall(s))


def check_catalogs() -> tuple[list[str], int]:
    errors: list[str] = []
    seen_ids: dict[str, str] = {}
    seen_keys: dict[str, str] = {}
    total = 0

    for path in sorted(glob.glob(os.path.join(I18N_DIR, "str_*.h"))):
        rel = os.path.relpath(path, ROOT)
        text = open(path, encoding="utf-8").read()
        for m in ENTRY_RE.finditer(text):
            sid, zh, en = m.group(1), m.group(2), m.group(3)
            total += 1
            if sid in seen_ids:
                errors.append(f"{rel}: duplicate id {sid} (also in {seen_ids[sid]})")
            seen_ids[sid] = rel
            if sid != "STR_EMPTY":
                if not zh:
                    errors.append(f"{rel}: {sid} has empty zh")
                if not en:
                    errors.append(f"{rel}: {sid} has empty en")
            if printf_specs(zh) != printf_specs(en):
                errors.append(
                    f"{rel}: {sid} printf mismatch: zh={printf_specs(zh)} en={printf_specs(en)}"
                )
        for m in TOKEN_RE.finditer(text):
            sid, key, zh, en = m.group(1), m.group(2), m.group(3), m.group(4)
            total += 1
            if sid in seen_ids:
                errors.append(f"{rel}: duplicate id {sid} (also in {seen_ids[sid]})")
            seen_ids[sid] = rel
            if key in seen_keys:
                errors.append(f"{rel}: duplicate token key {key} (also in {seen_keys[key]})")
            seen_keys[key] = rel
            if not zh or not en:
                errors.append(f"{rel}: token {sid} ({key}) has empty zh/en")
            if brace_specs(zh) != brace_specs(en):
                errors.append(
                    f"{rel}: token {sid} placeholder mismatch: zh={sorted(brace_specs(zh))} en={sorted(brace_specs(en))}"
                )
            if printf_specs(zh) or printf_specs(en):
                errors.append(
                    f"{rel}: token {sid} should use {{0}} placeholders, not printf %"
                )

    return errors, total


def scan_cjk(dirs: list[str]) -> list[str]:
    hits: list[str] = []
    for sub in dirs:
        base = os.path.join(ROOT, sub)
        if not os.path.exists(base):
            continue
        for dp, dns, fns in os.walk(base):
            dns[:] = [d for d in dns if d not in ("third_party", "build", "build-host", "i18n", "fonts", "tests")]
            for fn in sorted(fns):
                if not fn.endswith((".c", ".h")):
                    continue
                p = os.path.join(dp, fn)
                rel = os.path.relpath(p, ROOT)
                if rel.endswith(("shared/i18n.c", "shared/i18n.h", "frontends/lvgl/settings/page_region.c")):
                    # allow native language labels "简体中文" / "en_US · 英文"
                    pass
                raw_text = open(p, encoding="utf-8", errors="ignore").read()
                stripped_text = re.sub(
                    r'/\*.*?\*/',
                    lambda m: '\n' * m.group(0).count('\n'),
                    raw_text,
                    flags=re.S,
                )
                for lineno, line in enumerate(stripped_text.splitlines(), 1):
                    code = re.sub(r'//.*$', '', line)
                    for m in LIT_RE.finditer(code):
                        lit = m.group(1)
                        if CJK_RE.search(lit):
                            if lit in ("简体中文", "en_US · 英文"):
                                continue
                            hits.append(f"{rel}:{lineno}: \"{lit}\"")
    return hits


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--strict-cjk", action="store_true",
                    help="fail if hardcoded CJK literals remain in UI/daemon/shared")
    args = ap.parse_args()

    errors, total = check_catalogs()
    for e in errors:
        print(f"ERROR: {e}", file=sys.stderr)

    if args.strict_cjk:
        hits = scan_cjk([
            "player/frontends/lvgl",
            "player/shared",
            "player/daemon",
            "player/airplayd",
            "player/platform/sim",
        ])
        for h in hits[:40]:
            print(f"CJK: {h}", file=sys.stderr)
        if len(hits) > 40:
            print(f"CJK: ... and {len(hits) - 40} more", file=sys.stderr)
        if hits:
            errors.append(f"{len(hits)} hardcoded CJK string literals remaining")

    if errors:
        print(f"i18n-check: FAILED ({len(errors)} error(s), {total} catalog entries)", file=sys.stderr)
        return 1
    print(f"i18n-check: OK ({total} catalog entries)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
