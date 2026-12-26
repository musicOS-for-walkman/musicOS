#!/bin/sh
# e04-budget-test.sh - a slow storage helper must not stall the control plane.
set -u
DAEMON=${DAEMON:-./player/musicosd-host}
CTL=${CTL:-./player/musicos-ctl}
DB=${DB:-./player/build/dump-fixtures/library.db}
MUSIC=${MUSIC:-./player/build/dump-fixtures/Music}
[ -x "$DAEMON" ] && [ -x "$CTL" ] || { echo "e04: SKIP (binaries missing)"; exit 0; }
dir=$(mktemp -d /tmp/musicos-e04-XXXXXX) || exit 1
sock="$dir/s"
cleanup() { [ -n "${dpid:-}" ] && kill "$dpid" 2>/dev/null; rm -rf "$dir"; }
trap cleanup EXIT INT TERM

MUSICOS_DB_PATH=$DB MUSICOS_MUSIC_ROOT=$MUSIC MUSICOS_STORAGE_HELPER_DELAY_MS=400 \
	"$DAEMON" --socket "$sock" --no-session --tap /x >"$dir/d.log" 2>&1 &
dpid=$!
i=0
while [ ! -S "$sock" ] && [ $i -lt 100 ]; do i=$((i+1)); sleep 0.05; done
[ -S "$sock" ] || { echo "e04: FAIL daemon socket"; exit 1; }

# Start the slow op in the background; it will fail on the host, which is fine.
MUSICOS_SOCK=$sock "$CTL" storage.unmount >"$dir/unmount.out" 2>&1 &
slow=$!
sleep 0.15

ms() { date +%s%N; }
t0=$(ms)
MUSICOS_SOCK=$sock timeout 3 "$CTL" system.info >"$dir/info.out" 2>&1
rc=$?
t1=$(ms)
dt=$(( (t1 - t0) / 1000000 ))
[ $rc -eq 0 ] || { echo "e04: FAIL system.info rc=$rc"; cat "$dir/info.out"; exit 1; }
[ "$dt" -lt 500 ] || { echo "e04: FAIL system.info took ${dt}ms (budget 500ms)"; exit 1; }

t0=$(ms)
MUSICOS_SOCK=$sock timeout 3 "$CTL" volume.set '{"value":30}' >"$dir/set.out" 2>&1
rc=$?
t1=$(ms)
dt2=$(( (t1 - t0) / 1000000 ))
[ "$dt2" -lt 500 ] || { echo "e04: FAIL volume.set took ${dt2}ms (budget 500ms)"; exit 1; }
# Either accepted or BUSY is valid; a timeout/hang is not.
grep -qE "BUSY|value" "$dir/set.out" || { echo "e04: FAIL volume.set output"; cat "$dir/set.out"; exit 1; }

t0=$(ms)
MUSICOS_SOCK=$sock timeout 3 "$CTL" power.poke >"$dir/poke.out" 2>&1
rc=$?
t1=$(ms)
dt3=$(( (t1 - t0) / 1000000 ))
[ "$rc" -eq 0 ] || { echo "e04: FAIL power.poke rc=$rc"; cat "$dir/poke.out"; exit 1; }
[ "$dt3" -lt 500 ] || { echo "e04: FAIL power.poke took ${dt3}ms"; exit 1; }

wait $slow 2>/dev/null
grep -qE "unmount failed|IO_ERROR" "$dir/unmount.out" || {
	echo "e04: FAIL slow op did not finish as error"; cat "$dir/unmount.out"; exit 1; }

echo "e04_budget_test: OK (info=${dt}ms set=${dt2}ms poke=${dt3}ms during 400ms helper)"
