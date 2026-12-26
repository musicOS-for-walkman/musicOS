#!/usr/bin/env python3
"""wasm-demo-pack-media.py - pack arbitrary local music albums for WASM async remote media.

Takes a source music tree (e.g. <src>/<Artist>/<Album>/*.flac|mp3|m4a),
transcodes audio to uniform faststart AAC (.m4a), extracts/resizes album
cover.jpg, indexes everything with the real musicosd-host scanner to produce a
self-contained library.db, and emits manifest.json ready to upload to
Cloudflare R2 or any static HTTP host with CORS + CORP headers.

Adding more albums later is incremental: drop another <Artist>/<Album> folder
into --src, re-run this script, and sync --out to your R2 bucket.  No WASM or
docs rebuild is required.

Usage:
    python3 scripts/wasm-demo-pack-media.py \\
        --src /path/to/raw-albums \\
        --out /path/to/r2-bundle \\
        [--bitrate 192k] [--cover-size 512] [--jobs 4]
"""
from __future__ import annotations

import argparse
import concurrent.futures
import datetime
import json
import os
import shutil
import sqlite3
import subprocess
import sys
import tempfile
import time
from pathlib import Path

AUDIO_EXTS = {
    ".flac", ".m4a", ".mp3", ".wav", ".ogg", ".opus",
    ".aac", ".aif", ".aiff", ".alac", ".wv", ".ape",
}
COVER_NAMES = ("cover.jpg", "cover.jpeg", "cover.png", "folder.jpg", "front.jpg")
WASM_MUSIC_ROOT = "/contents/Music"


def find_audio_files(src: Path) -> list[Path]:
    files = []
    for root, dirs, names in os.walk(src):
        dirs[:] = sorted(d for d in dirs if not d.startswith("."))
        for name in sorted(names):
            if name.startswith("."):
                continue
            p = Path(root) / name
            if p.suffix.lower() in AUDIO_EXTS:
                files.append(p)
    return files


def transcode_track(src_file: Path, dst_file: Path, bitrate: str, force: bool, copy_m4a: bool) -> tuple[Path, bool]:
    dst_file.parent.mkdir(parents=True, exist_ok=True)
    if not force and dst_file.exists() and dst_file.stat().st_size > 0:
        if dst_file.stat().st_mtime >= src_file.stat().st_mtime:
            return dst_file, False
    if copy_m4a and src_file.suffix.lower() == ".m4a":
        shutil.copy2(src_file, dst_file)
        return dst_file, True
    tmp = dst_file.with_suffix(".tmp.m4a")
    cmd = [
        "ffmpeg", "-v", "error", "-nostdin", "-y",
        "-i", str(src_file),
        "-map", "0:a:0",
        "-vn",
        "-c:a", "aac",
        "-b:a", bitrate,
        "-movflags", "+faststart",
        "-map_metadata", "0",
        "-f", "ipod",
        str(tmp),
    ]
    subprocess.run(cmd, check=True)
    os.replace(tmp, dst_file)
    return dst_file, True


def prepare_cover(src_dir: Path, dst_dir: Path, first_audio: Path, max_side: int) -> Path | None:
    dst_cover = dst_dir / "cover.jpg"
    src_cover = None
    for cand in COVER_NAMES:
        for entry in src_dir.iterdir():
            if entry.is_file() and entry.name.lower() == cand:
                src_cover = entry
                break
        if src_cover:
            break

    scale = f"scale='min({max_side},iw)':'min({max_side},ih)':force_original_aspect_ratio=decrease"
    if src_cover:
        cmd = [
            "ffmpeg", "-v", "error", "-nostdin", "-y",
            "-i", str(src_cover),
            "-vf", scale,
            "-frames:v", "1", "-q:v", "3",
            str(dst_cover),
        ]
        if subprocess.run(cmd).returncode == 0 and dst_cover.exists() and dst_cover.stat().st_size > 0:
            return dst_cover

    # Fallback: try extracting embedded cover art from the first track.
    cmd = [
        "ffmpeg", "-v", "error", "-nostdin", "-y",
        "-i", str(first_audio),
        "-map", "0:v:0",
        "-vf", scale,
        "-frames:v", "1", "-q:v", "3",
        str(dst_cover),
    ]
    if subprocess.run(cmd, stderr=subprocess.DEVNULL).returncode == 0 and dst_cover.exists() and dst_cover.stat().st_size > 0:
        return dst_cover
    if dst_cover.exists():
        dst_cover.unlink()
    return None


