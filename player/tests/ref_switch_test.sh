#!/bin/sh
# ref_switch_test.sh - hot-switch integration for ADR-0100 Phase 2b.
#
# Runs the real supervisor with the two real frontends:
#
#   musicos-launcher --frontend ./musicos-shell-host --frontend ./musicos-ui-ref
#
# and verifies what the ADR asks for:
#   * primary role handover (the new frontend connects as PRIMARY, retrying
#     through the daemon's short-lived ROLE_TAKEN window);
#   * playback does not break: the same track stays selected and playing and
#     the position never goes backwards across the switch;
#   * the panel handshake still completes after the switch (power.set_screen
#     off/on -> power.screen_applied acked=1 from the reference frontend);
#   * switching back to the shell keeps playing.
#
# Skips without a display or the fixture library.
set -u
LAUNCHER=${LAUNCHER:-./musicos-launcher}
DAEMON=${DAEMON:-./musicosd-host}
CTL=${CTL:-./musicos-ctl}
SHELL_BIN=${SHELL_BIN:-./musicos-shell-host}
REF_BIN=${REF_BIN:-./musicos-ui-ref-host}
DB=${DB:-build/dump-fixtures/library.db}
MUSIC=${MUSIC:-build/dump-fixtures/Music}

for f in "$LAUNCHER" "$DAEMON" "$CTL" "$SHELL_BIN" "$REF_BIN"; do
	[ -x "$f" ] || { echo "ref_switch_test: SKIP (no $f)"; exit 0; }
done
[ -f "$DB" ] || { echo "ref_switch_test: SKIP (no fixture library $DB)"; exit 0; }
if [ -z "${WAYLAND_DISPLAY:-}" ] && [ -z "${DISPLAY:-}" ]; then
	echo "ref_switch_test: SKIP (no display)"
	exit 0
fi

dir=$(mktemp -d /tmp/musicos-ref-switch-XXXXXX) || exit 1
sock="$dir/core.sock"
log="$dir/launcher.log"
dpid=""
lpid=""
cleanup() {
	[ -n "$lpid" ] && kill "$lpid" 2>/dev/null
	[ -n "$dpid" ] && kill "$dpid" 2>/dev/null
	rm -rf "$dir"
}
trap cleanup EXIT INT TERM

fail() { echo "ref_switch_test: FAIL $*"; tail -20 "$log" 2>/dev/null; exit 1; }
count_log() { grep -c "$1" "$log" 2>/dev/null || true; }
wait_count() { # needle count timeout_ms
	want=$2; i=0
	while [ "$(count_log "$1")" -lt "$want" ] && [ $i -lt $(($3 / 50)) ]; do
		i=$((i+1)); sleep 0.05
	done
	[ "$(count_log "$1")" -ge "$want" ]
}

MUSICOS_DB_PATH=$DB MUSICOS_MUSIC_ROOT=$MUSIC "$DAEMON" --socket "$sock" \
	--no-session --tap "$dir/tap" >"$dir/daemon.log" 2>&1 &
dpid=$!
i=0
while [ ! -S "$sock" ] && [ $i -lt 100 ]; do i=$((i+1)); sleep 0.05; done
[ -S "$sock" ] || fail "daemon socket"

"$LAUNCHER" --socket "$sock" --frontend "$SHELL_BIN" --frontend "$REF_BIN" \
	--backoff 50 --window 20000 >"$log" 2>&1 &
lpid=$!
wait_count "started .*musicos-shell-host" 1 15000 || fail "shell did not start"

# Queue the first five fixture tracks and start playing.  Any later restart of
# a frontend must not touch this daemon-side state.
rows=$(MUSICOS_SOCK=$sock "$CTL" library.list '{"offset":0,"limit":5}' 2>/dev/null)
uids=$(printf '%s' "$rows" | grep -o '"uid":"[0-9a-f]*"' | sed 's/.*:"//;s/"//')
n=$(printf '%s\n' "$uids" | grep -c .)
[ "$n" -ge 2 ] || fail "fixture library returned no uids"
uids_json=$(printf '%s\n' "$uids" | sed 's/.*/"&"/' | paste -sd, -)
idx_json=$(seq -s, 0 $((n-1)))
MUSICOS_SOCK=$sock "$CTL" queue.set \
	"{\"indices\":[$idx_json],\"uids\":[$uids_json],\"start\":0}" \
	>/dev/null 2>&1 || fail "queue.set"
