#!/bin/sh
# Host-side smoke for hang-dump's bounded phase-2 reads (OBS-01).
#
#   ./scripts/test-hang-dump.sh
#
# 1. A read that never ends (/dev/zero) must time out, be listed in DONE as a
#    timeout, and still let the script finish well inside the guard timeout -
#    the old kill+wait pattern could block forever and never write DONE.
# 2. A normal read must not be reported as a timeout.
# Not covered on the host: a real D-state (unkillable) child.  The structural
# guarantee there is that sread() never blocks on wait() past its deadline.
set -u

ROOT=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
HANG="$ROOT/br2-external/board/musicos/rootfs-overlay/usr/bin/hang-dump"
fail=0

ok()   { printf 'ok   %s\n' "$1"; }
bad()  { printf 'FAIL %s\n' "$1"; fail=1; }

newest_dump() {
	ls -1dt /tmp/hang/*/ 2>/dev/null | head -1
}

rm -rf /tmp/hang

# --- 1. infinite read: timeout path, DONE still written --------------------
HANG_SREAD_TEST_PATH=/dev/zero timeout 60 sh "$HANG" obs01-infinite
rc=$?
if [ "$rc" -eq 0 ]; then ok "hang-dump exits 0 with a hung read"
else bad "hang-dump exited $rc with a hung read"; fi

d=$(newest_dump)
if [ -n "$d" ] && [ -f "$d/DONE" ]; then ok "DONE written ($d)"
else bad "DONE missing"; fi
if [ -n "$d" ] && grep -q 'sread_timeouts=.*dev/zero' "$d/DONE" 2>/dev/null
then ok "timed-out field recorded in DONE"
else bad "sread_timeouts does not list the hung path"; fi
if [ -n "$d" ] && grep -q 'phase1=ok' "$d/DONE" 2>/dev/null
then ok "phase1 marked complete"
else bad "phase1 not marked complete"; fi

# --- 2. normal read: no timeout recorded ----------------------------------
HANG_SREAD_TEST_PATH=/etc/hostname timeout 60 sh "$HANG" obs01-normal
d=$(newest_dump)
if [ -n "$d" ] && grep -q 'sread_timeouts=none' "$d/DONE" 2>/dev/null
then ok "normal read not reported as timeout"
else bad "normal read reported as timeout (or DONE missing)"; fi

rm -rf /tmp/hang
if [ "$fail" -ne 0 ]; then
	printf 'test-hang-dump: FAIL\n'
	exit 1
fi
printf 'test-hang-dump: PASS\n'
exit 0
