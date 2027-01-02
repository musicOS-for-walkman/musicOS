#!/usr/bin/env python3
"""Frame-level regression harness for the desktop host build.

Every player refactor step (docs/TODO.md REF group) must be a pure move, so
the acceptance test is: render the same set of states before and after and
compare the frames byte for byte.  The only tolerated difference is the
status-bar clock, which shows the wall time.

Usage:

    make host
    python3 scripts/dump-regress.py record docs/../.frame-baseline
    # ... edit code, rebuild ...
    python3 scripts/dump-regress.py check  docs/../.frame-baseline

`record` also writes a manifest (state -> sha256) so the baseline directory is
self-describing.  Intermediate frames go to a temporary directory and the raw
480x800 BGRA frames are ~1.5 MB each, so a baseline of all states is ~75 MB:
keep it outside the repository.

The library-backed states (playlist, library pages, m3u, file browser) only
show content when the player can load a library.  Point MUSICOS_DB_PATH at a
database with tracks, or run with --fixtures to have this script build one
from ffmpeg sine tones (skipped silently when ffmpeg is unavailable).

--shell (ADR-0100 Phase 3/4) renders the same matrix through the split
frontend: every frame is produced by `musicos-shell-host` against a fresh
`musicosd-host` fixture (full software + 7 GPU states).  The default host
harness `musicos-player-host` now uses the same shared full-UI shell with an
in-process daemon (`DaemonOptions.inproc` + real `RpcServer`).  `--shell`
needs `musicosd-host` and `musicos-ctl` next to the shell, and `--fixtures` or
MUSICOS_DB_PATH for the list pages.
"""

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time

W, H = 480, 800   # overridden by --width / --height
# The status-bar clock is pinned through MUSICOS_CLOCK_OVERRIDE=12:00 by
# env_for()/shell_setup(), so only its own text box is masked; the volume
# readout, Bluetooth glyph and battery cluster are compared again.  The clock
# label sits between the volume button and the Bluetooth box (x ~ 300..345).
CLOCK = (298, 10, 348, 40)
# The host sim battery drains with wall-clock time; its glyph and percentage
# label sit at the far right of the cluster (x ~ 384..446).  Only that box is
# ignored; it no longer hides the clock or the volume readout.
BATTERY = (384, 4, 446, 42)
# Regions that are animated by design and therefore cannot be byte-stable.
# `usbdac*` draws the sim's level meter / scope: the demo waveform amplitude
# and phase follow CLOCK_MONOTONIC (usbdac/sim.c), so two consecutive dumps of
# the same state differ there.  Everything outside these boxes is still
# compared byte for byte.
ANIMATED = {
    "usbdac": [(30, 388, 420, 456)],
    "usbdac-exit": [(30, 388, 420, 456)],
}

STATES = [
    "default", "compact", "expanded", "mini", "playlist", "scanning",
    "power-dialog", "volume", "trackinfo", "lockscreen",
    "sync-copy", "sync-plain", "sync-quiet", "sync-scan", "sync-done",
    "sync-stopped",
    "settings", "settings-about", "settings-device-info", "settings-storage",
    "settings-stats",
    "settings-region", "settings-display", "settings-power", "settings-dim",
    "settings-off", "settings-shutdown",
    "settings-usb", "settings-bluetooth",
    "settings-rebuild",
    "settings-bluetooth-off", "settings-bluetooth-ready",
    "settings-bluetooth-scanning", "settings-bluetooth-pairing",
    "settings-bluetooth-connected", "settings-bluetooth-details",
    "settings-bluetooth-error",
    "m3u", "library", "library-tracks", "library-albums", "library-artists",
    "library-album-artists",
    "about-album", "about-artist", "about-album-text", "about-artist-text",
    "files", "files-internal", "files-sd",
    "usbdac", "usbdac-off", "usbdac-connecting", "usbdac-ready",
    "usbdac-disconnected", "usbdac-error", "usbdac-details", "usbdac-exit",
    # btsink-streaming / btsink-exit are not byte-stable: their demo input
    # waveform is time-animated.  Inspect screenshots/host-btsink-*.png.
    "btsink", "btsink-idle", "btsink-connecting",
    "btsink-details", "btsink-disconnected", "btsink-error",
    # visualizer demo frames are fixed (no wall-clock animation)
    "visualizer", "visualizer-chooser", "visualizer-scope",
    "visualizer-fft", "visualizer-tape",
    "visualizer-scope-keys", "visualizer-fft-keys", "visualizer-tape-keys",
    "visualizer-scope-paused", "visualizer-fft-paused",
    # EQ page: deterministic demo state for both views, the open band,
    # exact-value keypad and named per-headphone profile sheet.
    "eq", "eq-applied", "eq-pro", "eq-pro-detail", "eq-pro-preamp", "eq-pro-shape",
    "eq-pro-numpad", "eq-pro-preamp-numpad",
    "signal-path",
    "eq-profiles", "eq-profiles-empty", "eq-profile-name", "eq-profile-delete",
    # Every shared element in every state (app/debug_elements.c).
    "elements-controls", "elements-rows", "elements-cards", "elements-sheet",
    "elements-dialog", "elements-state", "elements-steps",
    "elements-sound", "elements-rings",
]