def wait_socket(sock: Path, timeout_s: float = 10.0) -> None:
    import socket as pysock
    deadline = time.monotonic() + timeout_s
    while time.monotonic() < deadline:
        if sock.exists():
            s = pysock.socket(pysock.AF_UNIX, pysock.SOCK_STREAM)
            try:
                s.connect(str(sock))
                s.close()
                return
            except OSError:
                s.close()
        time.sleep(0.05)
    raise RuntimeError(f"musicosd-host did not listen on {sock}")


def run_host_scan(repo_root: Path, media_out: Path, db_out: Path) -> None:
    player_dir = repo_root / "player"
    daemon_bin = player_dir / "musicosd-host"
    ctl_bin = player_dir / "musicos-ctl"
    if not (daemon_bin.exists() and ctl_bin.exists()):
        print("[pack] building musicosd-host and musicos-ctl...", flush=True)
        subprocess.run(["make", "-C", str(player_dir), "daemon-host", "ctl"], check=True)

    with tempfile.TemporaryDirectory(prefix="musicos-pack-") as td:
        td_path = Path(td)
        sock = td_path / "core.sock"
        db_tmp = td_path / "library.db"
        sd_empty = td_path / "empty-sd"
        sd_empty.mkdir()

        env = dict(os.environ)
        env["HOME"] = str(td_path)
        env["XDG_CONFIG_HOME"] = str(td_path / "config")
        env["XDG_DATA_HOME"] = str(td_path / "data")
        env["MUSICOS_MUSIC_ROOT"] = str(media_out.resolve())
        env["MUSICOS_MUSIC_SD_ROOT"] = str(sd_empty)
        env["MUSICOS_DB_PATH"] = str(db_tmp)
        env["MUSICOS_SOCK"] = str(sock)
        env["MUSICOS_FRONTEND_TARGET"] = str(td_path / "frontend.target")

        tap = f"/musicos-pack-tap-{os.getpid()}"
        proc = subprocess.Popen(
            [str(daemon_bin), "--socket", str(sock), "--no-session", "--tap", tap],
            env=env,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.PIPE,
            text=True,
        )
        try:
            wait_socket(sock)
            ctl = [str(ctl_bin), "--socket", str(sock)]
            subprocess.run(ctl + ["library.scan"], check=True, stdout=subprocess.DEVNULL)

            # Wait for scan to complete and snapshot to reload.
            deadline = time.monotonic() + 120.0
            while time.monotonic() < deadline:
                out = subprocess.check_output(ctl + ["state.snapshot"], text=True)
                snap = json.loads(out)
                lib = snap.get("library", {})
                if not lib.get("scanning") and lib.get("tracks", 0) > 0:
                    print(f"[pack] indexed {lib['tracks']} tracks via musicosd-host", flush=True)
                    break
                time.sleep(0.15)
            else:
                raise RuntimeError("timed out waiting for musicosd-host library scan")
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()

        rewrite_db_paths(db_tmp, media_out.resolve(), db_out)


def rewrite_db_paths(db_tmp: Path, host_root: Path, db_out: Path) -> None:
    prefix = str(host_root).rstrip("/")
    con = sqlite3.connect(str(db_tmp))
    try:
        cur = con.cursor()
        cur.execute("PRAGMA wal_checkpoint(TRUNCATE)")
        cur.execute("PRAGMA foreign_keys=OFF")

        # Keep only the internal root and remap its path to /contents/Music.
        cur.execute("DELETE FROM roots WHERE kind != 'internal'")
        cur.execute("UPDATE roots SET path = ?, present = 1 WHERE kind = 'internal'", (WASM_MUSIC_ROOT,))

        def remap(val: str | None) -> str | None:
            if not val:
                return val
            if val == prefix:
                return WASM_MUSIC_ROOT
            if val.startswith(prefix + "/"):
                return WASM_MUSIC_ROOT + val[len(prefix):]
            return val

        rows = cur.execute("SELECT id, path, cover_path FROM tracks").fetchall()
        for tid, tpath, cpath in rows:
            cur.execute(
                "UPDATE tracks SET path = ?, cover_path = ? WHERE id = ?",
                (remap(tpath), remap(cpath), tid),
            )
        prows = cur.execute("SELECT id, path FROM playlists").fetchall()
        for pid, ppath in prows:
            cur.execute("UPDATE playlists SET path = ? WHERE id = ?", (remap(ppath), pid))

        con.commit()
        cur.execute("PRAGMA journal_mode=DELETE")
        cur.execute("VACUUM")
        con.commit()
    finally:
        con.close()

    shutil.copyfile(db_tmp, db_out)


