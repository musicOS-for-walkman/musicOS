#!/sbin/busybox sh
BB=/sbin/busybox
LOG=/contents/musicOS/boot.log
echo "$($BB date) fallback adb" >> "$LOG"
while :; do $BB sleep 60; done