# The states that have a real GLES2 scene (--dump-gpu).  They are a subset of
# STATES because only the hardware-accelerated pages are composited on the GPU;
# the modal/sheet states are deliberately left on the software path (UI-95).
GPU_STATES = ["compact", "expanded", "mini", "playlist", "library-tracks",
              "settings", "visualizer-fft", "visualizer-fft-keys",
              "visualizer-scope", "visualizer-tape", "visualizer-tape-keys"]

PLAYER_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HOST_BIN = os.path.join(PLAYER_DIR, "musicos-player-host")
SHELL_BIN = os.path.join(PLAYER_DIR, "musicos-shell-host")
DAEMON_BIN = os.path.join(PLAYER_DIR, "musicosd-host")
CTL_BIN = os.path.join(PLAYER_DIR, "musicos-ctl")
# Same 200/1000 GiB the in-process --dump pins; the split shell gets these
# numbers from the daemon, so both processes read the override from the env.
USAGE_OVERRIDE = "214748364800:1073741824000"
# Set by main() when --shell is active; render_one() starts a pristine daemon
# for every frame from it.
SHELL_CTX = None

ALBUM_NFO = """<?xml version="1.0" encoding="utf-8"?>
<album><review>A winter crossing set to tape: harbour recordings, slow piano \
and a ship\u2019s engine that keeps the time.

The player rode the same night boat eleven times with one microphone and a \
borrowed upright in the saloon. The nine pieces follow one trip, from the quay \
lights to the fog signal at dawn.</review>
<releasedate>2019-11-08</releasedate><genre>Ambient</genre>
<genre>Modern classical</genre><studio>Low Tide Records</studio></album>
"""
ARTIST_NFO = """<?xml version="1.0" encoding="utf-8"?>
<artist><biography>Pianist and field recordist, active since 2011. Each record \
starts with a place: a ferry, a lighthouse, a tidal flat. Whatever piano is \
there gets played.

""" + "\n\n".join(["The boats came and went, the tape kept running and the rain "
                   "on the roof stayed in the recording."] * 12) + """</biography>
</artist>
"""


