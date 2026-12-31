#!/usr/bin/env python3
"""arch-check.py - mechanical enforcement of the musicOS layer rules.

The architecture documents (ADR-0027, ADR-0092) describe three layers:

    core  audio, library, storage, config: no widgets, no LVGL
    ui    pages, scenes, widgets: may use core and LVGL
    app   wiring, CLI, platform glue: may use everything

Until now every rule was a comment: nothing failed when a service file started
including `lvgl/lvgl.h`, or when a GPU scene opened its own EGL frame outside
the scene envelope.  These checks are deliberately cheap and source-based so
they run in a second and can gate commits (`make lint`).

Usage:
    scripts/arch-check.py [--player-dir player] [--verbose]

Exit status: 0 clean, 1 violations found.
"""
from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys

# ---------------------------------------------------------------------------
# The service layer, as declared in player/Makefile (CORESRCS).  Kept in sync by
# check_a2 so the two cannot drift.
# ---------------------------------------------------------------------------
CORE_HEADER_DENY = (
    "lvgl/",
    "lvgl.h",
    "lv_conf.h",
    "frontends/",
)

# Explicit layer classification for files that live next to service code but do
# not belong in libmusicos_core.a.  This is not an "allowed violation" list: each entry
# states the layer it belongs to and why, so a new file cannot drift in silently
# and a file here is never treated as service code.
LAYER_CLASSIFICATION = {
    "out_sdl.c": (
        "core (host only)",
        "desktop/macOS SDL3 output backend: LVGL-free but compiled only by the "
        "host target, because the ARM rootfs has no SDL3",
    ),
    "musicosd_main.c": (
        "daemon entry",
        "daemon binary main(): links libmusicos_core.a rather than living inside it",
    ),
    "stub.c": (
        "daemon stub (unused on device)",
        "desktop no-gadget USB DAC backend stub: replaced by platform/sim/usbdac_sim.c",
    ),
}

# Directories whose non-UI files must be classified: either in CORESRCS or in
# LAYER_CLASSIFICATION.
CORE_DIRS = (
    "daemon",
    "daemon/core",
    "daemon/rpc",
    "daemon/audio",
    "daemon/media",
    "daemon/library",
    "daemon/power",
    "daemon/storage",
    "daemon/bt",
    "daemon/wifi",
    "daemon/airplay",
    "daemon/web",
    "daemon/btsink",
    "daemon/usbdac",
    "daemon/eq",
    "daemon/dsp",
)
CORE_ROOT_FILES = (
    "shared/log.c",
    "shared/fsutil.c",
    "shared/pathcfg.c",
    "shared/display_config.c",
    "shared/region_config.c",
    "shared/power_config.c",
    "shared/eq_profile.c",
    "shared/i18n.c",
)

# scene file -> GPU_SCENE_* enum it must claim
GPU_SCENES = {
    "frontends/lvgl/ui/gpu_home.c": "HOME",
    "frontends/lvgl/ui/gpu_browser.c": "BROWSER",
    "frontends/lvgl/ui/gpu_panel.c": "PANEL",
    "frontends/lvgl/visualizer/gpu_fft.c": "VISUALIZER",
    "frontends/lvgl/page/playlist.c": "PLAYLIST",
}
# Scenes that render their own frame.  frontends/lvgl/page/playlist.c claims PLAYLIST
# but delegates the drawing to gpu_browser_frame(), so it has no envelope of its own.
GPU_FRAME_SCENES = (
    "frontends/lvgl/ui/gpu_home.c",
    "frontends/lvgl/ui/gpu_browser.c",
    "frontends/lvgl/ui/gpu_panel.c",
    "frontends/lvgl/visualizer/gpu_fft.c",
)


class Report:
    def __init__(self, verbose: bool) -> None:
        self.verbose = verbose
        self.violations: list[str] = []
        self.notes: list[str] = []

    def fail(self, check: str, msg: str) -> None:
        self.violations.append(f"[{check}] {msg}")

    def note(self, msg: str) -> None:
        if self.verbose:
            self.notes.append(msg)


def read(path: str) -> str:
    with open(path, "r", encoding="utf-8", errors="replace") as fh:
        return fh.read()


def makefile_core_sources(player: str) -> list[str]:
    """Extract CORESRCS from the Makefile (the single source of truth)."""
    makefile = os.path.join(player, "Makefile")
    if not os.path.exists(makefile):
        return []
    text = read(makefile)
    m = re.search(r"^CORESRCS\s*:=(.*?)(?=^\w|\Z)", text, re.M | re.S)
    if not m:
        return []
    body = m.group(1)
    body = body.replace("\\\n", " ")
    files = []
    for tok in body.split():
        if tok.startswith("$") or "-" in tok:
            continue
        if tok.endswith(".c"):
            files.append(tok)
    return files


def check_a1_core_includes(player: str, report: Report, core: list[str]) -> None:
    """Service sources *and their headers* must not include the UI layer."""
    targets = list(core)
    # The .h files next to service sources are part of the boundary too: a
    # header that pulls in ui/ makes every consumer a UI file.
    for rel in core:
        hdr = rel[:-2] + ".h"
        if os.path.exists(os.path.join(player, hdr)):
            targets.append(hdr)
    if os.path.exists(os.path.join(player, "daemon/audio/out_sdl.c")):
        targets.append("daemon/audio/out_sdl.c")
    for rel in targets:
        path = os.path.join(player, rel)
        if not os.path.exists(path):
            report.fail("A1", f"{rel}: listed in CORESRCS but missing")
            continue
        for lineno, line in enumerate(read(path).splitlines(), 1):
            m = re.match(r'\s*#\s*include\s*[<"]([^>"]+)[>"]', line)
            if not m:
                continue
            inc = m.group(1)
            for deny in CORE_HEADER_DENY:
                if inc.startswith(deny) or inc == deny:
                    report.fail(
                        "A1",
                        f"{rel}:{lineno}: core file includes '{inc}' "
                        f"(forbidden: {deny})",
                    )
                    break
        report.note(f"A1 {rel}: clean")


