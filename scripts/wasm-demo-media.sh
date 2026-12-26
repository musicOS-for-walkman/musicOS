#!/bin/sh
# Build the built-in demo library for the wasm experience build.
#
#   scripts/wasm-demo-media.sh "/path/to/Album Dir" [more dirs...]
#
# Transcodes every lossless track of the given album directory to 128k AAC and
# copies the album cover, into player/wasm/demo-media/Music/...  The output is
# preloaded into the wasm MEMFS as /contents/Music at build time.
#
# The result is NOT committed: demo tracks are copyrighted.  Keep this script
# and the directory name (minimal demo), replace with CC0 material before any
# public release (TODO WEB-13).
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
DEST=$ROOT/player/platform/wasm/demo-media/Music
BITRATE=${BITRATE:-128k}
LIMIT=${LIMIT:-0}   # 0 = all tracks, N = first N (after OFFSET)
OFFSET=${OFFSET:-0}

[ $# -ge 1 ] || { echo "usage: $0 <album-dir> [album-dir...]" >&2; exit 2; }
command -v ffmpeg >/dev/null 2>&1 || { echo "ffmpeg not found" >&2; exit 1; }

mkdir -p "$DEST"

for dir in "$@"; do
    [ -d "$dir" ] || { echo "not a directory: $dir" >&2; exit 1; }
    # Keep the album directory name so the library groups tracks correctly.
    rel=$(basename "$(dirname "$dir")")/$(basename "$dir")
    outdir="$DEST/$rel"
    mkdir -p "$outdir"

    if [ -f "$dir/cover.jpg" ]; then
        cp "$dir/cover.jpg" "$outdir/cover.jpg"
    fi

    found=0
    seen=0
    for src in "$dir"/*.flac; do
        [ -f "$src" ] || continue
        found=1
        seen=$((seen + 1))
        if [ "$seen" -le "$OFFSET" ]; then continue; fi
        if [ "$LIMIT" -gt 0 ] && [ "$seen" -gt $((OFFSET + LIMIT)) ]; then break; fi
        base=$(basename "$src" .flac)
        out="$outdir/$base.m4a"
        [ -f "$out" ] && continue
        echo "transcode $base -> 128k AAC"
        # The .part suffix gives FFmpeg no container hint; name the muxer
        # explicitly and fail the script instead of printing a stale library.
        if ! ffmpeg -v error -nostdin -y -i "$src" \
            -map 0:a:0 -vn -map_metadata 0 -c:a aac -b:a "$BITRATE" \
            -movflags +faststart -f ipod \
            "$out.part"; then
            rm -f "$out.part"
            echo "error: transcode failed: $src" >&2
            exit 1
        fi
        mv "$out.part" "$out"
    done
    [ "$found" = 1 ] || echo "warning: no .flac in $dir" >&2
done

echo
echo "demo library:"
find "$DEST" -type f | sed "s|$ROOT/||" | sort
du -sh "$DEST"