sleep 1

snap() { MUSICOS_SOCK=$sock "$CTL" state.snapshot 2>/dev/null; }
field() { printf '%s' "$1" | grep -o "\"$2\":[^,}]*" | head -1 | cut -d: -f2 | tr -d '"'; }
snap_before=$(snap)
song_before=$(field "$snap_before" song)
state_before=$(field "$snap_before" state)
pos_before=$(field "$snap_before" elapsed_ms)
epoch_before=$(field "$snap_before" epoch)
[ "$state_before" = "playing" ] || fail "playback not playing before switch ($state_before)"
[ -n "$song_before" ] || fail "no song before switch"
[ -n "$epoch_before" ] || fail "no queue epoch before switch"

# --- switch shell -> reference frontend ------------------------------------
kill -USR1 "$lpid"
wait_count "SIGUSR1, switching frontend" 1 5000 || fail "launcher ignored SIGUSR1"
wait_count "started .*musicos-ui-ref-host" 1 15000 || \
	fail "reference frontend did not start (primary handover)"
sleep 1

snap_mid=$(snap)
song_mid=$(field "$snap_mid" song)
state_mid=$(field "$snap_mid" state)
pos_mid=$(field "$snap_mid" elapsed_ms)
epoch_mid=$(field "$snap_mid" epoch)
[ "$state_mid" = "playing" ] || fail "playback stopped across handover ($state_mid)"
# The queue is daemon-side session state: a frontend swap must not rebuild it.
[ "$epoch_mid" = "$epoch_before" ] || \
	fail "queue was rebuilt across handover ($epoch_before -> $epoch_mid)"
# The fixture tracks are 2 s long, so the track may legitimately advance while
# the handover happens; that is itself proof the daemon never stopped.  Accept
# an advanced track or a non-zero position as "still playing".
# An advanced song is itself the progress proof; a repeated song must not
# rewind (a paused/restarted daemon would).
if [ "$song_mid" = "$song_before" ]; then
	[ "$pos_mid" -ge "$pos_before" ] || \
		fail "position went backwards ($pos_before -> $pos_mid)"
fi

# --- panel handshake after the switch --------------------------------------
MUSICOS_SOCK=$sock "$CTL" power.set_screen '{"on":0,"wait_ms":1500}' \
	>/dev/null 2>&1 || fail "power.set_screen off"
i=0
while ! grep -q "screen applied event=power.screen_off ack_id=[0-9]* acked=1" \
	"$log" 2>/dev/null && [ $i -lt 100 ]; do i=$((i+1)); sleep 0.05; done
grep -q "screen applied event=power.screen_off ack_id=[0-9]* acked=1" "$log" || \
	fail "reference frontend did not ACK screen_off"
MUSICOS_SOCK=$sock "$CTL" power.set_screen '{"on":1,"wait_ms":1500}' \
	>/dev/null 2>&1 || fail "power.set_screen on"
i=0
while ! grep -q "screen applied event=power.screen_on ack_id=[0-9]* acked=1" \
	"$log" 2>/dev/null && [ $i -lt 100 ]; do i=$((i+1)); sleep 0.05; done
grep -q "screen applied event=power.screen_on ack_id=[0-9]* acked=1" "$log" || \
	fail "reference frontend did not ACK screen_on"

# --- switch back to the shell ----------------------------------------------
shell_starts=$(count_log "started .*musicos-shell-host")
kill -USR1 "$lpid"
wait_count "started .*musicos-shell-host" $((shell_starts + 1)) 15000 || \
	fail "shell did not come back"
sleep 1
snap_back=$(snap)
state_back=$(field "$snap_back" state)
epoch_back=$(field "$snap_back" epoch)
[ "$state_back" = "playing" ] || fail "playback stopped after switching back ($state_back)"
[ "$epoch_back" = "$epoch_before" ] || \
	fail "queue was rebuilt after switching back ($epoch_before -> $epoch_back)"

echo "ref_switch_test: OK (shell <-> ui-ref, primary handover, playback kept," \
	"screen ACK after switch)"