def check_a2_classification(player: str, report: Report, core: list[str]) -> None:
    """Every service-directory source is either in CORESRCS or explicitly allowed."""
    core_set = set(core)
    candidates: list[str] = []
    for d in CORE_DIRS:
        full = os.path.join(player, d)
        if not os.path.isdir(full):
            continue
        for name in sorted(os.listdir(full)):
            if not name.endswith(".c"):
                continue
            rel = f"{d}/{name}"
            # UI-side files inside these dirs are named *_ui.c / *pages* / *sim*.
            if re.search(r"(_ui|pages|sim|shell)", name):
                continue
            candidates.append(rel)
    candidates.extend(CORE_ROOT_FILES)

    for rel in candidates:
        if not os.path.exists(os.path.join(player, rel)):
            continue
        if rel in core_set:
            continue
        base = os.path.basename(rel)
        if base in LAYER_CLASSIFICATION:
            layer, why = LAYER_CLASSIFICATION[base]
            report.note(f"A2 {rel}: classified {layer} - {why}")
            continue
        report.fail(
            "A2",
            f"{rel}: neither in CORESRCS nor classified in LAYER_CLASSIFICATION "
            f"- decide which layer it belongs to",
        )


def check_a3_core_flags(player: str, report: Report) -> None:
    """The core rule *and its command line* must not inherit UI_SCALE_FLAGS /
    LVGL include paths."""
    makefile = os.path.join(player, "Makefile")
    if not os.path.exists(makefile):
        return
    text = read(makefile)
    for m in re.finditer(r"^\$\(CORE_BUILD\)/%.o:.*$", text, re.M):
        line = m.group(0)
        if "UI_SCALE_FLAGS" in line:
            report.fail("A3", "core object rule uses UI_SCALE_FLAGS")
        if "LVGL_DIR" in line:
            report.fail("A3", "core object rule references LVGL_DIR")
    # The recipe body is where the flags actually land.
    body = re.search(r"^\$\(CORE_BUILD\)/%.o:.*?\n((?:\t.*\n)+)", text, re.M)
    if body:
        recipe = body.group(1)
        if "UI_SCALE_FLAGS" in recipe:
            report.fail("A3", "core recipe passes UI_SCALE_FLAGS")
        if "LVGL_DIR" in recipe:
            report.fail("A3", "core recipe references LVGL_DIR")
        if "-MMD" not in recipe:
            report.fail("A3", "core recipe has no -MMD (header deps missing)")
    if "CORE_CFLAGS" not in text:
        report.fail("A3", "Makefile has no CORE_CFLAGS (core build lost its own flags)")
        return
    # Ask make for the *expanded* flags: the definition filters the LVGL paths
    # out, so grepping the text proves nothing.
    try:
        out = subprocess.run(
            ["make", "-s", "--no-print-directory",
             "--eval=print-core-flags: ; @echo $(CORE_CFLAGS)",
             "print-core-flags"],
            cwd=player, capture_output=True, text=True, timeout=120, check=False,
        ).stdout
    except (FileNotFoundError, subprocess.TimeoutExpired):
        report.note("A3: cannot expand CORE_CFLAGS, skipped")
        return
    for bad in ("third_party/lvgl", "ui_scale.h",
                "-DLV_CONF_INCLUDE_SIMPLE"):
        if bad in out:
            report.fail("A3", f"CORE_CFLAGS contains '{bad}'")
    report.note(f"A3: CORE_CFLAGS = {out.strip()[:120]}...")


CORE_SYMBOL_DENY = ("lv_", "ui_", "page_", "settings_", "browser_", "app_",
                   "usbdac_ui_", "btsink_ui_", "eq_ui_", "vis_", "power_ui_",
                   "player_ui_")


def is_ui_or_gl_symbol(sym: str) -> bool:
    """True for any symbol the headless core must not reference (ADR-0098 D2).

    Prefix rules, plus EGL/GLES/present (the archive is linked with EGL/GLES
    stubs and a present_* implementation only by the shell, never by the core).

    `gl` needs care: a naive "startswith('gl')" also matches libc's glob()/
    globfree(), which any directory walk may legitimately use.  Real GLES
    entry points are `gl` + uppercase (glViewport) or `gl_` + lowercase
    (gl_common_*); `glob*` is neither.
    """
    if sym.startswith(CORE_SYMBOL_DENY):
        return True
    if sym.startswith("egl"):
        return True
    if sym.startswith("present_"):
        return True
    if len(sym) > 2 and sym[0] == "g" and sym[1] == "l":
        return sym[2].isupper() or sym[2] == "_"
    return False


def check_a4_archive(player: str, report: Report) -> None:
    """Every built libmusicos_core.a must not reference LVGL or the UI layer."""
    found = False
    for build in ("build", "build-wm1a"):
        archive = os.path.join(player, build, "libmusicos_core.a")
        if not os.path.exists(archive):
            continue
        found = True
        try:
            out = subprocess.run(
                ["nm", "-u", archive], capture_output=True, text=True, check=False
            ).stdout
        except FileNotFoundError:
            report.note("A4: nm not available, skipped")
            return
        # `nm -u` prints archive member headers as "name.o:" lines; they are
        # not symbols (and "settings.o:" used to trip the deny list).
        tokens = [tok for tok in out.split() if not tok.endswith(":")]
        bad = sorted({s for s in tokens if is_ui_or_gl_symbol(s)})
        for sym in bad:
            report.fail("A4", f"{build}/libmusicos_core.a references '{sym}'")
    if not found:
        report.note("A4: libmusicos_core.a not built yet, skipped")


