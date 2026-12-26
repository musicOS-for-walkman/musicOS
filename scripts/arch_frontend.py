#!/usr/bin/env python3
"""arch_frontend.py - shared analysis for the ADR-0100 frontend gates.

A13 (frontend sources must not include daemon-private headers) and A14 (the
compat shell must not shadow daemon symbols) both need the same two things:
the *frontend* compilation unit list as the Makefile defines it, and the set of
symbols a built object/archive defines.  Keeping that logic here means
`arch-check.py` (the gate) and `arch-frontend-baselines.py` (the ratchet
writer) cannot disagree about what is being audited.

Nothing in this module changes the tree; the writer is a separate script.
"""
from __future__ import annotations

import os
import re
import subprocess

# The former projection units that faked daemon symbols in the shell.  Phase 4
# physically deleted player/compat_shim/; A14 fails if any object with these
# names is left in a build tree.  Kept only so stale artifacts are still found.
COMPAT_UNITS = (
    "core_mirror",
    "library_proxy",
    "audio_proxy",
    "platform_proxy",
    "eq_backend_proxy",
    "shell_symbols",
)

# Headers a frontend source may never include: everything under daemon/ belongs
# strictly to the backend daemon.  `shared/` and `sdk/` are the shared/public layers.
FRONTEND_HEADER_DENY = (
    "daemon/",
)

# Shared helpers compiled by both sides are exempt from A13.
A13_EXEMPT_PREFIXES = ("shared/",)
A13_EXEMPT_FILES = ()

# Frontend directories whose *headers* are frontend code even when no .c of
# the same name exists.
A13_HEADER_DIRS = ("frontends",)
A13_EXTRA_HEADERS = ()

INCLUDE_RE = re.compile(r'^\s*#\s*include\s+"([^"]+)"', re.M)
CODE_MEMBER_RE = re.compile(r"->\s*core\b|\.\s*core\b")


def read(path: str) -> str:
    with open(path, "r", encoding="utf-8", errors="replace") as fh:
        return fh.read()


def _var_body(text: str, name: str) -> str | None:
    m = re.search(rf"^{re.escape(name)}\s*:=\s*(.*?)(?=^\w|\Z)", text, re.M | re.S)
    if not m:
        return None
    return m.group(1).replace("\\\n", " ")


def makefile_var(player: str, name: str, depth: int = 0) -> list[str]:
    """Expand a simple `NAME := a b $(OTHER) c` variable from player/Makefile.

    Only the two constructs this Makefile actually uses are handled: line
    continuations and `$(VAR)` references.  Anything else is ignored rather
    than guessed, so a fancy new construct shows up as a smaller list instead
    of a silently wrong one.
    """
    if depth > 8:
        return []
    text = read(os.path.join(player, "Makefile"))
    body = _var_body(text, name)
    if body is None:
        return []
    for _ in range(8):
        changed = False

        def sub(m: re.Match) -> str:
            nonlocal changed
            changed = True
            return " ".join(makefile_var(player, m.group(1), depth + 1))

        body = re.sub(r"\$\((\w+)\)", sub, body)
        if not changed:
            break
    return [tok for tok in body.split() if tok.endswith((".c", ".cpp", ".h"))]


def ref_sources(player: str) -> list[str]:
    """The reference frontend's compilation units (REF_SRCS).

    Added in ADR-0100 Phase 2b: `frontends/ref/` is the zero-exemption case, so
    its .c files are audited by A13 exactly like the shell's.
    """
    return [rel for rel in makefile_var(player, "REF_SRCS") if rel.endswith(".c")]


def classic_sources(player: str) -> list[str]:
    """The Classic Click Wheel frontend's compilation units (CLASSIC_SRCS)."""
    return [rel for rel in makefile_var(player, "CLASSIC_SRCS") if rel.endswith(".c")]


