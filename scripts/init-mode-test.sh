#!/bin/sh
# init-mode-test.sh - verify the frontend.mode gate of the split stack.
#
# The init scripts hardcode /etc paths and start-stop-daemon, so this harness
# rewrites them into a temporary root: every absolute path is prefixed, the
# binaries are stubs that record their invocation, and the scripts are run for
# both modes.  It asserts the mutual exclusion, not the daemon's behaviour.
set -eu
ROOT=$(mktemp -d /tmp/musicos-init-mode.XXXXXX)
SRC=$(cd "$(dirname "$0")/.." && pwd)/br2-external/board/musicos/rootfs-overlay
trap 'rm -rf "$ROOT"' EXIT INT TERM

mkdir -p "$ROOT/etc/musicos" "$ROOT/etc/init.d" "$ROOT/usr/bin" "$ROOT/run/musicos" "$ROOT/sbin"
LOG="$ROOT/invocations.log"
: > "$LOG"

# Install rewritten shared boot-mode helper into the temporary root.
sed -e "s|/etc/musicos|$ROOT/etc/musicos|g" \
    "$SRC/etc/musicos/boot-mode.sh" > "$ROOT/etc/musicos/boot-mode.sh"

# start-stop-daemon stub: records what would have been started/stopped.
cat > "$ROOT/start-stop-daemon" <<STUB
#!/bin/sh
echo "ssd \$*" >> "$LOG"
STUB
chmod +x "$ROOT/start-stop-daemon"
for b in musicosd musicos-launcher musicos-shell player-watchdog musicos-ctl; do
	printf '#!/bin/sh\nexit 0\n' > "$ROOT/usr/bin/$b"
	chmod +x "$ROOT/usr/bin/$b"
done

run_mode() {   # $1 = mode ("__MISSING__" deletes file), $2 = script, $3 = action
	if [ "$1" = "__MISSING__" ]; then
		rm -f "$ROOT/etc/musicos/frontend.mode"
	else
		printf '%s\n' "$1" > "$ROOT/etc/musicos/frontend.mode"
	fi
	: > "$LOG"
	sed -e "s|/etc/musicos|$ROOT/etc/musicos|g" \
	    -e "s|/etc/init.d|$ROOT/etc/init.d|g" \
	    -e "s|/usr/bin|$ROOT/usr/bin|g" \
	    -e "s|/run/|$ROOT/run/|g" \
	    -e "s|/dev/shm|$ROOT/devshm|g" \
	    -e "s|^PATH=|PATH=$ROOT:|" \
	    "$SRC/etc/init.d/$2" > "$ROOT/script.sh"
	chmod +x "$ROOT/script.sh"
	( cd "$ROOT" && PATH="$ROOT:$PATH" sh "./script.sh" "$3" >/dev/null 2>&1 || true )
	if [ -s "$LOG" ]; then cat "$LOG"; fi
}

fail=0
check() {   # $1 = mode, $2 = script, $3 = expect-started (0/1)
	out=$(run_mode "$1" "$2" start)
	started=0
	case "$out" in *"ssd -S"*) started=1 ;; esac
	if [ "$started" != "$3" ]; then
		echo "FAIL $1 $2: started=$started want=$3"
		fail=1
	else
		echo "ok   $1 $2: started=$started"
	fi
}

# ADR-0100 Phase 4 removed /usr/bin/musicos-player: selecting "legacy" must
# leave S90player and its watchdog inert (no reboot loop), while the split
# stack is started explicitly through frontend.mode=split.
check legacy S90player 0
check legacy S90musicosd 0
check legacy S91musicos-ui 0
check legacy S95player-watchdog 0
check legacy S96musicosd-watchdog 0
check split S90player 0
check split S90musicosd 1
check split S91musicos-ui 1
check split S95player-watchdog 0
check split S96musicosd-watchdog 1

# Missing or malformed frontend.mode must fall back uniformly to split even if
# a legacy /usr/bin/musicos-player binary still exists on disk (no dual-stack
# collision).
printf '#!/bin/sh\nexit 0\n' > "$ROOT/usr/bin/musicos-player"
chmod +x "$ROOT/usr/bin/musicos-player"
for badmode in __MISSING__ "" "garbage-mode"; do
	check "$badmode" S90player 0
	check "$badmode" S95player-watchdog 0
	check "$badmode" S90musicosd 1
	check "$badmode" S91musicos-ui 1
	check "$badmode" S96musicosd-watchdog 1
done
rm -f "$ROOT/usr/bin/musicos-player"