def check_a5_scenes(player: str, report: Report) -> None:
    """GPU scenes go through the scene envelope, not their own EGL frame."""
    hdr = os.path.join(player, "frontends", "lvgl", "ui", "gpu_scene.h")
    if os.path.exists(hdr):
        body = read(hdr)
        if "gpu_scene_render_frame" not in body:
            report.note(
                "A5: gpu_scene.h has no gpu_scene_render_frame() yet "
                "(MNT-05 item 1)"
            )
    # The claim lives next to the ownership decision (ui.c), not in the scene
    # file; what matters is that every scene is claimed exactly by name.
    claim_locations: dict[str, list[str]] = {}
    for dirpath, _dirs, files in os.walk(player):
        if "/build" in dirpath or "third_party" in dirpath:
            continue
        for name in files:
            if not name.endswith(".c"):
                continue
            full = os.path.join(dirpath, name)
            body = read(full)
            for _rel, enum in GPU_SCENES.items():
                macro = "GPU_SCENE_" + enum
                if re.search(rf"gpu_scene_claim\s*\(\s*{macro}\b", body):
                    claim_locations.setdefault(enum, []).append(
                        os.path.relpath(full, player)
                    )
    for rel, enum in GPU_SCENES.items():
        path = os.path.join(player, rel)
        if not os.path.exists(path):
            report.fail("A5", f"{rel}: listed but missing")
            continue
        if not claim_locations.get(enum):
            report.fail("A5", f"{rel} is never claimed via gpu_scene_claim(GPU_SCENE_{enum})")
        report.note(f"A5 {rel}: claimed from {claim_locations.get(enum)}")
        # Every frame that opens through the envelope must have a close on
        # every path that follows, or the surface stays locked for the next
        # scene.  (One begin may be followed by several ends: the early-exit
        # paths close too, e.g. gpu_panel's sheet branch.)
        if rel not in GPU_FRAME_SCENES:
            continue
        scene_body = read(path)
        begins = len(re.findall(r"gl_common_frame_begin\s*\(", scene_body))
        ends = len(re.findall(r"gl_common_frame_end\s*\(", scene_body))
        if begins == 0:
            # Every scene goes through the envelope now: a new scene that opens
            # its own surface is exactly what this rule exists to catch.
            report.fail("A5", f"{rel}: no gl_common_frame_begin() frame")
        elif ends < begins:
            report.fail(
                "A5",
                f"{rel}: {begins} gl_common_frame_begin() but only {ends} "
                f"gl_common_frame_end() - an unpaired begin locks the surface",
            )


LINK_RE = re.compile(r"\[[^\]]+\]\(([^)#][^)]*)\)")


# Files that own GL geometry.  They may use UI_SCREEN_W/H only through
# ui_sz()/ui_scale(); the check below rejects the raw forms.
GPU_GEOMETRY_FILES = (
    "frontends/lvgl/ui/gpu_home.c",
    "frontends/lvgl/ui/gpu_browser.c",
    "frontends/lvgl/ui/gpu_panel.c",
    "frontends/lvgl/ui/overlay_tex.c",
    "frontends/lvgl/visualizer/gpu_fft.c",
)


def check_a8_gpu_scale(player: str, report: Report) -> None:
    """GPU scenes must composite in physical pixels (MUSICOS_SCALE aware)."""
    for rel in GPU_GEOMETRY_FILES:
        path = os.path.join(player, rel)
        if not os.path.exists(path):
            report.fail("A8", f"{rel}: missing")
            continue
        body = read(path)
        # SCR_W/SCR_H must be defined in terms of ui_scale().
        for macro in ("SCR_W", "SCR_H"):
            m = re.search(rf"^#define {macro} (.*)$", body, re.M)
            if m and "ui_scale()" not in m.group(1):
                report.fail("A8", f"{rel}: {macro} is '{m.group(1).strip()}', "
                                   f"not scale aware")
        # Raw design constants must not reach GL geometry calls.
        for lineno, line in enumerate(body.splitlines(), 1):
            if line.lstrip().startswith(("#define", "*", "/*", "//")):
                continue
            if re.search(r"glViewport\([^)]*UI_SCREEN_[WH]", line):
                report.fail("A8", f"{rel}:{lineno}: glViewport uses the design "
                                   f"size")
            if re.search(r"glScissor\([^)]*UI_SCREEN_[WH]", line):
                report.fail("A8", f"{rel}:{lineno}: glScissor uses the design "
                                   f"size")
            if re.search(r"glTex(Image|SubImage)2D\([^)]*UI_SCREEN_[WH]", line):
                report.fail("A8", f"{rel}:{lineno}: texture size uses the design "
                                   f"size")
    report.note(f"A8: {len(GPU_GEOMETRY_FILES)} scene files are scale aware")


def check_a9_bare_extern(player: str, report: Report) -> None:
    """No top-level `extern` in a .c file (ADR-0092 D4).

    A cross-file declaration in a .c is invisible to the dependency graph: two
    copies can drift apart in type or constness and the linker stays quiet
    (browser.c used to re-declare seven player_ui_* functions with no header in
    between).  Every external symbol must come from a .h.
    """
    files = 0
    for dirpath, dirs, names in os.walk(player):
        dirs[:] = [d for d in dirs
                   if d not in ("build", "third_party", "dist", "wasm-deps")
                   and not d.startswith("build")]
        for name in names:
            if not name.endswith((".c", ".cpp")):
                continue
            rel = os.path.relpath(os.path.join(dirpath, name), player)
            if rel.endswith("_test.c"):
                continue          # tests may declare fixtures of their own
            files += 1
            for lineno, line in enumerate(read(os.path.join(dirpath, name))
                                          .splitlines(), 1):
                # `extern "C"` is a linkage specification, not a declaration
                # smuggled into a .c; the C++ probe files need it.
                if re.match(r'^extern\s+(?!")', line):
                    report.fail(
                        "A9",
                        f"{rel}:{lineno}: bare top-level 'extern' - declare it "
                        f"in a header (e.g. audio/internal.h, ui/gl_es2.h)",
                    )
    report.note(f"A9: {files} .c/.cpp files have no bare extern")


