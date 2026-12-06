#!/bin/sh
# A54x initramfs /init -- the first real userland this port runs.
#
# Everything it learns is written twice: to the kernel log, because that is the
# only channel that survives into the next boot (console=ram, so printk records
# land in the Samsung ram console A54xLinuxDxe reads back at 0x91200000 and
# paints as the PREV BOOT LOG screen), and to /run/init.log, because that is
# the file the user-land status screen reads back.
#
# v13.69 adds the second half: once the report is complete, the console is
# silenced and /fbtext takes the panel.  The firmware described the
# framebuffer on the command line (a54xfb=...) and the kernel now has the two
# interfaces that make it reachable - /dev/fb0 from simple-framebuffer and
# /dev/mem from CONFIG_DEVMEM - so the pixels this rootfs writes are the first
# ones user space has ever owned on this board.
#
# It must never exit: PID 1 exiting panics the kernel.  It reports, then idles.

PATH=/sbin:/bin:/usr/sbin:/usr/bin
export PATH

mkdir -p /dev /proc /sys /run /tmp 2>/dev/null
mount -t devtmpfs devtmpfs /dev 2>/dev/null
mount -t proc proc /proc 2>/dev/null
mount -t sysfs sysfs /sys 2>/dev/null

K=/dev/kmsg
[ -c "$K" ] || K=/dev/console
LOG=/run/init.log
: > "$LOG" 2>/dev/null

say() {
    echo "A54X $*" >> "$LOG" 2>/dev/null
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

# The interfaces the status screen is about to use. /dev/fb0 is
# simple-framebuffer built from the EFI screen_info, /dev/mem is CONFIG_DEVMEM;
# the cmdline token carries base, size, stride and pixel order.
say "INIT-6 devfb: $(ls -d /dev/fb* 2>/dev/null | tr '\n' ' ')"
say "INIT-7 devdri: $(ls /dev/dri 2>/dev/null | tr '\n' ' ')"
if [ -c /dev/mem ]; then say "INIT-7a devmem: yes"; else say "INIT-7a devmem: no"; fi
if [ -e /sys/class/graphics/fb0/virtual_size ]; then
    say "INIT-7b fb0 mode: $(cat /sys/class/graphics/fb0/virtual_size 2>/dev/null)"
    say "INIT-7c fb0 stride: $(cat /sys/class/graphics/fb0/stride 2>/dev/null) bpp: $(cat /sys/class/graphics/fb0/bits_per_pixel 2>/dev/null)"
fi
say "INIT-7d devlist: $(ls /dev | tr '\n' ' ')"

say "INIT-8 mounts:"
while read -r line; do
    say "MNT $line"
done < /proc/mounts

# The kernel's own reasons, one line at a time.  Keep it short: the ram console
# is a 2 MiB window shared with the firmware log this dump is meant to reach.
say "INIT-9 last kernel messages:"
dmesg 2>/dev/null | tail -n 24 | while read -r line; do
    say "KLOG $line"
done

# v13.58: the eight cores, as the kernel registered them.
say "A54XCPU online $(cat /sys/devices/system/cpu/online 2>/dev/null)"
cpu=0
while [ "$cpu" -lt 8 ]; do
    cur=$(cat "/sys/devices/system/cpu/cpu$cpu/cpufreq/scaling_cur_freq" 2>/dev/null)
    [ -n "$cur" ] || cur=absent
    say "A54XCPU c$cpu $cur"
    cpu=$((cpu + 1))
done

say "INIT-OK idling"

# The handover. Everything above is on the panel through the efifb boot console;
# from here the kernel stops painting (console_loglevel 1) and the framebuffer
# console, if one is bound, is detached so no cursor blink and no scroll can
# reach the frame.  /fbtext maps the framebuffer and draws the status screen;
# its own report goes to /run/init.log.
echo 1 4 1 1 > /proc/sys/kernel/printk 2>/dev/null
for v in /sys/class/vtconsole/vtcon*; do
    [ -e "$v/bind" ] && echo 0 > "$v/bind" 2>/dev/null
done

/fbtext >> "$LOG" 2>&1
say "INIT-DONE fbtext rc=$?"

while true; do
    sleep 60
done
