#!/bin/sh
# shell-dump-check.sh - frame regression for the split frontend.
#
# `dump-regress.py` covers the in-process player; the shell renders the same
# pages from the control plane, so it needs its own baseline.  Record once with
# SHELL_DUMP_RECORD=1, then every run compares the dumped frame byte for byte.
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BASE=${SHELL_DUMP_BASE:-$ROOT/../../.frame-baseline-shell}
OUT=$(mktemp -d /tmp/musicos-shell-dump.XXXXXX)
SOCK="$OUT/core.sock"
# Isolate config/persistence: the daemon writes volume/session next to the DB,
# and a leftover value would change the status bar between runs.
mkdir -p "$OUT/data" "$OUT/config"
cp "$ROOT/build/dump-fixtures/library.db" "$OUT/data/library.db"
export HOME="$OUT" XDG_CONFIG_HOME="$OUT/config" XDG_DATA_HOME="$OUT/data"
TAP="musicos-shell-dump-$$"
cleanup() {
	if [ -n "${DPID:-}" ]; then kill "$DPID" 2>/dev/null || true; fi
	rm -rf "$OUT"
}
trap cleanup EXIT INT TERM

MUSICOS_DB_PATH="$OUT/data/library.db" \
MUSICOS_MUSIC_ROOT="$ROOT/build/dump-fixtures/Music" \
	"$ROOT/musicosd-host" --socket "$SOCK" --no-session --tap "$TAP" \
	>"$OUT/daemon.log" 2>&1 &
DPID=$!
i=0
while [ "$i" -lt 200 ]; do
	[ -S "$SOCK" ] && break
	i=$((i + 1))
	sleep 0.02
done

MUSICOS_SOCK="$SOCK" "$ROOT/musicos-shell-host" --dump "$OUT/home.raw" \
	>"$OUT/shell.log" 2>&1 || {
	cat "$OUT/shell.log"
	echo "shell-dump-check: FAILED (shell did not dump)"
	exit 1
	}

mkdir -p "$BASE"
if [ "${SHELL_DUMP_RECORD:-0}" = "1" ]; then
	cp "$OUT/home.raw" "$BASE/home.raw"
	echo "shell-dump-check: recorded $BASE/home.raw"
	exit 0
fi
if [ ! -f "$BASE/home.raw" ]; then
	echo "shell-dump-check: no baseline (run with SHELL_DUMP_RECORD=1)"
	exit 1
fi
# The status bar shows the wall clock, so a byte comparison always differs
# there; the frame counts as equal when every differing pixel sits in the
# clock box (top-right of the status bar).
python3 - "$OUT/home.raw" "$BASE/home.raw" <<'PY'
import sys
W, H = 480, 800
STATUS_H = 48          # UI_STATUS_H
CLOCK_X0 = 280         # the clock is right-aligned in the status bar
a = open(sys.argv[1], 'rb').read()
b = open(sys.argv[2], 'rb').read()
if len(a) != len(b):
    print("shell-dump-check: FAILED (size mismatch)")
    sys.exit(1)
diff = 0
bad = 0
first = None
for y in range(H):
    row = y * W * 4
    for x in range(W):
        i = row + x * 4
        if a[i:i+4] != b[i:i+4]:
            diff += 1
            if first is None:
                first = (x, y)
            if not (x >= CLOCK_X0 and y < STATUS_H):
                bad += 1
if diff == 0:
    print("shell-dump-check: OK (home frame identical)")
    sys.exit(0)
if bad == 0:
    print(f"shell-dump-check: OK (home frame identical apart from the clock, {diff} px)")
    sys.exit(0)
print(f"shell-dump-check: FAILED ({diff} px differ, {bad} outside the clock box, first at {first})")
sys.exit(1)
PY
