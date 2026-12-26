#!/bin/sh
# Fetch the wasm demo's device frame (a real NW-ZX300A front photo).
#
#   scripts/wasm-frame.sh
#
# The photo is used untouched: the canvas is opaque and sits exactly on the
# display rectangle, so the stock UI under it never shows.  shell.html owns the
# rectangle (SX/SY/SW/SH below).
#
# The photo is a third-party product image kept out of the repository
# (player/wasm/assets/ is gitignored) and only used for local/demo builds.
# Replace it with a photo of your own device before publishing.
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
OUT=$ROOT/player/platform/wasm/assets/frame-zx300.jpg
SRC=${1:-$ROOT/.tools/zx300-front.jpg}
URL=${FRAME_URL:-https://m.media-amazon.com/images/I/61k0qOn+whL._AC_SL1500_.jpg}

# Display rectangle inside the photo (x, y, w, h).  Derived from the stock UI's
# status bar and control row; shell.html must use the same numbers.
SX=63; SY=95; SW=313; SH=522

mkdir -p "$(dirname "$OUT")" "$(dirname "$SRC")"

if [ ! -f "$SRC" ]; then
    echo "downloading $URL"
    curl -L --fail --retry 3 -A "Mozilla/5.0" -o "$SRC" "$URL"
fi
# The fitting tool (player/platform/wasm/frame-fit.html) needs the untouched photo.
cp "$SRC" "$ROOT/player/platform/wasm/assets/frame-original.jpg"

cp "$SRC" "$OUT"
echo "frame: $OUT (from $SRC), screen rect = ${SX},${SY} ${SW}x${SH}"
