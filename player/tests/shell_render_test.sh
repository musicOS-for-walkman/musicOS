#!/bin/sh
# shell_render_test.sh - two-process render smoke: daemon + musicos-shell.
#
# Runs the real binaries and checks the shell renders frames, then that it
# reflects a playback command issued through the control plane.  Skips when the
# host has no display (SDL video init fails), so it is safe in a headless CI.
set -u
BIN=${SHELL_BIN:-./musicos-shell-host}
DAEMON=./musicosd-host
CTL=./musicos-ctl
DB=build/dump-fixtures/library.db
MUSIC=build/dump-fixtures/Music

[ -x "$BIN" ] || { echo "shell_render_test: SKIP (no $BIN)"; exit 0; }
[ -x "$DAEMON" ] || { echo "shell_render_test: SKIP (no $DAEMON)"; exit 0; }

dir=$(mktemp -d /tmp/musicos-shell-render-XXXXXX) || exit 1
sock="$dir/core.sock"
cleanup() {
	[ -n "${dpid:-}" ] && kill "$dpid" 2>/dev/null
	rm -rf "$dir"
}
trap cleanup EXIT INT TERM

MUSICOS_DB_PATH=$DB MUSICOS_MUSIC_ROOT=$MUSIC "$DAEMON" --socket "$sock" \
	--no-session --tap /musicos-render-tap >"$dir/daemon.log" 2>&1 &
dpid=$!
i=0
while [ $i -lt 100 ]; do
	[ -S "$sock" ] && break
	i=$((i + 1)); sleep 0.05
done
[ -S "$sock" ] || { echo "shell_render_test: FAIL daemon socket"; exit 1; }

out=$(MUSICOS_SOCK=$sock timeout 60 "$BIN" --frames 30 2>&1)
rc=$?
echo "$out" | grep -qE "rendered 30 frame\(s\)" || {
	if echo "$out" | grep -q "present_init failed"; then
		echo "shell_render_test: SKIP (no display)"
		exit 0
	fi
	echo "shell_render_test: FAIL render ($rc)"; echo "$out" | tail -3; exit 1
}

MUSICOS_SOCK=$sock "$CTL" playback.toggle >/dev/null 2>&1 || {
	echo "shell_render_test: FAIL playback.toggle"; exit 1; }
out=$(MUSICOS_SOCK=$sock timeout 60 "$BIN" --frames 20 2>&1)
# "rendered 20 frame(s), song=0" is true even when the toggle never reached
# the mirror; only the playing flag proves the event was applied (P2-16).
echo "$out" | grep -q "playing=1" || {
	echo "shell_render_test: FAIL playback state not reflected"; echo "$out" | tail -2; exit 1; }

echo "shell_render_test: OK (render + playback reflected)"