# Ratchet table: these files are already over the 600-line soft limit and are
# registered at (current + 30 lines).  They may shrink, never grow past their
# entry; a new file gets no entry and is hard-capped at the soft limit.
FILE_LINE_LIMIT = 600
FILE_LINE_CEILINGS = {
    "daemon/power/power.c": 1470,
    "frontends/lvgl/browser/browser.c": 1359,
    "daemon/bt/backend.c": 1317,
    "frontends/lvgl/ui/ui.c": 1307,
    "frontends/lvgl/app/app_ports.c": 200,
    "frontends/lvgl/ui/gpu_home.c": 1162,
    "daemon/btsink/backend.c": 1003,
    "frontends/lvgl/settings/page_bt.c": 942,
    "frontends/lvgl/settings/page_storage.c": 843,
    "platform/host/present_sdl3.c": 842,
    "frontends/lvgl/browser/browser_sheets.c": 839,
    "daemon/audio/audio.c": 833,
    "frontends/lvgl/page/trackinfo.c": 781,
    "frontends/lvgl/ui/ui_playback.c": 771,
    "daemon/core/session.c": 742,
    "frontends/lvgl/ui/ui_input.c": 751,
    "daemon/library/scan.c": 744,
    "frontends/lvgl/settings/page_system.c": 740,
    "frontends/lvgl/ui/cover_thumbs.c": 731,
    "frontends/lvgl/eq/eq_ui.c": 722,
    "daemon/storage/storage.c": 704,
    "daemon/audio/volume.c": 683,
    "daemon/audio/mix.c": 680,
    "daemon/usbdac/backend.c": 673,
    "daemon/library/store.c": 672,
    "frontends/lvgl/settings/ui.c": 663,
    "frontends/lvgl/eq/eq_pro.c": 663,
}


def check_a10_file_size(player: str, report: Report) -> None:
    """Stop the 2,000-line file from coming back (ADR-0092 D4).

    Generated font tables (frontends/lvgl/ui/fonts/) and tests are exempt: their size is data,
    not code structure.  Everything else either fits under the soft limit or is
    in FILE_LINE_CEILINGS, whose entry is the *maximum* - the ratchet never
    moves up with the file.
    """
    for dirpath, dirs, names in os.walk(player):
        dirs[:] = [d for d in dirs
                   if d not in ("build", "third_party", "dist")
                   and not d.startswith("build")]
        for name in names:
            if not name.endswith(".c") or name.endswith("_test.c"):
                continue
            full = os.path.join(dirpath, name)
            rel = os.path.relpath(full, player)
            if rel.startswith("frontends/lvgl/ui/fonts/"):
                continue          # generated glyph bitmaps
            n = len(read(full).splitlines())
            ceiling = FILE_LINE_CEILINGS.get(rel)
            if ceiling is None:
                if n > FILE_LINE_LIMIT:
                    report.fail(
                        "A10",
                        f"{rel}: {n} lines > {FILE_LINE_LIMIT} and not in "
                        f"FILE_LINE_CEILINGS - split it, do not raise the limit",
                    )
            elif n > ceiling:
                report.fail(
                    "A10",
                    f"{rel}: {n} lines > ratchet ceiling {ceiling}",
                )
    report.note(f"A10: {len(FILE_LINE_CEILINGS)} ratcheted files")


# ---------------------------------------------------------------------------
# ADR-0100: libmusicos_frontend.a gates.  A11/A12 arm themselves once Phase 1
# creates the SDK; A13/A14 are live from Phase 0 and only ever shrink.
# ---------------------------------------------------------------------------
SCRIPTS_DIR = os.path.dirname(os.path.abspath(__file__))
INCLUDES_BASELINE = os.path.join(SCRIPTS_DIR, "arch-frontend-includes.baseline")
SYMBOLS_BASELINE = os.path.join(SCRIPTS_DIR, "arch-compat-symbols.baseline")
PRIMITIVES_BASELINE = os.path.join(SCRIPTS_DIR, "arch-compat-primitives.baseline")
MEMBERS_BASELINE = os.path.join(SCRIPTS_DIR, "arch-frontend-core-members.baseline")


def _af():
    """Import the shared analysis module (same directory as this script)."""
    import arch_frontend
    return arch_frontend


