#!/bin/sh
# Fetch the pinned LVGL release used by the player UI.
set -eu
VER=9.6.0
SHA256=b20ee3acc1bba13c62d854f9ebd62e4c51e0b443b1e0225892e86442defa84df
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
TP="$ROOT/third_party"
DEST="$TP/lvgl"
STAMP="$DEST/.fetched"

if [ -f "$STAMP" ]; then
    echo "lvgl $VER already present at $DEST"
    exit 0
fi
mkdir -p "$TP"
TMP="$TP/lvgl-$VER.tar.gz"
echo "downloading LVGL $VER..."
curl -L --fail --retry 3 -o "$TMP" "https://github.com/lvgl/lvgl/archive/refs/tags/v$VER.tar.gz"
if command -v sha256sum >/dev/null 2>&1; then
    echo "$SHA256  $TMP" | sha256sum -c -
else
    echo "$SHA256  $TMP" | shasum -a 256 -c -
fi
rm -rf "$DEST" "$TP/lvgl-$VER"
tar xzf "$TMP" -C "$TP"
mv "$TP/lvgl-$VER" "$DEST"
rm -f "$TMP"
touch "$STAMP"
echo "lvgl $VER -> $DEST"
