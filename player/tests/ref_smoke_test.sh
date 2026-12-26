#!/bin/sh
# ref_smoke_test.sh - two-process smoke of the ADR-0100 Phase 2b reference
# frontend (musicos-ui-ref).
#
# Checks the four MVP behaviours that can be verified on the desktop:
#   1. cold-start handshake (the SDK reports 22 fixture tracks);
#   2. one full frame is painted and dumped (BGRA, panel-sized);
#   3. a playback command issued elsewhere is reflected by the committed view;
#   4. the real panel handshake is answered: power.set_screen(off/on) produces
#      power.screen_applied acked=1 from this frontend.
#
# Skips when there is no display or no fixture library, so it stays usable in a
# headless CI.  power.wake / power.suspend_resume are device-side transitions
# (they need a real mem suspend); their handlers are exercised on the device.
set -u
BIN=${REF_BIN:-./musicos-ui-ref-host}
DAEMON=${DAEMON:-./musicosd-host}
CTL=${CTL:-./musicos-ctl}
DB=${DB:-build/dump-fixtures/library.db}
MUSIC=${MUSIC:-build/dump-fixtures/Music}
FRAME_BYTES=1536000   # 480 * 800 * 4

[ -x "$BIN" ] || { echo "ref_smoke_test: SKIP (no $BIN)"; exit 0; }
[ -x "$DAEMON" ] || { echo "ref_smoke_test: SKIP (no $DAEMON)"; exit 0; }
[ -x "$CTL" ] || { echo "ref_smoke_test: SKIP (no $CTL)"; exit 0; }
[ -f "$DB" ] || { echo "ref_smoke_test: SKIP (no fixture library $DB)"; exit 0; }

dir=$(mktemp -d /tmp/musicos-ref-XXXXXX) || exit 1
sock="$dir/core.sock"
refpid=""
dpid=""
cleanup() {
	[ -n "$refpid" ] && kill "$refpid" 2>/dev/null
	[ -n "$dpid" ] && kill "$dpid" 2>/dev/null
	rm -rf "$dir"
}
trap cleanup EXIT INT TERM

MUSICOS_DB_PATH=$DB MUSICOS_MUSIC_ROOT=$MUSIC "$DAEMON" --socket "$sock" \
	--no-session --tap "$dir/tap" >"$dir/daemon.log" 2>&1 &
dpid=$!
i=0
while [ ! -S "$sock" ] && [ $i -lt 100 ]; do i=$((i+1)); sleep 0.05; done
[ -S "$sock" ] || { echo "ref_smoke_test: FAIL daemon socket"; exit 1; }

fail() { echo "ref_smoke_test: FAIL $*"; tail -5 "$dir"/*.log 2>/dev/null; exit 1; }

# 1. Cold start + frames.
out=$(MUSICOS_SOCK=$sock timeout 60 "$BIN" --frames 10 2>&1)
rc=$?
echo "$out" | grep -qE "rendered 10 frame\(s\)" || {
	if echo "$out" | grep -q "present_init failed"; then
		echo "ref_smoke_test: SKIP (no display)"
		exit 0
	fi
	echo "$out" | tail -3
	fail "cold-start render rc=$rc"
}
echo "$out" | grep -qE "connected .*[1-9][0-9]* track\(s\)" || fail "cold-start track count"

# 2. A complete, non-empty BGRA frame.
MUSICOS_SOCK=$sock timeout 60 "$BIN" --frames 1 --dump "$dir/frame.bgra" \
	>"$dir/dump.log" 2>&1 || fail "frame dump rc"
grep -q "ref: dumped" "$dir/dump.log" || fail "frame dump message"
size=$(wc -c <"$dir/frame.bgra" 2>/dev/null || echo 0)
[ "$size" = "$FRAME_BYTES" ] || fail "dump size $size != $FRAME_BYTES"
# A blank framebuffer would still be the right size; require some colour.
nonzero=$(od -An -tu4 -v "$dir/frame.bgra" | tr -s ' ' '\n' | grep -v '^$' | grep -cv '^0$')
[ "$nonzero" -gt 1000 ] || fail "frame looks blank ($nonzero non-zero words)"

# 3. Playback commanded through the control plane is visible in the view.
MUSICOS_SOCK=$sock "$CTL" playback.toggle >/dev/null 2>&1 || fail "playback.toggle"
out=$(MUSICOS_SOCK=$sock timeout 60 "$BIN" --frames 40 2>&1)
echo "$out" | grep -q "playing=1" || { echo "$out" | tail -2; fail "playback state"; }

# 4. Screen handshake: run the frontend as the primary, ask the daemon to
#    blank/unblank the panel and require the ACKed event.
MUSICOS_SOCK=$sock timeout 60 "$BIN" >"$dir/ref.log" 2>&1 &
refpid=$!
i=0
while ! grep -q "ref: connected" "$dir/ref.log" 2>/dev/null && [ $i -lt 100 ]; do
	i=$((i+1)); sleep 0.05
done
grep -q "ref: connected" "$dir/ref.log" || fail "primary attach"

MUSICOS_SOCK=$sock "$CTL" power.set_screen '{"on":0,"wait_ms":1500}' \
	>/dev/null 2>&1 || fail "power.set_screen off"
i=0
while ! grep -q "screen applied event=power.screen_off ack_id=[0-9]* acked=1" \
	"$dir/ref.log" 2>/dev/null && [ $i -lt 100 ]; do i=$((i+1)); sleep 0.05; done
grep -q "screen applied event=power.screen_off ack_id=[0-9]* acked=1" \
	"$dir/ref.log" || fail "screen_off ACK"

MUSICOS_SOCK=$sock "$CTL" power.set_screen '{"on":1,"wait_ms":1500}' \
	>/dev/null 2>&1 || fail "power.set_screen on"
i=0
while ! grep -q "screen applied event=power.screen_on ack_id=[0-9]* acked=1" \
	"$dir/ref.log" 2>/dev/null && [ $i -lt 100 ]; do i=$((i+1)); sleep 0.05; done
grep -q "screen applied event=power.screen_on ack_id=[0-9]* acked=1" \
	"$dir/ref.log" || fail "screen_on ACK"

kill "$refpid" 2>/dev/null
refpid=""

echo "ref_smoke_test: OK (cold start, frame dump, playback view, screen ACK)"