def check_a11_sdk_headers(player: str, report: Report) -> None:
    """The SDK's public headers compile standalone and with no `-I.` escape.

    Two independent halves:
      1. the *expanded* FRONTEND_CFLAGS / FRONTEND_DEV_CFLAGS from the Makefile
         must contain only the SDK's own include roots and none of the four
         forbidden flags (the device archive has its own, identical contract);
      2. every public header is compiled alone with only -Ifrontend/include.
    Checking the expanded variable (instead of grepping recipe text) is what
    makes a new variable indirection unable to smuggle -I. back in.
    """
    frontend = os.path.join(player, "sdk")
    inc = os.path.join(frontend, "include", "musicos_frontend")
    if not os.path.isdir(frontend):
        report.note("A11: player/sdk/ does not exist yet (ADR-0100 Phase 1)")
        return

    text = read(os.path.join(player, "Makefile"))
    # Literal recipe scan: any line that drives the SDK build must not carry a
    # forbidden token even before expansion.
    forbidden = (
        (r"(?<!\S)-I\.(?=\s|$)", "-I."),
        (r"-I\$\(LVGL_DIR\)", "-I$(LVGL_DIR)"),
        (r"\bUI_SCALE_FLAGS\b", "UI_SCALE_FLAGS"),
        (r"(?<!\S)-DMUSICOS_SHELL\b", "-DMUSICOS_SHELL"),
    )
    for lineno, line in enumerate(text.splitlines(), 1):
        if not re.search(r"FRONTEND(_DEV)?_CFLAGS|sdk/src/", line):
            continue
        if not line.startswith("\t"):
            continue
        for pattern, label in forbidden:
            if re.search(pattern, line):
                report.fail("A11", f"frontend recipe passes {label}: "
                                   f"{line.strip()[:90]}")

    # Expanded-flags scan: this is the command line that actually compiles the
    # archives, so `FRONTEND_CFLAGS := $(SOMETHING) -I.` cannot hide.  The ARM
    # rule (ADR-0100 Phase 2a) is audited with the same rules, plus the device
    # define that selects the runtime socket path.
    variants = (
        ("FRONTEND_CFLAGS", "print-frontend-flags", "-DMUSICOS_HOST",
         "-DMUSICOS_DEVICE"),
        ("FRONTEND_DEV_CFLAGS", "print-frontend-dev-flags",
         "-DMUSICOS_DEVICE", "-DMUSICOS_HOST"),
    )
    for var, target, need, deny in variants:
        try:
            out = subprocess.run(
                ["make", "-s", "--no-print-directory",
                 f"--eval={target}: ; @echo $({var})", target],
                cwd=player, capture_output=True, text=True, timeout=120,
                check=False,
            ).stdout
        except (FileNotFoundError, subprocess.TimeoutExpired):
            out = ""
        if not out.strip():
            report.fail("A11", f"cannot expand {var} from player/Makefile")
            continue
        tokens = out.split()
        bad = []
        for tok in tokens:
            if tok in ("-I.", "-DLV_CONF_INCLUDE_SIMPLE"):
                bad.append(tok)
            elif tok.startswith("-I") and "lvgl" in tok:
                bad.append(tok)
            elif tok == "-DMUSICOS_SHELL":
                bad.append(tok)
        if "ui_scale.h" in out:
            bad.append("-include ui_scale.h")
        if "sdk/include" not in out:
            bad.append("missing -Isdk/include")
        if "shared/wire/include" not in out:
            bad.append("missing -Ishared/wire/include")
        if need not in tokens:
            bad.append(f"missing {need}")
        if deny in tokens:
            bad.append(f"must not carry {deny}")
        for tok in bad[:10]:
            report.fail("A11", f"{var} contains '{tok}'")
        report.note(f"A11: {var} = {out.strip()[:120]}...")

    if not os.path.isdir(inc):
        report.fail("A11", "player/sdk/include/musicos_frontend/ is missing")
        return

    import tempfile
    cc = os.environ.get("CC", "cc")
    count = 0
    for hdr in sorted(os.listdir(inc)):
        if not hdr.endswith(".h"):
            continue
        count += 1
        with tempfile.NamedTemporaryFile("w", suffix=".c", delete=False) as fh:
            fh.write(f"#include <musicos_frontend/{hdr}>\nint main(void) {{ return 0; }}\n")
            src = fh.name
        try:
            r = subprocess.run(
                [cc, "-std=c99", "-Wall", "-Wextra", "-Werror", "-pedantic",
                 "-fsyntax-only", "-I", os.path.join(frontend, "include"), src],
                capture_output=True, text=True, check=False)
            if r.returncode != 0:
                report.fail("A11", f"musicos_frontend/{hdr}: {r.stderr.strip()[:200]}")
        finally:
            os.unlink(src)
    report.note(f"A11: {count} public header(s)")


def check_a12_sdk_archive(player: str, report: Report) -> None:
    """libmusicos_frontend.a references no backend/UI symbol and links closed."""
    archive = os.path.join(player, "build-host", "libmusicos_frontend.a")
    if not os.path.exists(archive):
        report.note("A12: libmusicos_frontend.a not built yet (ADR-0100 Phase 1)")
        return
    af = _af()
    defined = af.defined_symbols(archive)
    try:
        out = subprocess.run(["nm", "-u", "-P", archive], capture_output=True,
                             text=True, check=False).stdout
    except FileNotFoundError:
        report.note("A12: nm not available, skipped")
        return
    # `nm -u -P archive` prints a "member.o:" header line per member; taking
    # column 0 blindly made those headers look like undefined symbols and
    # would have failed A12 the moment the SDK archive existed (P1-6).
    undefined: set[str] = set()
    for ln in out.splitlines():
        parts = ln.split()
        if len(parts) >= 2 and parts[1] in ("U", "u"):
            undefined.add(parts[0])
    external = undefined - defined

    backend = af.backend_symbols(player)
    for sym in sorted(external & backend)[:20]:
        report.fail("A12", f"libmusicos_frontend.a references backend symbol '{sym}'")
    for sym in sorted(external):
        if is_ui_or_gl_symbol(sym):
            report.fail("A12", f"libmusicos_frontend.a references UI/GL symbol '{sym}'")
    for sym in sorted(defined):
        if not (sym.startswith("mf_") or sym.startswith("mf__")):
            report.fail("A12", f"libmusicos_frontend.a exports non-mf_ symbol '{sym}'")

    # Closed link: an empty main may only pull libc/libm/pthread and wire.
    wire = os.path.join(player, "build-host", "libmusicos_wire.a")
    import tempfile
    with tempfile.NamedTemporaryFile("w", suffix=".c", delete=False) as fh:
        fh.write("int main(void) { return 0; }\n")
        src = fh.name
    try:
        cmd = [os.environ.get("CC", "cc"), "-o", "/dev/null", src, "-Wl,--whole-archive",
               archive, "-Wl,--no-whole-archive"]
        if os.path.exists(wire):
            cmd.append(wire)
        cmd += ["-lpthread", "-lm"]
        r = subprocess.run(cmd, capture_output=True, text=True, check=False)
        if r.returncode != 0:
            report.fail("A12", "libmusicos_frontend.a does not link closed: "
                        + r.stderr.strip()[:200])
    finally:
        os.unlink(src)
    report.note(f"A12: {len(defined)} exported symbol(s), {len(external)} external")


