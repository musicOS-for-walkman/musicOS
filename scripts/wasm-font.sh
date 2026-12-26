#!/bin/sh
# Subset a CJK font down to the glyphs the player UI actually uses, and drop it
# where the wasm build preloads it from (wasm/assets/font.otf).
#
#   scripts/wasm-font.sh [font.otf]
#
# The device reads its font from the stock /contents partition; the wasm demo
# has to ship one.  A full Source Han Sans is ~8 MB, the UI needs ~150 KB.
# Glyphs outside this set (e.g. Chinese song titles in a user-picked library)
# render as tofu in the demo - documented in player/wasm/README.md.
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
SRC=${1:-/usr/share/fonts/adobe-source-han-sans/SourceHanSansCN-Light.otf}
OUT=$ROOT/player/platform/wasm/assets/font.otf
VENV=$ROOT/.tmp/venv/bin/pyftsubset

[ -f "$SRC" ] || { echo "font not found: $SRC" >&2; exit 1; }
if [ -x "$VENV" ]; then
    SUBSET=$VENV
elif command -v pyftsubset >/dev/null 2>&1; then
    SUBSET=pyftsubset
else
    echo "pyftsubset not found; pip install fonttools (or run: python3 -m venv .tmp/venv && .tmp/venv/bin/pip install fonttools)" >&2
    exit 1
fi

mkdir -p "$(dirname "$OUT")"
CHARS=$(mktemp)
trap 'rm -f "$CHARS"' EXIT INT TERM

python3 - "$ROOT/player" "$CHARS" <<'PY'
import os, sys
root, out = sys.argv[1], sys.argv[2]
chars = set()
for dirpath, dirnames, filenames in os.walk(root):
    dirnames[:] = [d for d in dirnames
                   if d not in ('third_party', 'build', 'build-host', 'build-wasm',
                                'dist', 'wasm', '.tmp')]
    for name in filenames:
        if not name.endswith(('.c', '.h', '.cpp')):
            continue
        path = os.path.join(dirpath, name)
        try:
            text = open(path, encoding='utf-8', errors='ignore').read()
        except OSError:
            continue
        chars.update(text)
# ASCII, common CJK punctuation, arrows/geometric shapes used by the UI, and the
# Latin-1 supplement for accented artist names.
chars.update(chr(c) for c in range(0x20, 0x7F))
chars.update('\u2010\u2011\u2012\u2013\u2014\u2015\u2018\u2019\u201a\u201c\u201d'
             '\u2026\u2030\u2039\u203a\u203b\u2044\u2074\u20ac\u2116\u2122'
             '\u2190\u2191\u2192\u2193\u2194\u2195\u21a9\u21aa\u21ba\u21bb'
             '\u25b2\u25b3\u25b6\u25b7\u25bc\u25bd\u25c0\u25c1\u25c6\u25c7'
             '\u25cb\u25cf\u25a0\u25a1\u25aa\u25ab\u2605\u2606\u266a\u266b'
             '\u00a9\u00ae\u00b0\u00b1\u00b7\u00d7\u00f7')
chars = {c for c in chars if ord(c) >= 0x20 and c not in '\n\r\t'}
open(out, 'w', encoding='utf-8').write(''.join(sorted(chars)))
print(f"glyph candidates: {len(chars)}")
PY

UNICODES=$(python3 - "$CHARS" <<'PY'
import sys
chars = open(sys.argv[1], encoding='utf-8').read()
print(','.join('U+%04X' % ord(c) for c in chars))
PY
)

"$SUBSET" "$SRC" --output-file="$OUT" --unicodes="$UNICODES" \
    --layout-features='' --no-hinting --desubroutinize --drop-tables+=DSIG

ls -lh "$OUT"
echo "font -> $OUT"
