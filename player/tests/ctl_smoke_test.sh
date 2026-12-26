#!/bin/sh
# ctl_smoke_test.sh - musicos-ctl contract after ADR-0100 Phase 2a.
#
# The CLI moved onto libmusicos_frontend.a, but scripts in the tree and on the
# device still rely on the raw contract:
#
#   musicos-ctl [-s SOCK] METHOD [PARAMS_JSON]
#   musicos-ctl [-s SOCK] --events MS
#
# This checks that contract plus the two SDK-backed observers (--status reads
# the committed MfView, --watch prints the typed MfEvent stream).
set -u
DAEMON=${DAEMON:-./musicosd-host}
CTL=${CTL:-./musicos-ctl}
DB=${DB:-build/dump-fixtures/library.db}
MUSIC=${MUSIC:-build/dump-fixtures/Music}
[ -x "$DAEMON" ] && [ -x "$CTL" ] || { echo "ctl: SKIP (binaries missing)"; exit 0; }

dir=$(mktemp -d /tmp/musicos-ctl-XXXXXX) || exit 1
sock="$dir/core.sock"
cleanup() { [ -n "${dpid:-}" ] && kill "$dpid" 2>/dev/null; rm -rf "$dir"; }
trap cleanup EXIT INT TERM

MUSICOS_DB_PATH=$DB MUSICOS_MUSIC_ROOT=$MUSIC "$DAEMON" --socket "$sock" \
	--no-session --tap "$dir/tap" >"$dir/daemon.log" 2>&1 &
dpid=$!
i=0
while [ ! -S "$sock" ] && [ $i -lt 100 ]; do i=$((i+1)); sleep 0.05; done
[ -S "$sock" ] || { echo "ctl: FAIL daemon socket"; exit 1; }

fail() { echo "ctl: FAIL $*"; cat "$dir"/*.out "$dir"/*.err 2>/dev/null; exit 1; }

# 1. Raw request contract: the result object on stdout, exit 0.  -s must win
#    over a bogus $MUSICOS_SOCK, like the pre-SDK CLI.
MUSICOS_SOCK=/nonexistent/musicos.sock timeout 10 "$CTL" -s "$sock" system.info \
	>"$dir/info.out" 2>"$dir/info.err" || fail "system.info rc"
grep -q '"protocol_version":2' "$dir/info.out" || fail "system.info body"
grep -q '"clients":' "$dir/info.out" || fail "system.info clients"

# 2. Raw error contract: "CODE: message" on stderr, non-zero exit.
MUSICOS_SOCK=$sock timeout 10 "$CTL" no.such.method >"$dir/bad.out" 2>"$dir/bad.err"
[ $? -ne 0 ] || fail "unknown method must fail"
grep -q 'METHOD_NOT_FOUND' "$dir/bad.err" || fail "unknown method code"

# 3. Raw event dump contract (stdout: "<event> <data>", count on stderr).
MUSICOS_SOCK=$sock timeout 10 "$CTL" --events 700 \
	>"$dir/events.out" 2>"$dir/events.err" || fail "--events rc"
grep -q 'event(s)' "$dir/events.err" || fail "--events summary"

# 4. --status: one committed MfView as a JSON document.
MUSICOS_SOCK=$sock timeout 20 "$CTL" --status >"$dir/status.out" 2>"$dir/status.err" \
	|| fail "--status rc"
head -n 1 "$dir/status.out" | grep -q '^{' || fail "--status is not JSON"
grep -q '"sync_state":"online"' "$dir/status.out" || fail "--status sync state"
grep -q '"playback":{' "$dir/status.out" || fail "--status playback"
grep -q '"library":{' "$dir/status.out" || fail "--status library"

# 5. --watch: typed events, including the volume.changed caused by another
#    client while it runs.
MUSICOS_SOCK=$sock timeout 15 "$CTL" --watch 1500 >"$dir/watch.out" 2>"$dir/watch.err" &
wpid=$!
sleep 0.4
MUSICOS_SOCK=$sock timeout 10 "$CTL" volume.set '{"value":37}' >/dev/null 2>&1 \
	|| fail "volume.set during --watch"
wait $wpid || fail "--watch rc"
grep -q 'view.committed' "$dir/watch.out" || fail "--watch view commit"
grep -q 'volume.changed .*value=37' "$dir/watch.out" || fail "--watch typed volume"

# 6. Pending operations still resolve through system.op_result.  Unmounting a
#    host "SD card" fails, which is enough to prove the terminal state is
#    reported instead of a raw {"pending":true} envelope.  While it runs, a
#    --watch observer must decode op.finished as its own event, not as
#    MF_EV_POWER_WAKE (the two used to share enum value 17).
MUSICOS_SOCK=$sock timeout 25 "$CTL" --watch 3000 >"$dir/watch2.out" 2>"$dir/watch2.err" &
wpid=$!
sleep 0.3
MUSICOS_SOCK=$sock timeout 20 "$CTL" storage.unmount >"$dir/unmount.out" 2>"$dir/unmount.err"
grep -qE 'unmount failed|IO_ERROR' "$dir/unmount.out" "$dir/unmount.err" \
	|| fail "pending op terminal state"
wait $wpid || fail "--watch (op) rc"
grep -q 'op.finished' "$dir/watch2.out" || fail "--watch op.finished event"

echo "ctl_smoke_test: OK (raw request/error/events + --status + --watch + pending op)"
