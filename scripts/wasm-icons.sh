#!/bin/sh
# wasm-icons.sh - regenerate the 2x symbol faces (WEB-11).
#
# LVGL ships Montserrat up to 48 px, but the 2x UI needs 56/64/80 for the big
# icon sizes.  lv_font_conv builds symbol-only faces from the FontAwesome file
# that LVGL already vendors; the codepoints are the LV_SYMBOL_* ones our sources
# actually use.
set -eu
cd "$(dirname "$0")/.."

FA=player/third_party/lvgl/scripts/generators/built_in_font/FontAwesome5-Solid+Brands+Regular.woff
HDR=player/third_party/lvgl/include/lvgl/font/lv_symbol_def.h
OUT=player/frontends/lvgl/ui/fonts
CACHE=${NPM_CACHE:-$PWD/.tmp/npm-cache}

mkdir -p "$OUT"
CPS=$(python3 - "$HDR" <<'PY'
import re, pathlib, sys
hdr = pathlib.Path(sys.argv[1]).read_text()
names = set()
for p in pathlib.Path('player').rglob('*.c'):
    s = str(p)
    if 'third_party' in s or 'build' in s: continue
    names |= set(re.findall(r'LV_SYMBOL_[A-Z0-9_]+', p.read_text(errors='ignore')))
names.discard('LV_SYMBOL_')
cps = {}
for m in re.finditer(r'#define\s+(LV_SYMBOL_[A-Z0-9_]+)\s+"((?:\\x[0-9A-Fa-f]{2})+)"', hdr):
    b = bytes(int(x, 16) for x in re.findall(r'\\x([0-9A-Fa-f]{2})', m.group(2)))
    try: cps[m.group(1)] = ord(b.decode('utf-8'))
    except Exception: pass
used = sorted({cps[n] for n in names if n in cps})
print(','.join('0x%X' % c for c in used))
PY
)
echo "symbols: $CPS"

for SIZE in 56 64 80; do
    npm_config_cache="$CACHE" npx --yes lv_font_conv \
        --font "$FA" --range "$CPS" --size "$SIZE" --bpp 4 \
        --format lvgl --no-compress --lv-include lvgl/lvgl.h \
        -o "$OUT/symbols_$SIZE.c"
    echo "wrote $OUT/symbols_$SIZE.c"
done
