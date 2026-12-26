#!/bin/sh
# touch60 deploy - RUN ON THE DEVICE (root).
#
# Reads the stock touch driver's raw maxima from /dev/input/event1, stops the
# player, unbinds the built-in ICX touch driver, loads touch60.ko with the
# right max_x/max_y (EINT by default) and verifies that it bound to
# the same i2c client.
#
# Rollback is "rmmod touch60 && reboot"; never rebind the built-in driver.
set -e

KO=${KO:-/data/touch60.ko}
INFO=${INFO:-/data/touchinfo}
APPLY=${APPLY:-/data/touch60-apply.sh}
POLL_MS=${TOUCH60_POLL_MS:-0}
DEBUG=${TOUCH60_DEBUG:-0}
START_PLAYER=${START_PLAYER:-1}
PLAYER_INIT=${PLAYER_INIT:-/etc/init.d/S90player}

[ "$(id -u)" = "0" ] || { echo "need root" >&2; exit 1; }
[ -f "$KO" ] || { echo "missing $KO" >&2; exit 1; }
[ -x "$INFO" ] || { echo "missing $INFO (build.sh produces it)" >&2; exit 1; }
[ -x "$APPLY" ] || echo "warning: missing $APPLY; the advanced 60Hz switch will stay disabled" >&2

DEV=
NAME=
for d in /sys/bus/i2c/devices/*; do
	[ -f "$d/name" ] || continue
	n=$(cat "$d/name")
	case "$n" in
	himax-hx8526-icx|synaptics-icx)
		DEV=$(basename "$d")
		NAME=$n
		break
		;;
	esac
done
[ -n "$DEV" ] || { echo "no touch i2c device found" >&2; exit 1; }

# Raw maxima must match what the stock driver advertised: the running WM1A
# kernel's platform_data layout differs from the OSS header, so touch60 takes
# them explicitly instead of reading pdata->max_x/max_y.
if [ -z "${MAX_X:-}" ] || [ -z "${MAX_Y:-}" ]; then
	OUT=$("$INFO" /dev/input/event1)
	MAX_X=$(echo "$OUT" | awk '/ABS_MT_X/ {for (i = 1; i <= NF; i++) if ($i ~ /^max=/) {sub("max=", "", $i); print $i}}')
	MAX_Y=$(echo "$OUT" | awk '/ABS_MT_Y/ {for (i = 1; i <= NF; i++) if ($i ~ /^max=/) {sub("max=", "", $i); print $i}}')
fi
[ -n "${MAX_X:-}" ] && [ -n "${MAX_Y:-}" ] && [ "$MAX_X" -gt 0 ] && [ "$MAX_Y" -gt 0 ] || {
	echo "could not read touch maxima (event1 missing?)" >&2
	exit 1
}
echo "raw touch range: 0..$MAX_X x 0..$MAX_Y"

# The player opens event1 once; stop it before any driver swap.
if [ -x "$PLAYER_INIT" ]; then
	"$PLAYER_INIT" stop || true
fi

if [ -e "/sys/bus/i2c/drivers/touch60/$DEV" ]; then
	echo "touch60 already loaded; removing it first"
	rmmod touch60
fi

DRVDIR=/sys/bus/i2c/drivers/$NAME
if [ -e "$DRVDIR/$DEV" ]; then
	echo "$DEV" > "$DRVDIR/unbind"
	echo "unbound $DEV from $NAME"
else
	echo "warning: $DEV is not bound to $NAME (already swapped?)" >&2
fi

# shellcheck disable=SC2086
insmod "$KO" max_x="$MAX_X" max_y="$MAX_Y" poll_ms="$POLL_MS" debug="$DEBUG"
sleep 1

if [ ! -e "/sys/bus/i2c/drivers/touch60/$DEV" ]; then
	echo "ERROR: touch60 did not bind to $DEV" >&2
	dmesg | tail -20
	exit 1
fi
echo "touch60 bound to $DEV ($NAME), poll_ms=$POLL_MS"

EV=
for e in /sys/class/input/event*; do
	[ -f "$e/device/name" ] || continue
	[ "$(cat "$e/device/name")" = "$NAME" ] && EV=$(basename "$e")
done
if [ -z "$EV" ]; then
	echo "ERROR: no input event node named $NAME" >&2
	exit 1
fi
echo "input node: /dev/input/$EV"
"$INFO" "/dev/input/$EV"

if [ "$EV" != "event1" ]; then
	echo "WARNING: player opens event1 but touch is $EV; not starting player" >&2
	exit 1
fi

dmesg | tail -8

if [ "$START_PLAYER" = "1" ] && [ -x "$PLAYER_INIT" ]; then
	"$PLAYER_INIT" start
	echo "player restarted"
else
	echo "player left stopped; start it manually after checking touch"
fi

echo "advanced setting: /data/musicos/touch60.conf (enabled=1) is applied"
echo "by $APPLY at player startup (setting: 关于本机 → 高级设置)."