def shell_ui_sources(player: str) -> list[str]:
    """The frontend compilation units (SHELL_UI_SRCS), plus each .c's header."""
    srcs = makefile_var(player, "SHELL_UI_SRCS")
    out: list[str] = []
    for rel in srcs:
        if rel.endswith(".c"):
            out.append(rel)
            hdr = rel[:-2] + ".h"
            if os.path.exists(os.path.join(player, hdr)):
                out.append(hdr)
    for d in A13_HEADER_DIRS:
        dirpath = os.path.join(player, d)
        if not os.path.isdir(dirpath):
            continue
        for dirpath2, _dirs, files in os.walk(dirpath):
            for name in files:
                if name.endswith(".h"):
                    out.append(os.path.relpath(os.path.join(dirpath2, name),
                                               player))
    for rel in A13_EXTRA_HEADERS:
        if os.path.exists(os.path.join(player, rel)):
            out.append(rel)
    # de-dup, keep order
    seen: set[str] = set()
    uniq = []
    for rel in out:
        if rel not in seen:
            seen.add(rel)
            uniq.append(rel)
    return uniq


def is_exempt(rel: str) -> bool:
    return rel.startswith(A13_EXEMPT_PREFIXES) or rel in A13_EXEMPT_FILES


def frontend_include_hits(player: str) -> list[tuple[str, str]]:
    """(file, header) pairs where a frontend unit includes a denied header."""
    hits: list[tuple[str, str]] = []
    for rel in shell_ui_sources(player) + ref_sources(player) + classic_sources(player):
        if is_exempt(rel):
            continue
        path = os.path.join(player, rel)
        if not os.path.exists(path):
            continue
        for hdr in INCLUDE_RE.findall(read(path)):
            if hdr.startswith(FRONTEND_HEADER_DENY):
                hits.append((rel, hdr))
    return sorted(set(hits))


def frontend_core_members(player: str) -> list[str]:
    """Frontend files outside the baseline that still reach into `->core`."""
    hits = []
    for rel in shell_ui_sources(player) + ref_sources(player) + classic_sources(player):
        if is_exempt(rel):
            continue
        path = os.path.join(player, rel)
        if not os.path.exists(path):
            continue
        for lineno, line in enumerate(read(path).splitlines(), 1):
            code = line.split("//", 1)[0]
            if CODE_MEMBER_RE.search(code):
                hits.append(f"{rel}:{lineno}")
    return hits


def _shared_symbols(player: str, sources: list[str], build: str,
                    subdirs: tuple[str, ...]) -> set[str]:
    shared_srcs = (set(makefile_var(player, "CORESRCS")) |
                   set(makefile_var(player, "WIRESRCS"))) & set(sources)
    syms: set[str] = set()
    for rel in sorted(shared_srcs):
        for sub in subdirs:
            obj = os.path.join(player, build, sub, rel[:-2] + ".o")
            if os.path.exists(obj):
                syms |= defined_symbols(obj)
    return syms


def shared_frontend_symbols(player: str, build: str = "build-host") -> set[str]:
    """Symbols the shell gets by compiling a *daemon source file directly*.

    The compat shell still builds e.g. eq/eq_curve.c and display_config.c into
    itself.  Those names legitimately appear in both the shell and the core
    archive, but they are not shadowing: it is the same implementation.  A14's
    second formula subtracts them so the ratchet only sees real shadows.
    """
    return _shared_symbols(player, makefile_var(player, "SHELL_UI_SRCS"),
                           build, ("shellui", "shell"))


def shared_ref_symbols(player: str, build: str = "build-host") -> set[str]:
    """The one shared helper (log.c) the reference frontend also compiles."""
    return _shared_symbols(player, ref_sources(player), build, ("ref",))


def ref_symbols(player: str) -> set[str]:
    """Every symbol the built musicos-ui-ref-host defines (local ones too)."""
    exe = os.path.join(player, "musicos-ui-ref-host")
    if not os.path.exists(exe):
        return set()
    return all_defined_symbols(exe)


def classic_symbols(player: str) -> set[str]:
    """Every symbol the built musicos-ui-classic-host defines (local ones too)."""
    exe = os.path.join(player, "musicos-ui-classic-host")
    if not os.path.exists(exe):
        return set()
    return all_defined_symbols(exe)


def compat_source(player: str, unit: str) -> str | None:
    for d in ("compat_shim", "client"):
        rel = os.path.join(d, unit + ".c")
        if os.path.exists(os.path.join(player, rel)):
            return rel
    return None