def _baseline_file_text(path: str) -> str:
    return read(path).strip() if os.path.exists(path) else ""


def check_a13_frontend_includes(player: str, report: Report) -> None:
    """No frontend unit includes a daemon-private header (Phase 4: zero)."""
    af = _af()
    # Phase 4 terminal lock: compat_shim/ is physically gone and baselines are
    # zero-line; a non-empty baseline/file is itself a regression.
    if os.path.exists(os.path.join(player, "compat_shim")):
        report.fail("A13", "player/compat_shim/ still exists - delete it")
    baseline_text = _baseline_file_text(INCLUDES_BASELINE)
    if baseline_text:
        report.fail("A13", "scripts/arch-frontend-includes.baseline must be "
                           "empty (0 lines) in Phase 4")
    hits = {f"{rel}:{hdr}" for rel, hdr in af.frontend_include_hits(player)}
    for item in sorted(hits)[:20]:
        report.fail("A13", f"frontend unit includes a backend header: {item}")

    members_text = _baseline_file_text(MEMBERS_BASELINE)
    if members_text:
        report.fail("A13", "scripts/arch-frontend-core-members.baseline must "
                           "be empty (0 lines) in Phase 4")
    for loc in af.frontend_core_members(player)[:20]:
        report.fail("A13", f"{loc}: frontend file still uses ->core")
    report.note(f"A13: {len(hits)} include(s), "
                f"{len(af.frontend_core_members(player))} ->core use(s); "
                "zero-lock enforced")


def check_a14_shadow_symbols(player: str, report: Report) -> None:
    """The shell must shadow no daemon backend symbol (Phase 4: zero)."""
    af = _af()
    symbols_text = _baseline_file_text(SYMBOLS_BASELINE)
    primitives_text = _baseline_file_text(PRIMITIVES_BASELINE)
    if symbols_text:
        report.fail("A14", "scripts/arch-compat-symbols.baseline must be "
                           "empty (0 lines) in Phase 4")
    if primitives_text:
        report.fail("A14", "scripts/arch-compat-primitives.baseline must be "
                           "empty (0 lines) in Phase 4")
    if os.path.exists(os.path.join(player, "compat_shim")):
        report.fail("A14", "player/compat_shim/ still exists - delete it")

    objs = af.compat_objects(player)
    if objs:
        report.fail("A14", f"{len(objs)} stale compat object(s) under build "
                           "tree - remove the compat build directory")

    ref = af.ref_symbols(player)
    backend = af.backend_symbols(player)
    if not backend:
        # A clean tree that has not built the daemon core yet has nothing to
        # compare against; `make ref-audit` builds it before auditing.
        if objs or ref:
            report.fail("A14", "backend symbol set is empty - build "
                               "build-host/libmusicos_core.a before auditing")
        else:
            report.note("A14: no core/ref binaries built yet; skipped")
        return

    shell = {s for s in af.shell_symbols(player)
             if not s.startswith(".") and not s.startswith("__")}
    if shell:
        shared = af.shared_frontend_symbols(player)
        # Same implementation compiled into both sides (eq_curve,
        # display_config, power_config, ...) is not a shadow.  Everything else
        # defined by the unstripped shell must not match the daemon side.
        offenders = sorted((shell - shared) & backend)
        for sym in offenders[:20]:
            report.fail("A14", f"musicos-shell-host defines backend symbol "
                               f"'{sym}' outside the compat baseline")
        report.note(f"A14: {len(shell)} shell symbol(s) (unstripped .symtab), "
                    f"{len(offenders)} backend shadow(s)")
    else:
        report.note("A14: musicos-shell-host not built yet "
                    "(build it before the final audit)")

    # ADR-0100 Phase 2b/4: the reference frontend is the zero-exemption case.
    # It must define none of the daemon's symbols at all.  Only the shared
    # libc-ish helper (log.c) is subtracted: same implementation, not shadow.
    if not ref:
        report.note("A14: musicos-ui-ref-host not built yet "
                    "(make ui-ref / make ref-audit)")
        return
    shared_ref = af.shared_ref_symbols(player)
    ref_offenders = sorted((ref & backend) - shared_ref)
    for sym in ref_offenders[:20]:
        report.fail("A14", f"musicos-ui-ref-host defines backend symbol '{sym}' "
                           "- the reference frontend has zero exemption")
    report.note(f"A14: musicos-ui-ref-host {len(ref)} symbol(s), "
                f"{len(ref_offenders)} backend shadow(s)")

    classic = af.classic_symbols(player)
    if classic:
        classic_offenders = sorted(classic & backend)
        for sym in classic_offenders[:20]:
            report.fail("A14", f"musicos-ui-classic-host defines backend symbol '{sym}' "
                               "- classic frontend has zero exemption")
        report.note(f"A14: musicos-ui-classic-host {len(classic)} symbol(s), "
                    f"{len(classic_offenders)} backend shadow(s)")
    else:
        report.note("A14: musicos-ui-classic-host not built yet "
                    "(make ui-classic / make classic-audit)")

