#!/sbin/busybox sh
BB=/sbin/busybox
LOG=/contents/musicOS/boot.log
log() { echo "$($BB date) $*" >> "$LOG"; echo "musicos-boot: $*" > /dev/kmsg 2>/dev/null; }
show() { [ -f /tmp/bootui.ok ] || LD_LIBRARY_PATH=/lib:/system/lib /bootshow "$@" 2>/dev/null; }

$BB mkdir -p /contents/musicOS
log "boot start"
CHOICE=$($BB cat /tmp/boot.choice 2>/dev/null | $BB tr -d '\r\n')
DEFAULT=$($BB cat /contents/musicOS/boot.default 2>/dev/null | $BB tr -d '\r\n')
# One-shot selector for tests/automation. /init already consumes once=sony.
ONCE=$($BB cat /contents/musicOS/boot.once 2>/dev/null | $BB tr -d '\r\n')
[ -n "$ONCE" ] && $BB rm -f /contents/musicOS/boot.once
[ -n "$ONCE" ] && CHOICE=$ONCE
# Migration from the old boot.slot file; boot.slot is no longer written.
[ -z "$CHOICE" ] && CHOICE=$($BB cat /contents/musicOS/boot.slot 2>/dev/null | $BB tr -d '\r\n')
[ -z "$CHOICE" ] && CHOICE=$DEFAULT
# musicos used to mean "the only rootfs"; map it to the remembered slot.
if [ "$CHOICE" = "musicos" ]; then
    case "$DEFAULT" in
        b) CHOICE=b ;;
        *) CHOICE=a ;;
    esac
fi
if [ -z "$CHOICE" ]; then
    if [ -f /contents/musicOS/rootfs-a.ext4 ]; then CHOICE=a
    elif [ -f /contents/musicOS/rootfs-b.ext4 ]; then CHOICE=b
    else CHOICE=sony
    fi
fi
log "choice=$CHOICE default=$DEFAULT"
if [ -n "$CHOICE" ]; then
    show 0 1 1 2
fi
# /init normally loads wm_key from /system. Retry here for the paths where the
# p19 mount failed early; keep the old embedded copy as a migration fallback.
if [ -f /system/lib/modules/wm_key.ko ]; then
    $BB insmod /system/lib/modules/wm_key.ko eint_num_key_wake=6 2>/dev/null
elif [ -f /wm_key.ko ]; then
    $BB insmod /wm_key.ko eint_num_key_wake=6 2>/dev/null
fi

