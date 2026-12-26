#!/usr/bin/env python3
"""arch-frontend-baselines.py - write the ADR-0100 A13/A14 ratchet baselines.

The ratchets are "only shrink" sets: every entry records a violation that
exists today, so a *new* one fails `make lint` immediately while the migration
is still in progress.  Re-run this with --write whenever a batch legitimately
removes (never adds) entries.

    python3 scripts/arch-frontend-baselines.py            # report
    python3 scripts/arch-frontend-baselines.py --write    # rewrite baselines

A14 needs the host shell objects: run `make musicos-shell-host` first.
"""
from __future__ import annotations

import argparse
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import arch_frontend as af  # noqa: E402

INCLUDES_BASELINE = "arch-frontend-includes.baseline"
SYMBOLS_BASELINE = "arch-compat-symbols.baseline"
PRIMITIVES_BASELINE = "arch-compat-primitives.baseline"
MEMBERS_BASELINE = "arch-frontend-core-members.baseline"

INCLUDES_HEADER = """\
# ADR-0100 A13 ratchet: frontend units that still #include a daemon-private
# header.  Format: <source>:<header>.  Only shrink - a new line fails lint.
"""

SYMBOLS_HEADER = """\
# ADR-0100 A14 ratchet: symbols the compat shell is allowed to shadow.  Grown
# once from the six projection units, then only shrinks until Phase 4 deletes
# compat_shim/ and this file is empty.
"""

PRIMITIVES_HEADER = """\
# ADR-0100 A14 companion: the legacy frontend primitives (libmusicos_client and
# friends) frozen while the compat shell still calls them.  Phase 1 folds them
# into the SDK, after which this file shrinks to 0 entries.
"""

MEMBERS_HEADER = """\
# ADR-0100 A13 companion: frontend files that still reach into the struct
# PlayerCore (`->core`).  A file NOT listed here is considered migrated and
# must not touch `->core` at all.  Only shrinks.
"""


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--write", action="store_true",
                    help="rewrite the baseline files instead of printing")
    args = ap.parse_args()

    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    player = os.path.join(root, "player")
    scripts = os.path.join(root, "scripts")

    if not os.path.isdir(player):
        print(f"arch-frontend-baselines: no player dir at {player}", file=sys.stderr)
        return 2

    # ---- A13: include ratchet -------------------------------------------
    include_hits = [f"{rel}:{hdr}" for rel, hdr in af.frontend_include_hits(player)]

    # ---- A13: files that still touch PlayerCore --------------------------
    core_members = sorted({loc.split(":", 1)[0]
                           for loc in af.frontend_core_members(player)})

    # ---- A14: compat shadow symbols -------------------------------------
    compat_objs = af.compat_objects(player)
    shadow: list[str] = []
    for obj in compat_objs:
        shadow.extend(sorted(af.defined_symbols(obj)))

    primitives: list[str] = []
    # The full-UI shell compiles the client library under build-host/shellui/
    # (build-host/shell/ belongs to the older min-shell build and lacks
    # op_wait.o).  Restrict to the units the Makefile still lists so a stale
    # object from a removed source cannot leak into the frozen set.
    client_dir = os.path.join(player, "build-host", "shellui", "client")
    # Only client/ units: CLIENT_CORE_SRCS also lists wire/json_scan.c, whose
    # object used to sit in this directory before the wire split and would
    # otherwise be picked up as a legacy primitive (P2).
    client_srcs = {os.path.basename(rel)[:-2]
                   for rel in af.makefile_var(player, "CLIENT_CORE_SRCS")
                   if rel.startswith("client/")}
    for unit in sorted(client_srcs):
        if unit in af.COMPAT_UNITS:
            continue
        obj = os.path.join(client_dir, unit + ".o")
        if os.path.exists(obj):
            primitives.extend(sorted(af.defined_symbols(obj)))

    print(f"A13: {len(include_hits)} frontend include(s) against the deny list")
    print(f"A13: {len(core_members)} frontend file(s) still using ->core")
    print(f"A14: {len(set(shadow))} shadow symbol(s) from {len(compat_objs)} "
          f"compat object(s)")
    print(f"A14: {len(primitives)} legacy frontend primitive(s)")

    # Phase 4 terminal lock: the baselines are zero-line files.  Do not write
    # a non-empty ratchet; the generator is only a witness/zero-reset tool.
    compat_dir = os.path.join(player, "compat_shim")
    if os.path.isdir(compat_dir):
        print("A13/A14: player/compat_shim/ still exists - delete it", file=sys.stderr)
        return 1
    if compat_objs:
        print(f"A14: {len(compat_objs)} stale compat object(s) present", file=sys.stderr)
        return 1
    problems = []
    if include_hits:
        problems.append("A13 frontend includes")
    if core_members:
        problems.append("A13 ->core uses")
    if shadow:
        problems.append("A14 shadow symbols")
    if primitives:
        problems.append("A14 legacy primitives")
    if problems:
        print("Phase 4 lock: refusing to write non-zero baseline(s): "
              + ", ".join(problems), file=sys.stderr)
        for item in include_hits[:10]:
            print(f"  include {item}", file=sys.stderr)
        return 1
    if not args.write:
        return 0

    # Zero-line baselines: read_baseline() treats missing/empty alike, and
    # the lock in arch-check.py rejects any non-empty content.
    for name in (INCLUDES_BASELINE, SYMBOLS_BASELINE, PRIMITIVES_BASELINE,
                 MEMBERS_BASELINE):
        with open(os.path.join(scripts, name), "w", encoding="utf-8") as fh:
            fh.write("")
    print("wrote zero-line baselines: " + ", ".join(
        (INCLUDES_BASELINE, SYMBOLS_BASELINE, PRIMITIVES_BASELINE,
         MEMBERS_BASELINE)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