METHOD_ROW_RE = re.compile(r"^\|\s*`([a-z][a-z0-9_]*\.[a-z0-9_.]+)`\s*\|", re.M)


def check_a15_protocol_doc(root: str, report: Report) -> None:
    """docs/frontend-protocol.md must list exactly the registered methods.

    ADR-0100 D6: the protocol document is the single hot source, so a method
    added to the C tables without a doc row (or a doc row for a method that no
    longer exists) fails lint instead of drifting until the next review.
    """
    doc = os.path.join(root, "docs", "frontend-protocol.md")
    if not os.path.exists(doc):
        report.fail("A15", "docs/frontend-protocol.md is missing (ADR-0100 D6)")
        return
    # Only the method-table section: the event table uses the same column
    # layout and would otherwise look like a list of methods.
    body = read(doc)
    m = re.search(r"^## 5\..*?$(.*?)^## 6\.", body, re.M | re.S)
    documented = set(METHOD_ROW_RE.findall(m.group(1) if m else ""))

    player = os.path.join(root, "player")
    registered: set[str] = set()
    rpc_dir = os.path.join(player, "daemon", "rpc")
    for name in os.listdir(rpc_dir):
        if not (name.startswith("rpc_") and name.endswith(".c")):
            continue
        for m in re.finditer(r'\{\s*"([a-z][a-z0-9_]*\.[a-z0-9_.]+)"\s*,', read(
                os.path.join(rpc_dir, name))):
            registered.add(m.group(1))
    for method in sorted(registered - documented)[:20]:
        report.fail("A15", f"{method} is registered but missing from "
                           "docs/frontend-protocol.md")
    for method in sorted(documented - registered)[:20]:
        report.fail("A15", f"docs/frontend-protocol.md lists '{method}' but no "
                           "C method table registers it")
    report.note(f"A15: {len(documented)} documented, {len(registered)} registered")


def check_a16_platform_archive(player: str, report: Report) -> None:
    """ADR-0105: libmusicos_platform.a compile isolation, public headers, and
    archive symbol purity (zero LVGL / SDK / daemon / shared-log coupling).
    """
    plat = os.path.join(player, "platform")
    inc = os.path.join(plat, "include", "musicos_platform")
    if not os.path.isdir(inc):
        report.fail("A16", "player/platform/include/musicos_platform/ is missing")
        return

    variants = (
        ("PLATFORM_HOST_CFLAGS", "print-platform-host-flags",
         "-DMUSICOS_HOST", "-DMUSICOS_DEVICE"),
        ("PLATFORM_DEV_CFLAGS", "print-platform-dev-flags",
         "-DMUSICOS_DEVICE", "-DMUSICOS_HOST"),
    )
    for var, target, need, deny in variants:
        try:
            out = subprocess.run(
                ["make", "-s", "--no-print-directory",
                 f"--eval={target}: ; @echo $({var})", target],
                cwd=player, capture_output=True, text=True, timeout=120,
                check=False,
            ).stdout
        except (FileNotFoundError, subprocess.TimeoutExpired):
            out = ""
        if not out.strip():
            report.fail("A16", f"cannot expand {var} from player/Makefile")
            continue
        tokens = out.split()
        bad = []
        for tok in tokens:
            if tok in ("-I.", "-DLV_CONF_INCLUDE_SIMPLE", "-DMUSICOS_SHELL"):
                bad.append(tok)
            elif tok.startswith("-I") and (
                "lvgl" in tok or "sdk/include" in tok or "bootui" in tok
            ):
                bad.append(tok)
        if "ui_scale.h" in out:
            bad.append("-include ui_scale.h")
        if "-Iplatform/include" not in tokens:
            bad.append("missing -Iplatform/include")
        if need not in tokens:
            bad.append(f"missing {need}")
        if deny in tokens:
            bad.append(f"must not carry {deny}")
        for tok in bad[:10]:
            report.fail("A16", f"{var} contains '{tok}'")
        report.note(f"A16: {var} = {out.strip()[:120]}...")

    import tempfile
    cc = os.environ.get("CC", "cc")
    count = 0
    for hdr in sorted(os.listdir(inc)):
        if not hdr.endswith(".h"):
            continue
        count += 1
        with tempfile.NamedTemporaryFile("w", suffix=".c", delete=False) as fh:
            fh.write(
                f"#include <musicos_platform/{hdr}>\n"
                "int main(void) { return 0; }\n"
            )
            src = fh.name
        try:
            r = subprocess.run(
                [cc, "-std=c99", "-Wall", "-Wextra", "-Werror", "-pedantic",
                 "-fsyntax-only", "-I", os.path.join(plat, "include"), src],
                capture_output=True, text=True, check=False,
            )
            if r.returncode != 0:
                report.fail("A16", f"musicos_platform/{hdr}: {r.stderr.strip()[:200]}")
        finally:
            os.unlink(src)
    report.note(f"A16: {count} public header(s)")

    archives = [os.path.join(player, "build-host", "libmusicos_platform.a")]
    dev_archive = os.path.join(player, "build", "libmusicos_platform.a")
    if os.path.exists(dev_archive):
        archives.append(dev_archive)
    if not os.path.exists(archives[0]):
        report.fail("A16", "build-host/libmusicos_platform.a not built")
        return
    af = _af()
    backend = af.backend_symbols(player)
    forbidden_prefixes = (
        "lv_", "mf_", "mf__", "core_", "library_", "audio_",
        "ui_", "page_", "settings_", "browser_", "log_",
    )
    for archive in archives:
        label = os.path.relpath(archive, player)
        defined = af.defined_symbols(archive)
        try:
            out = subprocess.run(["nm", "-u", "-P", archive], capture_output=True,
                                 text=True, check=False).stdout
        except FileNotFoundError:
            report.note("A16: nm not available, skipped")
            return
        undefined: set[str] = set()
        for ln in out.splitlines():
            parts = ln.split()
            if len(parts) >= 2 and parts[1] in ("U", "u"):
                undefined.add(parts[0])
        external = undefined - defined
        for sym in sorted(external & backend)[:20]:
            report.fail("A16", f"{label} references backend symbol '{sym}'")
        for sym in sorted(external):
            if sym.startswith(forbidden_prefixes):
                report.fail("A16", f"{label} references forbidden symbol '{sym}'")
        for sym in sorted(defined):
            if not (sym.startswith("present_") or sym.startswith("mp_")):
                report.fail("A16", f"{label} exports non-platform symbol '{sym}'")
        report.note(f"A16: {label}: {len(defined)} exported, {len(external)} external")