def compat_objects(player: str, build: str = "build-host") -> list[str]:
    """Compiled compat units under the host shell object tree (if built)."""
    dirs = [os.path.join(player, build, "shell", "compat_shim"),
            os.path.join(player, build, "shell", "client"),
            os.path.join(player, build, "shellui", "compat_shim"),
            os.path.join(player, build, "shellui", "client"),
            # Device shell objects are not stripped, so they can be audited
            # too (the linked build/musicos-shell.arm is stripped and cannot).
            os.path.join(player, "build", "shellui", "compat_shim"),
            os.path.join(player, "build", "shellui", "client")]
    found = []
    for d in dirs:
        if not os.path.isdir(d):
            continue
        for unit in COMPAT_UNITS:
            obj = os.path.join(d, unit + ".o")
            if os.path.exists(obj):
                found.append(obj)
    return found


def defined_symbols(path: str) -> set[str]:
    """Global symbols a file/archive defines (T/D/R/B uppercase nm types)."""
    try:
        out = subprocess.run(["nm", "--defined-only", "-P", path],
                             capture_output=True, text=True, check=False).stdout
    except FileNotFoundError:
        return set()
    syms = set()
    for line in out.splitlines():
        parts = line.split()
        if len(parts) >= 2 and parts[1] in ("T", "D", "R", "B", "W", "V"):
            syms.add(parts[0])
    return syms


def all_defined_symbols(path: str) -> set[str]:
    """Like defined_symbols() but with every nm type, including local t/d/b.

    A14's second formula needs the local names too: `-fvisibility=hidden` turns
    a shadowing symbol into a local one, and `nm --defined-only -g` would then
    report nothing.
    """
    try:
        out = subprocess.run(["nm", "--defined-only", "-P", path],
                             capture_output=True, text=True, check=False).stdout
    except FileNotFoundError:
        return set()
    syms = set()
    for line in out.splitlines():
        parts = line.split()
        if len(parts) >= 2 and parts[1] not in ("U", "u"):
            syms.add(parts[0])
    return syms


def backend_symbols(player: str, build: str = "build-host") -> set[str]:
    """Symbols the daemon side legitimately defines.

    S_backend = libmusicos_core.a + the daemon-side units.  This is what the
    compat shell is allowed to shadow (only through the frozen baseline); a new
    shadow of anything else is the failure A14 exists to catch.  Prefix rules
    were tried first and produced hundreds of false positives on legitimate
    page symbols.
    """
    syms: set[str] = set()
    core = os.path.join(player, build, "libmusicos_core.a")
    if os.path.exists(core):
        syms |= defined_symbols(core)
    # The daemon-only entry unit is compiled into build-host/daemon/daemon/.
    for extra in ("daemon/musicosd_main.c",):
        base = extra[:-2] + ".o"
        for sub in ("daemon", "hcore"):
            obj = os.path.join(player, build, sub, base)
            if os.path.exists(obj):
                syms |= defined_symbols(obj)
    syms.discard("main")
    # ADR-0100 D5: the wire layer is shared with the frontend, never part of
    # the backend symbol set.  Subtracting it also covers an incremental tree
    # where an old `json.o` member is still sitting in libmusicos_core.a
    # (Phase 0 moved that file into libmusicos_wire.a).
    wire = os.path.join(player, build, "libmusicos_wire.a")
    if os.path.exists(wire):
        syms -= defined_symbols(wire)
    return syms


def shell_symbols(player: str, build: str = "build-host") -> set[str]:
    """Every symbol defined by the built host shell, local ones included."""
    exe = os.path.join(player, "musicos-shell-host")
    if not os.path.exists(exe):
        return set()
    return all_defined_symbols(exe)


def baseline_path(scripts_dir: str, name: str) -> str:
    return os.path.join(scripts_dir, name)


def read_baseline(path: str) -> list[str]:
    if not os.path.exists(path):
        return []
    return [ln.strip() for ln in read(path).splitlines()
            if ln.strip() and not ln.startswith("#")]


def write_baseline(path: str, header: str, items: list[str]) -> None:
    with open(path, "w", encoding="utf-8") as fh:
        fh.write(header)
        for item in sorted(set(items)):
            fh.write(item + "\n")
