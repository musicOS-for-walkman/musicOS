#!/bin/sh
# touch60 apply - swap in the 60 Hz touch driver when the advanced setting is
# enabled.  Run by the player at startup (app/touch60.c) before it opens
# /dev/input/event1, or by hand.  Unlike deploy.sh it never stops/starts the
# player and never changes the setting.
#
# Installed as /data/touch60-apply.sh by kernel/touch60/deploy.sh.
set -e

SELF_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
if [ -z "${KO:-}" ]; then
	if [ -f "$SELF_DIR/touch60.ko" ]; then
		KO="$SELF_DIR/touch60.ko"
	elif [ -f /usr/lib/musicos/touch60/touch60.ko ]; then
		KO=/usr/lib/musicos/touch60/touch60.ko
	else
		KO=/data/touch60.ko
	fi
fi
if [ -z "${INFO:-}" ]; then
	if [ -x "$SELF_DIR/touchinfo" ]; then
		INFO="$SELF_DIR/touchinfo"
	elif [ -x /usr/lib/musicos/touch60/touchinfo ]; then
		INFO=/usr/lib/musicos/touch60/touchinfo
	else
		INFO=/data/touchinfo
	fi
fi
if [ -r /opt3/musicOS/data/touch60.conf ]; then
	CONF=/opt3/musicOS/data/touch60.conf
else
	CONF=/data/musicos/touch60.conf
fi
LOG=/var/log/touch60.log

log() {
	echo "touch60: $*" >>"$LOG" 2>/dev/null
	echo "musicos-touch60: $*" >/dev/kmsg 2>/dev/null || true
}

grep -q '^enabled=1' "$CONF" 2>/dev/null || exit 0
[ -f "$KO" ] || { log "missing $KO"; exit 1; }
[ -x "$INFO" ] || { log "missing $INFO"; exit 1; }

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
[ -n "$DEV" ] || { log "no touch i2c device"; exit 1; }

# Already applied (e.g. the player was restarted by the watchdog).
[ -e "/sys/bus/i2c/drivers/touch60/$DEV" ] && exit 0

OUT=$("$INFO" /dev/input/event1 2>/dev/null)
MAX_X=$(echo "$OUT" | awk '/ABS_MT_X/ {for (i = 1; i <= NF; i++) if ($i ~ /^max=/) {sub("max=", "", $i); print $i}}')
MAX_Y=$(echo "$OUT" | awk '/ABS_MT_Y/ {for (i = 1; i <= NF; i++) if ($i ~ /^max=/) {sub("max=", "", $i); print $i}}')
[ -n "$MAX_X" ] && [ -n "$MAX_Y" ] || { log "cannot read stock abs"; exit 1; }

DRVDIR=/sys/bus/i2c/drivers/$NAME
if [ -e "$DRVDIR/$DEV" ]; then
	echo "$DEV" > "$DRVDIR/unbind"
	log "unbound $DEV from $NAME"
fi

if ! insmod "$KO" max_x="$MAX_X" max_y="$MAX_Y" poll_ms=0; then
	log "insmod failed"
	exit 1
fi

if [ ! -e "/sys/bus/i2c/drivers/touch60/$DEV" ]; then
	log "touch60 did not bind to $DEV"
	exit 1
fi

log "applied (max ${MAX_X}x${MAX_Y}, EINT)"
exit 0