def check_a6_doc_links(root: str, report: Report) -> None:
    """Every Markdown file's local links must resolve (AGENTS.md DoD).

    Scanning the whole repository instead of a hand-kept hot list: the list ran
    stale the moment a new doc appeared, and docs/archive/ is cheap to check
    (2026-11-26 review P1-08)."""
    broken = 0
    docs: list[str] = []
    for dirpath, dirs, files in os.walk(root):
        dirs[:] = [d for d in dirs if d not in (".git", "build", "out", "dist",
                                                "third_party", ".tmp", ".tools",
                                                "node_modules", "build-wasm")]
        for name in files:
            if name.endswith(".md"):
                docs.append(os.path.relpath(os.path.join(dirpath, name), root))
    for rel in sorted(docs):
        path = os.path.join(root, rel)
        if not os.path.exists(path):
            continue
        base = os.path.dirname(path)
        for lineno, line in enumerate(read(path).splitlines(), 1):
            for m in LINK_RE.finditer(line):
                target = m.group(1).strip()
                if target.startswith(("http://", "https://", "mailto:", "#")):
                    continue
                target = target.split("#")[0]
                if not target:
                    continue
                if not os.path.exists(os.path.normpath(os.path.join(base, target))):
                    report.fail("A6", f"{rel}:{lineno}: broken link '{m.group(1)}'")
                    broken += 1
    report.note(f"A6: {len(docs)} markdown files, {broken} broken link(s)")


PROC_CALL_RE = re.compile(
    r"(?<![\w.])(?:system\s*\(|fork\s*\(|vfork\s*\(|popen\s*\()")


def check_a7_process_calls(player: str, report: Report) -> None:
    """No bare system()/fork(): MNT-01 moved every spawn onto fsutil.c."""
    for dirpath, _dirs, files in os.walk(player):
        if "/build" in dirpath or "third_party" in dirpath or "/dist" in dirpath:
            continue
        for name in files:
            if not name.endswith((".c", ".cpp")):
                continue
            full = os.path.join(dirpath, name)
            rel = os.path.relpath(full, player)
            if rel in ("shared/fsutil.c", "shared/log.c"):
                continue          # the wrappers themselves
            if rel.endswith("_test.c"):
                continue          # tests may fork/spawn their own fixtures
            for lineno, line in enumerate(read(full).splitlines(), 1):
                code = line.split("//", 1)[0]
                if code.lstrip().startswith("*"):
                    continue
                if PROC_CALL_RE.search(code):
                    report.fail(
                        "A7",
                        f"{rel}:{lineno}: bare system()/fork() - use "
                        f"proc_spawn()/proc_run()/proc_system() (fsutil.h)",
                    )


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--player-dir", default="player")
    ap.add_argument("--verbose", "-v", action="store_true")
    ap.add_argument("--only", default="",
                    help="run only the given check ids (comma separated, e.g. A14)")
    args = ap.parse_args()
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    player = os.path.join(root, args.player_dir)
    if not os.path.isdir(player):
        print(f"arch-check: no player directory at {player}", file=sys.stderr)
        return 2

    only = {x.strip().upper() for x in args.only.split(",") if x.strip()}

    def want(check: str) -> bool:
        return not only or check in only

    report = Report(args.verbose)
    core = makefile_core_sources(player)
    if want("A1") or want("A2"):
        if not core:
            report.fail("A0", "could not parse CORESRCS out of player/Makefile")
    if want("A1"):
        check_a1_core_includes(player, report, core)
    if want("A2"):
        check_a2_classification(player, report, core)
    if want("A3"):
        check_a3_core_flags(player, report)
    if want("A4"):
        check_a4_archive(player, report)
    if want("A5"):
        check_a5_scenes(player, report)
    if want("A6"):
        check_a6_doc_links(root, report)
    if want("A7"):
        check_a7_process_calls(player, report)
    if want("A8"):
        check_a8_gpu_scale(player, report)
    if want("A9"):
        check_a9_bare_extern(player, report)
    if want("A10"):
        check_a10_file_size(player, report)
    if want("A11"):
        check_a11_sdk_headers(player, report)
    if want("A12"):
        check_a12_sdk_archive(player, report)
    if want("A13"):
        check_a13_frontend_includes(player, report)
    if want("A14"):
        check_a14_shadow_symbols(player, report)
    if want("A15"):
        check_a15_protocol_doc(root, report)
    if want("A16"):
        check_a16_platform_archive(player, report)

    if args.verbose:
        for note in report.notes:
            print(f"note: {note}")
    for v in report.violations:
        print(f"VIOLATION {v}")
    if report.violations:
        print(f"arch-check: {len(report.violations)} violation(s)")
        return 1
    print(f"arch-check: OK ({len(core)} core sources)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