def build_manifest(media_out: Path, db_out: Path) -> dict:
    con = sqlite3.connect(str(db_out))
    try:
        rows = con.execute(
            "SELECT path, cover_path FROM tracks ORDER BY album, disc_no, track_no, path"
        ).fetchall()
    finally:
        con.close()

    prefix = WASM_MUSIC_ROOT + "/"
    tracks = []
    seen_covers = set()
    covers = []

    for tpath, cpath in rows:
        if not tpath.startswith(prefix):
            continue
        rel = tpath[len(prefix):]
        disk = media_out / rel
        if not disk.exists():
            raise RuntimeError(f"indexed track missing on disk: {disk}")
        tracks.append({
            "path": tpath,
            "url": rel,
            "size": disk.stat().st_size,
        })
        if cpath and cpath.startswith(prefix) and cpath not in seen_covers:
            crel = cpath[len(prefix):]
            cdisk = media_out / crel
            if cdisk.exists():
                seen_covers.add(cpath)
                covers.append({
                    "path": cpath,
                    "url": crel,
                    "size": cdisk.stat().st_size,
                })

    return {
        "version": 1,
        "generated_at": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "db": "library.db",
        "covers": covers,
        "tracks": tracks,
    }


def main() -> int:
    ap = argparse.ArgumentParser(description="Pack local albums into a WASM async remote media bundle.")
    ap.add_argument("--src", required=True, help="Source directory containing album folders")
    ap.add_argument("--out", required=True, help="Output directory (ready to upload to R2 / static host)")
    ap.add_argument("--bitrate", default="192k", help="AAC target bitrate (default: 192k)")
    ap.add_argument("--cover-size", type=int, default=512, help="Max cover.jpg dimension in px (default: 512)")
    ap.add_argument("--jobs", type=int, default=max(1, min(8, os.cpu_count() or 4)), help="Parallel ffmpeg jobs")
    ap.add_argument("--force", action="store_true", help="Re-transcode existing output files")
    ap.add_argument("--copy-m4a", action="store_true", help="Copy existing .m4a inputs without re-encoding")
    args = ap.parse_args()

    if shutil.which("ffmpeg") is None:
        print("error: ffmpeg not found in PATH", file=sys.stderr)
        return 1

    src = Path(args.src).resolve()
    out = Path(args.out).resolve()
    repo_root = Path(__file__).resolve().parent.parent

    if not src.is_dir():
        print(f"error: source directory not found: {src}", file=sys.stderr)
        return 1

    audio_files = find_audio_files(src)
    if not audio_files:
        print(f"error: no audio files found under {src}", file=sys.stderr)
        return 1

    out.mkdir(parents=True, exist_ok=True)
    print(f"[pack] found {len(audio_files)} track(s) in {src}; transcoding at {args.bitrate} ({args.jobs} jobs)...", flush=True)

    tasks = []
    album_dirs: dict[Path, tuple[Path, Path]] = {}
    for f in audio_files:
        rel = f.relative_to(src)
        dst = (out / rel).with_suffix(".m4a")
        tasks.append((f, dst))
        if f.parent not in album_dirs:
            album_dirs[f.parent] = (dst.parent, f)

    converted = 0
    skipped = 0
    with concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs) as pool:
        futs = [pool.submit(transcode_track, s, d, args.bitrate, args.force, args.copy_m4a) for s, d in tasks]
        for fut in concurrent.futures.as_completed(futs):
            _, did = fut.result()
            if did:
                converted += 1
            else:
                skipped += 1
    print(f"[pack] audio ready: {converted} transcoded, {skipped} reused", flush=True)

    cover_count = 0
    for sdir, (ddir, first_audio) in sorted(album_dirs.items()):
        if prepare_cover(sdir, ddir, first_audio, args.cover_size):
            cover_count += 1
    print(f"[pack] prepared {cover_count} album cover(s)", flush=True)

    db_out = out / "library.db"
    run_host_scan(repo_root, out, db_out)

    manifest = build_manifest(out, db_out)
    manifest_out = out / "manifest.json"
    manifest_out.write_text(json.dumps(manifest, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")

    total_bytes = sum(t["size"] for t in manifest["tracks"])
    print(
        f"[pack] DONE -> {out}\n"
        f"       tracks:   {len(manifest['tracks'])} ({total_bytes / 1048576:.1f} MiB)\n"
        f"       covers:   {len(manifest['covers'])}\n"
        f"       database: {db_out.stat().st_size / 1024:.1f} KiB\n"
        f"       manifest: {manifest_out.stat().st_size / 1024:.1f} KiB",
        flush=True,
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