def make_fixtures(root):
    """Build a small tagged FLAC library so list pages render real rows."""
    music = os.path.join(root, "Music")
    sd_artist = os.path.join(music, "SD", "SD Artist")
    sd_album = os.path.join(sd_artist, "SD Album")
    os.makedirs(sd_album, exist_ok=True)
    db = os.path.join(root, "library.db")
    if shutil.which("ffmpeg") is None:
        print("note: ffmpeg not found, library states will render empty", file=sys.stderr)
        return music, db
    for i in range(1, 4):
        for j in range(1, 4):
            n = (i - 1) * 3 + j
            out = os.path.join(music, "t%02d.flac" % n)
            if os.path.exists(out):
                continue
            subprocess.run([
                "ffmpeg", "-v", "error", "-y", "-f", "lavfi",
                "-i", "sine=frequency=%d:duration=2" % (200 + j * 100),
                "-metadata", "title=Track %02d" % n,
                "-metadata", "artist=Artist %d" % i,
                "-metadata", "album=Album %d" % i,
                "-metadata", "track=%d" % j,
                out,
            ], check=True)
    for i in (1, 2):
        out = os.path.join(sd_album, "sd%d.flac" % i)
        if os.path.exists(out):
            continue
        subprocess.run([
            "ffmpeg", "-v", "error", "-y", "-f", "lavfi",
            "-i", "sine=frequency=%d:duration=2" % (700 + i * 100),
            "-metadata", "title=SD Track %d" % i,
            "-metadata", "artist=SD Artist",
            "-metadata", "album=SD Album",
            out,
        ], check=True)
    with open(os.path.join(sd_album, "album.nfo"), "w", encoding="utf-8") as f:
        f.write(ALBUM_NFO)
    with open(os.path.join(sd_artist, "artist.nfo"), "w", encoding="utf-8") as f:
        f.write(ARTIST_NFO)
    return music, db


def scan_fixtures(env):
    """Populate the fixture database through a short-lived daemon.

    `musicos-player-host` is the shared full-UI shell now, not the removed
    legacy single-process player; it has no `--library-scan` CLI.  The daemon
    owns the library, so scan through `musicosd-host` + `musicos-ctl` instead.
    Called before `SHELL_CTX` is set, hence the explicit env/context here.
    """
    if not (os.path.exists(DAEMON_BIN) and os.path.exists(CTL_BIN)):
        print("warning: fixture library scan needs musicosd-host and "
              "musicos-ctl (run 'make daemon-host ctl')", file=sys.stderr)
        return
    with tempfile.TemporaryDirectory(prefix="musicos-scan-") as td:
        ctx = {
            "sock": os.path.join(td, "core.sock"),
            "tap": "musicos-scan-%d" % os.getpid(),
            "run_dir": td,
            "env": env,
        }
        p = shell_daemon_start(ctx)
        if not p:
            print("warning: fixture library scan daemon did not start",
                  file=sys.stderr)
            return
        try:
            ctl_call(ctx["sock"], "library.scan", env=env)
            if not _wait_for(lambda: _scan_done(ctx), 300.0, 0.2):
                print("warning: fixture library scan did not finish",
                      file=sys.stderr)
        finally:
            shell_daemon_stop(p)


def env_for(fixtures):
    env = dict(os.environ)
    env["MUSICOS_USAGE_OVERRIDE"] = USAGE_OVERRIDE
    env["MUSICOS_CLOCK_OVERRIDE"] = "12:00"
    env.setdefault("MUSICOS_LANG", "zh_CN")
    if fixtures:
        music, db = fixtures
        env["MUSICOS_MUSIC_ROOT"] = music
        env["MUSICOS_DB_PATH"] = db
        env["XDG_DATA_HOME"] = os.path.join(os.path.dirname(music), "xdg")
        os.makedirs(env["XDG_DATA_HOME"], exist_ok=True)
    return env


# ---- split-shell fixture (ADR-0100 Phase 3 prerequisite) ------------------

def _wait_for(pred, timeout, interval=0.02):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if pred():
            return True
        time.sleep(interval)
    return False


