#!/bin/sh
# A54x initramfs /init -- the first real userland this port runs.
#
# Everything it learns is written to the kernel log, because that is the only
# channel that survives into the next boot: the stock kernel is started with
# console=ram, so printk records (including writes to /dev/kmsg) land in the
# Samsung ram console that A54xLinuxDxe reads back at 0x91200000 and paints as
# the PREV BOOT LOG screen.
#
# It must never exit: PID 1 exiting panics the kernel.  It reports, then idles.

PATH=/sbin:/bin:/usr/sbin:/usr/bin
export PATH

# v13.68: devtmpfs first, log channel second. v13.67 ran with no /dev/console at
# all - the archive carried the dev/ directory and nothing in it - so
# console_on_rootfs() printed "unable to open an initial console", kernel_init()
# started PID 1 with closed stdin/stdout/stderr, and every line below was
# written to a device that did not exist. The archive now carries /dev/console
# (5:1), /dev/null (1:3) and /dev/kmsg (1:11), and the order is reversed so
# /dev/kmsg is there before it is chosen.
mount -t devtmpfs devtmpfs /dev 2>/dev/null
mount -t proc proc /proc 2>/dev/null
mount -t sysfs sysfs /sys 2>/dev/null

K=/dev/kmsg
[ -c "$K" ] || K=/dev/console

say() {
    echo "A54X $*" > "$K" 2>/dev/null || echo "A54X $*"
}

# The first thing this port can say from user space. If this line is on the
# panel, the kernel passed kernel_init_freeable(), exec'd /init and PID 1 is
# alive; everything after it is detail.
say "INIT-0 pid 1 running"

say "INIT-1 busybox userland running"
say "INIT-2 $(uname -srm)"
say "INIT-3 model: $(cat /proc/device-tree/model 2>/dev/null)"
say "INIT-4 cmdline: $(cat /proc/cmdline 2>/dev/null)"

# Storage: if the kernel found the UFS controller there are block devices here,
# and they are what a real root filesystem would be mounted from.
say "INIT-5 partitions:"
while read -r line; do
    say "PART $line"
done < /proc/partitions

say "INIT-6 devfb: $(ls -d /dev/fb* 2>/dev/null | tr '\n' ' ')"
say "INIT-7 devdri: $(ls /dev/dri 2>/dev/null | tr '\n' ' ')"
say "INIT-8 mounts:"
while read -r line; do
    say "MNT $line"
done < /proc/mounts

# The kernel's own reasons, one line at a time.  Keep it short: the ram console
# is a 2 MiB window shared with the firmware log this dump is meant to reach.
say "INIT-9 last kernel messages:"
dmesg 2>/dev/null | tail -n 28 | while read -r line; do
    say "KLOG $line"
done

# v13.58: the eight cores, as the kernel registered them.
#
# "online" is the registration answer in its plainest form: the cpus the SMP
# code actually brought up. One line per core then carries the MHz the cluster
# is running at right now, straight out of the exynos_acme policy the kernel
# built from the same /exynos-acme ladder the firmware panel prints. Both are
# kept under 32 bytes because that is the longest run the firmware keeps when
# it reads this window back on the next boot.
say "A54XCPU online $(cat /sys/devices/system/cpu/online 2>/dev/null)"
cpu=0
while [ "$cpu" -lt 8 ]; do
    cur=$(cat "/sys/devices/system/cpu/cpu$cpu/cpufreq/scaling_cur_freq" 2>/dev/null)
    [ -n "$cur" ] || cur=absent
    say "A54XCPU c$cpu $cur"
    cpu=$((cpu + 1))
done

say "INIT-OK idling"

while true; do
    sleep 60
done
