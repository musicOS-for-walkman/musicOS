#!/sbin/busybox sh
# One-shot factory wipe for NW-ZX300A.
#
# Runs from the p8 initramfs so that no Sony service is holding any partition.
# Layout: the official 2.02 boot image was staged at the start of p20 (cache)
# by the caller; this script re-installs it into p8 first, then formats the
# user-state partitions with Sony's own tools and removes the Walkman One
# leftovers from /opt2.  It then reboots; p8 already contains the stock image,
# so the next boot is plain stock.
BB=/sbin/busybox
export PATH=/sbin:/system/bin:/bin
export LD_LIBRARY_PATH=/lib:/system/lib

klog() { $BB echo "wipe: $*" > /dev/kmsg 2>/dev/null; }

$BB mkdir -p /proc /sys /dev/block /system /mnt/cache /mnt/opt2 /tmp
$BB mount -t proc proc /proc 2>/dev/null
$BB mount -t sysfs sysfs /sys 2>/dev/null
$BB mknod /dev/null c 1 3 2>/dev/null
$BB chmod 666 /dev/null 2>/dev/null
for n in 8 19 20 23 24 26 28 29; do
    $BB mknod /dev/block/mmcblk0p$n b 179 $n 2>/dev/null
done
$BB mount -t ext4 -o ro /dev/block/mmcblk0p19 /system 2>/dev/null
klog "system mounted=$?"

# 1. restore the official boot image staged in cache
$BB dd if=/dev/block/mmcblk0p20 of=/tmp/stock-p8.img bs=1048576 count=16 2>/dev/null
SUM=$($BB md5sum /tmp/stock-p8.img 2>/dev/null | $BB awk '{print $1}')
klog "staged p8 md5=$SUM"
if [ "$SUM" = "dbeb5c920ee5b3964e021c50667c0bc3" ]; then
    $BB dd if=/tmp/stock-p8.img of=/dev/block/mmcblk0p8 bs=1048576 2>/dev/null
    $BB sync
    klog "p8 restored to official 2.02"
else
    klog "staged p8 mismatch, p8 left untouched"
fi
$BB rm -f /tmp/stock-p8.img

# 2. format the ext4 user-state partitions with Sony's make_ext4fs
for n in 20 23 24 28; do
    /system/bin/make_ext4fs /dev/block/mmcblk0p$n >/dev/null 2>&1
    klog "make_ext4fs p$n rc=$?"
done

# 3. format /contents with Sony's own script (newfs_msdos geometry)
$BB ln -sf /dev/block/mmcblk0p29 /emmc@contents 2>/dev/null
/system/bin/format_contents >/tmp/fmt-contents.log 2>&1
klog "format_contents rc=$?"

# 4. drop Walkman One state from /opt2 (keep Sony's appresouce/systemsound)
$BB mount -t ext4 -o rw /dev/block/mmcblk0p26 /mnt/opt2 2>/dev/null
if $BB grep -q ' /mnt/opt2 ' /proc/mounts; then
    $BB rm -rf /mnt/opt2/sig /mnt/opt2/stock /mnt/opt2/boot_count
    klog "opt2 cfw leftovers removed"
    $BB umount /mnt/opt2 2>/dev/null
else
    klog "opt2 mount failed"
fi

# 5. leave a status log on the freshly formatted cache partition
$BB mount -t ext4 -o rw /dev/block/mmcblk0p20 /mnt/cache 2>/dev/null
if $BB grep -q ' /mnt/cache ' /proc/mounts; then
    {
        $BB date
        $BB echo "p8 staged md5=$SUM"
        $BB cat /tmp/fmt-contents.log 2>/dev/null
    } > /mnt/cache/wipe.log 2>&1
    $BB umount /mnt/cache 2>/dev/null
fi

$BB sync
klog "wipe done; rebooting"
$BB sleep 1
$BB reboot -f