# S96musicosd-watchdog must also supervise musicos-launcher and restart
# S91musicos-ui when the launcher PID is missing/dead (respecting ui-stop).
watchdog_ui_case() {
	printf 'split\n' > "$ROOT/etc/musicos/frontend.mode"
	UI_RESTARTS="$ROOT/ui-restarts.log"
	: > "$UI_RESTARTS"
	cat > "$ROOT/etc/init.d/S91musicos-ui" <<STUB
#!/bin/sh
echo "S91 \$*" >> "$UI_RESTARTS"
STUB
	chmod +x "$ROOT/etc/init.d/S91musicos-ui"
	cat > "$ROOT/etc/init.d/S90musicosd" <<STUB
#!/bin/sh
exit 0
STUB
	chmod +x "$ROOT/etc/init.d/S90musicosd"
	sed -e "s|/etc/musicos|$ROOT/etc/musicos|g" \
	    -e "s|/etc/init.d|$ROOT/etc/init.d|g" \
	    -e "s|/usr/bin|$ROOT/usr/bin|g" \
	    -e "s|/run/|$ROOT/run/|g" \
	    -e "s|^PATH=|PATH=$ROOT:|" \
	    -e 's|^case "\$1" in|if false; then case "\$1" in|' \
	    -e 's|^esac$|esac; fi|' \
	    "$SRC/etc/init.d/S96musicosd-watchdog" > "$ROOT/wd-lib.sh"
	rm -f "$ROOT/run/musicos/ui-launcher.pid" "$ROOT/run/musicos/ui-stop" "$ROOT/run/musicos/shutdown"
	# 2 consecutive misses with no launcher PID -> S91musicos-ui restart.
	sh -c ". '$ROOT/wd-lib.sh'; miss=0; ui_miss=0; watch_once; watch_once"
	if ! grep -q "S91 restart" "$UI_RESTARTS"; then
		echo "FAIL S96musicosd-watchdog: did not restart dead launcher"
		fail=1
	else
		echo "ok   S96musicosd-watchdog: restarted missing launcher"
	fi
	# Respect ui-stop sentinel (must NOT restart during intentional stop).
	: > "$UI_RESTARTS"
	: > "$ROOT/run/musicos/ui-stop"
	sh -c ". '$ROOT/wd-lib.sh'; miss=0; ui_miss=0; watch_once; watch_once; watch_once"
	if [ -s "$UI_RESTARTS" ]; then
		echo "FAIL S96musicosd-watchdog: restarted launcher despite ui-stop"
		fail=1
	else
		echo "ok   S96musicosd-watchdog: respected ui-stop sentinel"
	fi
	rm -f "$ROOT/run/musicos/ui-stop"
}
watchdog_ui_case

# stop must not return before the daemon is gone: S90musicosd now waits for
# the pid, removes the socket and the pid file.  A live child stands in for
# the daemon so the test can prove the wait (2026-12-03 review P0-02/P2-16).
stop_case() {
	printf 'split\n' > "$ROOT/etc/musicos/frontend.mode"
	: > "$LOG"
	sleep 30 &
	victim=$!
	echo "$victim" > "$ROOT/run/musicosd.pid"
	: > "$ROOT/run/musicos/core.sock"
	sed -e "s|/etc/musicos|$ROOT/etc/musicos|g" \
	    -e "s|/usr/bin|$ROOT/usr/bin|g" \
	    -e "s|/run/|$ROOT/run/|g" \
	    -e "s|/dev/shm|$ROOT/devshm|g" \
	    -e "s|^PATH=|PATH=$ROOT:|" \
	    "$SRC/etc/init.d/S90musicosd" > "$ROOT/script.sh"
	chmod +x "$ROOT/script.sh"
	( cd "$ROOT" && PATH="$ROOT:$PATH" sh "./script.sh" stop >/dev/null 2>&1 ) || true
	if kill -0 "$victim" 2>/dev/null; then
		echo "FAIL split S90musicosd stop: daemon still alive"
		kill -9 "$victim" 2>/dev/null || true
		fail=1
	elif [ -f "$ROOT/run/musicosd.pid" ] || [ -e "$ROOT/run/musicos/core.sock" ]; then
		echo "FAIL split S90musicosd stop: stale pid/socket left behind"
		fail=1
	else
		echo "ok   split S90musicosd stop: waited for exit, cleaned up"
	fi
	wait "$victim" 2>/dev/null || true
}
stop_case

if [ "$fail" -ne 0 ]; then
	echo "init_mode_test: FAILED"
	exit 1
fi
echo "init_mode_test: OK (split stack; legacy player removed)"