make_root_mounts() {
    R=$1
    $BB mkdir -p $R/dev $R/proc $R/sys
    $BB umount $R/dev/pts $R/dev $R/proc $R/sys 2>/dev/null
    $BB mount -t tmpfs -o size=16m tmpfs $R/dev || { log "mount dev fail at $R"; return 1; }
    # Keep device nodes populated by devtmpfs, but do not copy sockets or
    # the initramfs property area into Sony's new root.
    for f in /dev/*; do
        [ -c "$f" -o -b "$f" -o -L "$f" ] || continue
        $BB cp -a "$f" "$R/dev/" 2>/dev/null
    done
    for d in block graphics input snd; do
        [ -d "/dev/$d" ] && $BB cp -a "/dev/$d" "$R/dev/" 2>/dev/null
    done
    $BB mkdir -p $R/dev/block $R/dev/graphics $R/dev/input $R/dev/snd $R/dev/socket $R/dev/pts $R/dev/shm
    $BB mknod $R/dev/null c 1 3 2>/dev/null
    $BB mknod $R/dev/zero c 1 5 2>/dev/null
    $BB mknod $R/dev/full c 1 7 2>/dev/null
    $BB mknod $R/dev/random c 1 8 2>/dev/null
    $BB mknod $R/dev/urandom c 1 9 2>/dev/null
    $BB mknod $R/dev/kmsg c 1 11 2>/dev/null
    $BB mknod $R/dev/tty c 5 0 2>/dev/null
    $BB mknod $R/dev/console c 5 1 2>/dev/null
    $BB mknod $R/dev/ptmx c 5 2 2>/dev/null
    $BB mknod $R/dev/mali c 10 63 2>/dev/null
    $BB mknod $R/dev/graphics/fb0 c 29 0 2>/dev/null
    $BB mknod $R/dev/loop0 b 7 0 2>/dev/null
    $BB chmod 666 $R/dev/null $R/dev/zero $R/dev/full $R/dev/random $R/dev/urandom $R/dev/tty $R/dev/ptmx $R/dev/mali $R/dev/graphics/fb0 2>/dev/null
    $BB chmod 600 $R/dev/kmsg $R/dev/console 2>/dev/null
    for n in 19 20 23 24 25 26 27 28 29; do
        $BB mknod $R/dev/block/mmcblk0p$n b 179 $n 2>/dev/null
        $BB chmod 660 $R/dev/block/mmcblk0p$n 2>/dev/null
    done
    $BB chmod 660 $R/dev/loop0 2>/dev/null
    $BB mount -t devpts devpts $R/dev/pts 2>/dev/null
    $BB mount -t proc proc $R/proc || { log "mount proc fail at $R"; return 1; }
    $BB mount -t sysfs sysfs $R/sys || { log "mount sys fail at $R"; return 1; }
    # Give the new root a bind mount of the already-mounted p29 vfat. Do NOT
    # move the original mount: the rootfs image is a file on this filesystem
    # and moving it while /dev/loop0 holds it is unnecessary and fragile.
    if ! $BB mkdir -p $R/contents; then
        log "cannot create $R/contents (read-only image missing mount point?)"
        return 1
    fi
    if $BB mount -o bind /contents $R/contents 2>/dev/null; then
        log "contents bind ok"
    else
        log "contents bind failed, trying direct vfat"
        if $BB mount -t vfat -o rw,iocharset=utf8,umask=0000 /dev/block/mmcblk0p29 $R/contents 2>/dev/null; then
            log "contents vfat mount ok"
        elif $BB mount -t vfat -o rw,umask=0000 /dev/block/mmcblk0p29 $R/contents 2>/dev/null; then
            log "contents vfat plain mount ok"
        else
            log "contents mount failed"
        fi
    fi
    if [ -d $R/contents/musicOS ]; then
        log "newroot contents/musicOS present"
    else
        log "newroot contents/musicOS missing"
    fi
    # p27 slots: only bind when the image already has the mount point (the
    # rootfs is read-only, so it cannot be created here).  Older images without
    # /opt3 simply skip this and keep loading from /contents.
    if [ -d /opt3 ] && [ "$($BB grep -c ' /opt3 ' /proc/mounts 2>/dev/null)" -gt 0 ]; then
        if $BB mkdir -p $R/opt3 2>/dev/null && $BB mount -o bind /opt3 $R/opt3 2>/dev/null; then
            log "opt3 bind ok"
        else
            log "opt3 bind skipped (no mount point in image)"
        fi
    fi
    return 0
}

request_sony() {
    log "request sony clean reboot"
    if $BB echo sony > /contents/musicOS/boot.once 2>/dev/null; then
        $BB sync
        $BB reboot -f
    fi
    log "sony handoff write failed, exec original root"
    fallback_sony
}

cleanup_newroot() {
    # Every bind mount made by make_root_mounts() has to go before /newroot:
    # a leftover /newroot/opt3 keeps /newroot busy, so losetup -d fails and the
    # next candidate slot cannot attach /dev/loop0 (2026-12-01 评审 REV-05).
    $BB umount /newroot/contents 2>/dev/null
    $BB umount /newroot/opt3 2>/dev/null
    $BB umount /newroot/dev/pts /newroot/dev /newroot/proc /newroot/sys 2>/dev/null
    $BB umount /newroot 2>/dev/null
    $BB losetup -d /dev/loop0 2>/dev/null
}

# Boot Sony's original root as the rescue path. This is the only safe action
# when a musicOS image is missing or fails: the device has no fastboot and an
# automatic reboot on every failure turns into a boot loop.
fallback_sony() {
    log "fallback to sony original root"
    $BB rm -f /contents/musicOS/boot.once 2>/dev/null
    cleanup_newroot
    $BB umount /contents 2>/dev/null
    $BB umount /opt3 2>/dev/null
    $BB umount /tmp 2>/dev/null
    $BB umount /dev/pts 2>/dev/null
    $BB umount /dev 2>/dev/null
    $BB umount /proc 2>/dev/null
    $BB umount /sys 2>/dev/null
    $BB umount /system 2>/dev/null
    $BB sync
    cd /
    exec /init.real
}

# Try one rootfs image. Returns 0 when /newroot is mounted and /dev, /proc,
# /sys are ready for switch_root.
try_rootfs() {
    img=$1
    log "try rootfs $img"
    cleanup_newroot
    $BB mkdir -p /newroot
    [ -e /dev/loop0 ] || $BB mknod /dev/loop0 b 7 0
    # -r is mandatory: without it busybox opens the backing file O_RDWR, so
    # /dev/loop0 holds a write reference on /contents (mmcblk0p29) for the whole
    # session and `mount -o remount,ro /contents` can never succeed
    # (2026-11-26 review P0-02).  The rootfs is mounted -o ro anyway.
    if ! $BB losetup -r /dev/loop0 "$img" 2>/tmp/losetup.err; then
        log "losetup fail: $($BB cat /tmp/losetup.err)"
        return 1
    fi
    # ext4 can mount ext3/4; fall back to ext3 for the old test images.
    # Rootfs is read-only: /data, /var, /run and /tmp are separate writable
    # mounts created by the rootfs init. This keeps the A/B slots immutable.
    if ! $BB mount -t ext4 -o ro /dev/loop0 /newroot 2>/tmp/mount.err; then
        log "ext4 mount fail: $($BB cat /tmp/mount.err), trying ext3"
        if ! $BB mount -t ext3 -o ro /dev/loop0 /newroot 2>/tmp/mount.err; then
            log "rootfs mount fail: $($BB cat /tmp/mount.err)"
            cleanup_newroot
            return 1
        fi
    fi
    if ! make_root_mounts /newroot; then
        log "root mounts fail for $img"
        cleanup_newroot
        return 1
    fi
    return 0
}

# The Sony WDT is intentionally left armed across switch_root.  If the rootfs
# hangs before S00musicos runs, the WDT reset makes /init consume
# boot.once=sony and hand off to the stock Sony root instead of looping.
# S00musicos disables the WDT via /proc/wdk once the rootfs init is alive; do
# not call Sony's wdt_ctrl here (it would remove the rescue window, and the
# rootfs image is the right place to prove that init actually ran).

boot_music() {
    SLOT=${1:-a}
    log "try musicos slot=$SLOT"
    show 0 0 1 2
    # Leave the WDT running until the rootfs has actually reached its init.
    # /boot.sh arms boot.once=sony as a rescue flag before switch_root; the
    # rootfs S00 disables the WDT and only then clears that flag. If the rootfs
    # hangs early, the WDT reset makes /init hand off to Sony instead of looping.
    case "$SLOT" in
        b) CANDIDATES="rootfs-b.ext4 rootfs-a.ext4 rootfs.ext4" ;;
        *) CANDIDATES="rootfs-a.ext4 rootfs-b.ext4 rootfs.ext4" ;;
    esac
    # The rootfs keeps config/db/logs on p27: make it writable before it is
    # bind-mounted into the new root (initramfs mounted it ro for the menu).
    $BB mount -o remount,rw /opt3 2>/dev/null || log "opt3 remount rw failed"
    log "slot=$SLOT candidates=$CANDIDATES"
    # p27 /opt3 is the current slot home (ADR-0095); /contents stays as the
    # migration path for images installed before the move.
    for dir in /opt3/musicOS /contents/musicOS; do
    for name in $CANDIDATES; do
        img=$dir/$name
        [ -f "$img" ] || continue
        if try_rootfs "$img"; then
            if [ -x /newroot/sbin/init ]; then
                NEWINIT=/sbin/init
            elif [ -x /newroot/init ]; then
                NEWINIT=/init
            else
                log "no executable init in $img; trying next candidate"
                cleanup_newroot
                continue
            fi
            # If we fell back to the other slot, remember the working slot so
            # the next boot focuses it instead of the broken one.
            case "$name" in
                rootfs-a.ext4) $BB echo a > /contents/musicOS/boot.default ;;
                rootfs-b.ext4) $BB echo b > /contents/musicOS/boot.default ;;
            esac
            # Rescue flag: if the rootfs hangs before S00 clears it, a WDT
            # reset lands in /init's clean Sony handoff instead of a loop.
            if $BB echo sony > /contents/musicOS/boot.once 2>/dev/null; then
                log "rescue flag set (boot.once=sony)"
            else
                log "warning: could not set rescue flag"
            fi
            log "musicos switch_root $img -> $NEWINIT"
            # Drop the initramfs /system and /contents mounts before switch_root
            # so no nested mount stays pinned under the old root (allows S00 /
            # UMS to cleanly unmount /contents; /newroot/contents keeps its own
            # bind mount, and /contents umount is a harmless EBUSY on legacy
            # /contents-backed loop0 slots).
            $BB sync
            $BB umount /system 2>/dev/null
            $BB umount /contents 2>/dev/null
            exec $BB switch_root /newroot $NEWINIT
        fi
    done
    done
    log "no usable rootfs for slot=$SLOT"
    return 1
}

if [ "$CHOICE" = "reboot" ]; then
    log "choice reboot"
    # boot.log lives on the VFAT /contents; without the flush a forced reboot
    # loses the very line that explains why we rebooted (P0-02).
    $BB sync
    $BB reboot -f
fi
if [ "$CHOICE" = "shutdown" ]; then
    log "choice shutdown"
    $BB sync
    $BB poweroff -f
fi
case "$CHOICE" in
    a)
        boot_music a && exit 0
        log "slot A failed"
        fallback_sony
        ;;
    b)
        boot_music b && exit 0
        log "slot B failed"
        fallback_sony
        ;;
    sony)
        request_sony
        ;;
    *)
        log "unknown choice=$CHOICE"
        fallback_sony
        ;;
esac