def shell_daemon_start(ctx):
    """Start a pristine musicosd on the fixture; returns the Popen handle."""
    sock = ctx["sock"]
    if os.path.exists(sock):
        os.unlink(sock)
    p = subprocess.Popen(
        [DAEMON_BIN, "--socket", sock, "--no-session", "--no-audio",
         "--tap", ctx["tap"]],
        env=ctx["env"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if not _wait_for(lambda: os.path.exists(sock), 5.0):
        p.kill()
        p.wait()
        return None
    return p


def shell_daemon_stop(p):
    if p is None:
        return
    p.terminate()
    try:
        p.wait(timeout=5)
    except subprocess.TimeoutExpired:
        p.kill()
        p.wait()


def ctl_call(sock, method, params=None, env=None):
    """One raw control-plane call through the pure-SDK musicos-ctl."""
    cmd = [CTL_BIN, "-s", sock, method]
    if params:
        cmd.append(params)
    if env is None:
        env = SHELL_CTX["env"]
    r = subprocess.run(cmd, env=env, capture_output=True,
                       text=True, timeout=30)
    return r


def scan_shell_fixture(ctx):
    """Populate the fixture DB through the daemon (library.scan), not the
    in-process host shell: the split target owns its own library."""
    p = shell_daemon_start(ctx)
    if not p:
        sys.exit("fixture daemon did not start; refusing to render/record")
    try:
        ctl_call(ctx["sock"], "library.scan")
        if not _wait_for(lambda: _scan_done(ctx), 300.0, 0.2):
            sys.exit("fixture library scan did not finish; refusing to "
                     "render/record")
    finally:
        shell_daemon_stop(p)


def _scan_done(ctx):
    r = ctl_call(ctx["sock"], "library.scan_status", env=ctx["env"])
    try:
        st = json.loads(r.stdout.strip().splitlines()[-1])
    except (ValueError, IndexError):
        return False
    return not st.get("scanning", 1)


def shell_setup(fixtures, run_dir):
    """Isolate config + socket in `run_dir` and hand the daemon/shell its env."""
    if fixtures:
        music, _seed = fixtures
        # A fresh database per run: the shared fixture DB accumulates rows when
        # it is scanned from a different cwd (absolute vs relative paths), so
        # seeding from it would make the library count drift between runs.
        db = os.path.join(run_dir, "library.db")
    else:
        music = os.environ.get("MUSICOS_MUSIC_ROOT", "")
        db = os.environ.get("MUSICOS_DB_PATH",
                            os.path.join(run_dir, "library.db"))
    ctx = {
        "sock": os.path.join(run_dir, "core.sock"),
        "tap": "musicos-dump-%d" % os.getpid(),
        "run_dir": run_dir,
        "env": None,
    }
    env = dict(os.environ)
    env["MUSICOS_USAGE_OVERRIDE"] = USAGE_OVERRIDE
    env["MUSICOS_CLOCK_OVERRIDE"] = "12:00"
    env.setdefault("MUSICOS_LANG", "zh_CN")
    env["MUSICOS_DB_PATH"] = db
    env["MUSICOS_MUSIC_ROOT"] = music
    # Nothing may leak in from the developer's real config: the daemon writes
    # volume/session/display.conf next to the DB, and the DB is in run_dir.
    env["HOME"] = run_dir
    env["XDG_CONFIG_HOME"] = os.path.join(run_dir, "config")
    env["XDG_DATA_HOME"] = os.path.join(run_dir, "data")
    for key in ("XDG_CONFIG_HOME", "XDG_DATA_HOME"):
        os.makedirs(env[key], exist_ok=True)
    ctx["env"] = env
    return ctx


def shell_available(shell_bin=None):
    return all(os.path.exists(p)
               for p in (shell_bin or SHELL_BIN, DAEMON_BIN, CTL_BIN))


def state_list(gpu):
    return GPU_STATES if gpu else STATES


def frame_name(state, gpu):
    """GPU frames get their own prefix so a shared baseline directory cannot
    confuse a software frame with a GLES2 one."""
    return ("gpu-" if gpu else "") + state + ".raw"


def render_one(binpath, path, state, env, gpu=False):
    shell = SHELL_CTX is not None
    cmd = [binpath]
    if shell:
        cmd += ["--socket", env["MUSICOS_SOCK"]]
    cmd += ["--dump-gpu" if gpu else "--dump", path]
    if state != "default":
        cmd += ["--state", state]
    # One pristine daemon per frame: the host sim battery drains with wall
    # time and every state would otherwise see a slightly different daemon
    # state.  Starting it costs tens of milliseconds.
    daemon = shell_daemon_start(SHELL_CTX) if shell else None
    if shell and daemon is None:
        return False
    try:
        r = subprocess.run(cmd, env=env, stdout=subprocess.DEVNULL,
                           stderr=subprocess.DEVNULL, timeout=180)
        return r.returncode == 0
    finally:
        if shell:
            shell_daemon_stop(daemon)


def render(outdir, env, gpu=False):
    if not os.path.exists(HOST_BIN):
        hint = "make shell" if SHELL_CTX is not None else "make host"
        sys.exit("%s missing - run '%s' first" % (HOST_BIN, hint))
    os.makedirs(outdir, exist_ok=True)
    failed = []
    for state in state_list(gpu):
        path = os.path.join(outdir, frame_name(state, gpu))
        if not render_one(HOST_BIN, path, state, env, gpu):
            failed.append(state)
    if failed:
        print("render failed: %s" % ", ".join(failed), file=sys.stderr)
        return False
    return True


def frame_diff(a, b, masks=()):
    """Return None when identical, else
    (x0, y0, x1, y1, pixel_count, outside_masks).

    `outside_masks` counts the differing pixels that are not covered by any of
    `masks` (the clock, the sim battery, per-state animated regions), which is
    the number the regression gate actually cares about: a diff made only of
    masked pixels is expected, one pixel outside is a real change.
    """
    if a == b:
        return None
    x0 = y0 = 10 ** 9
    x1 = y1 = -1
    n = 0
    outside = 0
    for y in range(H):
        row = y * W * 4
        ra = a[row:row + W * 4]
        rb = b[row:row + W * 4]
        if ra == rb:
            continue
        for x in range(W):
            o = x * 4
            if ra[o:o + 4] != rb[o:o + 4]:
                n += 1
                x0 = min(x0, x); x1 = max(x1, x)
                y0 = min(y0, y); y1 = max(y1, y)
                if not any(bx0 <= x <= bx1 and by0 <= y <= by1
                           for bx0, by0, bx1, by1 in masks):
                    outside += 1
    return (x0, y0, x1, y1, n, outside)


def masks_for(state):
    return (CLOCK, BATTERY) + tuple(ANIMATED.get(state, ()))


def clock_only(bb):
    return bb is None or bb[5] == 0


def _mean_abs_diff(a, b):
    """Mean |a-b| over the BGR channels, sampled every 16th pixel."""
    total = 0
    n = 0
    for i in range(0, len(a) // 4, 16):
        o = i * 4
        total += abs(a[o] - b[o]) + abs(a[o + 1] - b[o + 1]) + abs(a[o + 2] - b[o + 2])
        n += 3
    return total / n if n else 0.0


def _vertical_flip(buf):
    row = W * 4
    return b"".join(buf[(H - 1 - y) * row:(H - y) * row] for y in range(H))


def _bgr_swap(buf):
    out = bytearray(len(buf))
    out[0::4] = buf[2::4]
    out[1::4] = buf[1::4]
    out[2::4] = buf[0::4]
    out[3::4] = buf[3::4]
    return bytes(out)


def gpu_smoke(env):
    """--gpu-smoke: does --dump-gpu really produce a GLES2 frame?

    Three properties, each of which was a real failure mode:
      1. the file is exactly W*H*4 and not a single colour (a scene that never
         claimed the surface leaves a cleared buffer);
      2. it is much closer to the same state's software --dump than to that
         frame flipped or R/B swapped (catches the two classic readback bugs);
      3. it is not merely the software frame re-uploaded: the two paths render
         through different code, and a scene that silently fell back would make
         the check meaningless.
    """
    work = tempfile.mkdtemp(prefix="musicos-gpu-smoke-")
    try:
        bad = 0
        for state in GPU_STATES:
            gp = os.path.join(work, frame_name(state, True))
            sp = os.path.join(work, frame_name(state, False))
            ok_g = render_one(HOST_BIN, gp, state, env, True)
            ok_s = render_one(HOST_BIN, sp, state, env, False)
            if not ok_g or not ok_s:
                print("FAIL    %-20s render (%s/%s)" % (state, ok_g, ok_s))
                bad += 1
                continue
            g = open(gp, "rb").read()
            sw = open(sp, "rb").read()
            if len(g) != W * H * 4:
                print("FAIL    %-20s size=%d expected=%d" % (state, len(g), W * H * 4))
                bad += 1
                continue
            colours = {g[i:i + 4] for i in range(0, len(g), 4)}
            if len(colours) < 8:
                print("FAIL    %-20s only %d distinct colours" % (state, len(colours)))
                bad += 1
                continue
            d_sw = _mean_abs_diff(g, sw)
            d_flip = _mean_abs_diff(g, _vertical_flip(sw))
            d_swap = _mean_abs_diff(g, _bgr_swap(sw))
            notes = []
            if d_sw >= 20.0:
                notes.append("far from software (%.1f)" % d_sw)
            if d_sw >= d_flip * 0.5:
                notes.append("looks flipped (sw=%.1f flip=%.1f)" % (d_sw, d_flip))
            if d_sw >= d_swap:
                notes.append("looks channel-swapped (sw=%.1f swap=%.1f)"
                             % (d_sw, d_swap))
            if notes:
                print("FAIL    %-20s %s" % (state, "; ".join(notes)))
                bad += 1
            else:
                print("PASS    %-20s sw=%.2f flip=%.2f swap=%.2f"
                      % (state, d_sw, d_flip, d_swap))
        print("gpu-smoke: %s (%d/%d)" %
              ("FAIL" if bad else "OK", len(GPU_STATES) - bad, len(GPU_STATES)))
        return 1 if bad else 0
    finally:
        shutil.rmtree(work, ignore_errors=True)


def main():
    global W, H, HOST_BIN, SHELL_CTX
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("action", nargs="?", choices=["record", "check"])
    ap.add_argument("baseline", nargs="?",
                    help="directory holding the recorded frames")
    ap.add_argument("--gpu", action="store_true",
                    help="use --dump-gpu (real GLES2 scene frames) and GPU_STATES")
    ap.add_argument("--gpu-smoke", action="store_true",
                    help="render GPU_STATES through --dump-gpu and verify that "
                         "each frame is a real, non-flipped, non-swapped GLES2 "
                         "frame; no baseline directory needed")
    ap.add_argument("--shell", action="store_true",
                    help="render through the split frontend (musicos-shell-host "
                         "against a musicosd-host fixture) instead of the "
                         "in-process musicos-player-host")
    ap.add_argument("--fixtures", action="store_true",
                    help="build a throwaway FLAC library for the list pages")
    ap.add_argument("--bin", default=None,
                    help="frontend binary to render (default: musicos-player-host, "
                         "or musicos-shell-host with --shell)")
    ap.add_argument("--theme", choices=["dark", "light"], default="dark",
                    help="palette to render with --shell (default dark)")
    ap.add_argument("--width", type=int, default=480,
                    help="dump width in pixels (default 480)")
    ap.add_argument("--height", type=int, default=800,
                    help="dump height in pixels (default 800; use 854 for WM1A)")
    args = ap.parse_args()

    if args.shell:
        if not shell_available(args.bin):
            sys.exit("--shell needs musicos-shell-host, musicosd-host and "
                     "musicos-ctl next to each other - run 'make shell-ui "
                     "daemon-host ctl' first")
    elif args.bin and os.path.basename(args.bin).startswith("musicos-shell"):
        sys.exit("--shell is required to drive musicos-shell-host")

    W, H = args.width, args.height
    HOST_BIN = args.bin or (SHELL_BIN if args.shell else HOST_BIN)
    if W != 480:
        ap.error("only the 480-wide portrait panel is supported")
    if not args.gpu_smoke and (not args.action or not args.baseline):
        ap.error("record/check needs BASELINE (or use --gpu-smoke)")
    if args.gpu:
        # --dump-gpu needs the offscreen EGL surface: a real window would
        # letterbox or scale the GL viewport and the readback refuses that.
        os.environ.setdefault("SDL_VIDEODRIVER", "offscreen")

    fixtures = None
    if args.fixtures:
        # Stable path (not a temp dir): the file browser renders absolute
        # paths, so baselines are only comparable for a fixed fixture root.
        fixtures = make_fixtures(os.path.join(PLAYER_DIR, "build", "dump-fixtures"))

    run_dir = None
    if args.shell:
        # Stable path (not a temp dir): settings-stats prints the database
        # path, so a random directory would make that frame differ every run
        # for a reason that has nothing to do with the UI.
        run_dir = os.path.join(PLAYER_DIR, "build", "dump-regress-shell")
        if os.path.isdir(run_dir):
            shutil.rmtree(run_dir)
        os.makedirs(run_dir)
        SHELL_CTX = shell_setup(fixtures, run_dir)
        # The shell reads theme.conf next to the database.
        with open(os.path.join(run_dir, "theme.conf"), "w") as f:
            f.write("theme=%s\n" % args.theme)
        env = SHELL_CTX["env"]
        env["SDL_VIDEODRIVER"] = "offscreen"
        env["MUSICOS_SOCK"] = SHELL_CTX["sock"]
        if fixtures:
            scan_shell_fixture(SHELL_CTX)
    else:
        env = env_for(fixtures)
        if fixtures:
            scan_fixtures(env)

    try:
        _run(args, env)
    finally:
        if run_dir:
            shutil.rmtree(run_dir, ignore_errors=True)


def _run(args, env):
    if args.gpu_smoke:
        sys.exit(gpu_smoke(env))

    if args.action == "record":
        if os.path.isdir(args.baseline):
            shutil.rmtree(args.baseline)
        if not render(args.baseline, env, args.gpu):
            sys.exit(1)
        manifest = []
        for state in state_list(args.gpu):
            with open(os.path.join(args.baseline, frame_name(state, args.gpu)),
                      "rb") as f:
                manifest.append("%s  %s" % (frame_name(state, args.gpu),
                                            hashlib.sha256(f.read()).hexdigest()))
        with open(os.path.join(args.baseline, "MANIFEST.txt"), "w") as f:
            f.write("# %dx%d\n" % (W, H))
            if args.gpu:
                f.write("# --dump-gpu (GLES2 scene readback)\n")
            f.write("\n".join(manifest) + "\n")
        print("recorded %d %s states into %s"
              % (len(state_list(args.gpu)), "gpu" if args.gpu else "",
                 args.baseline))
        return

    work = tempfile.mkdtemp(prefix="musicos-dump-")
    try:
        if not render(work, env, args.gpu):
            sys.exit(1)
        same = clock = bad = missing = flaky = 0
        for state in state_list(args.gpu):
            base = os.path.join(args.baseline, frame_name(state, args.gpu))
            cur = os.path.join(work, frame_name(state, args.gpu))
            if not os.path.exists(base):
                print("MISSING %s" % state)
                missing += 1
                continue
            with open(base, "rb") as f:
                a = f.read()
            with open(cur, "rb") as f:
                b = f.read()
            # --dump writes the whole static framebuffer (design*2), not just
            # the active W*H area; the extra tail is unused at scale 1.
            if len(a) < W * H * 4 or len(b) < W * H * 4:
                print("SIZE    %-30s base=%d cur=%d expected>=%d"
                      % (state, len(a), len(b), W * H * 4))
                bad += 1
                continue
            masks = masks_for(state)
            bb = frame_diff(a, b, masks)
            if bb is None:
                same += 1
                continue
            if clock_only(bb):
                clock += 1
                continue
            # Some fixture pages animate (e.g. settings-bluetooth-pairing), so a
            # single render can land on a different animation phase.  Re-render
            # once: if the second frame matches the baseline it was a phase
            # artefact, not a code change.
            if render_one(HOST_BIN, cur, state, env, args.gpu):
                with open(cur, "rb") as f:
                    b2 = f.read()
                bb2 = frame_diff(a, b2, masks)
                if bb2 is None or clock_only(bb2):
                    print("FLAKY   %-30s (re-render matched)" % state)
                    flaky += 1
                    continue
                bb = bb2
            print("DIFF    %-30s bbox=%s" % (state, bb))
            bad += 1
        print("identical=%d clock-only=%d flaky=%d unexpected=%d missing=%d"
              % (same, clock, flaky, bad, missing))
        sys.exit(1 if (bad or missing) else 0)
    finally:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    main()
