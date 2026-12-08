#!/bin/sh
# PID 1 opens the real RAM desktop before any vendor module initialization.
PATH=/bin:/sbin:/usr/bin:/usr/sbin
HOME=/root
TERM=dumb
export PATH HOME TERM

echo 'A54X LinuxInput-r6 INIT: PID 1 entered' > /dev/kmsg
mkdir -p /dev /proc /sys /run /tmp /root /dev/input /lib/modules
mount -t devtmpfs devtmpfs /dev 2>/dev/null
mount -t proc proc /proc 2>/dev/null
mount -t sysfs sysfs /sys 2>/dev/null
mount -t debugfs debugfs /sys/kernel/debug 2>/dev/null
mkdir -p /dev/pts /dev/input /sys/fs/pstore
mount -t pstore pstore /sys/fs/pstore 2>/dev/null
mount -t devpts -o mode=620,ptmxmode=666 devpts /dev/pts 2>/dev/null
[ -c /dev/ptmx ] || /bin/busybox mknod /dev/ptmx c 5 2
[ -c /dev/mem ] || /bin/busybox mknod /dev/mem c 1 1
[ -c /dev/fb0 ] || /bin/busybox mknod /dev/fb0 c 29 0

printf 'INIT: mounts ready; starting display\n' > /run/init.log
printf 'Waiting for framebuffer; modules deferred\n' > /run/module-status
[ ! -e /sys/module/printk/parameters/ignore_loglevel ] || echo N > /sys/module/printk/parameters/ignore_loglevel
echo 1 4 1 1 > /proc/sys/kernel/printk 2>/dev/null
for console in /sys/class/vtconsole/vtcon*; do
    [ -e "$console/bind" ] && echo 0 > "$console/bind" 2>/dev/null
done

# Preserve any prior kernel record; never remove or modify pstore contents.
for record in /sys/fs/pstore/*; do
    [ -f "$record" ] || continue
    printf '\n%s\n' "${record##*/}" >> /run/previous-kernel.log
    head -n 120 "$record" >> /run/previous-kernel.log 2>/dev/null
done
/input-inspect >> /run/input-inspect.log 2>&1 &
/bin/sh /etc/input-snapshot.sh >> /run/input-snapshot.log 2>&1 &
/bin/sh /etc/touch-monitor.sh >> /run/touch-monitor.log 2>&1 &
/bin/sh /etc/load-touch.sh >> /run/modules.log 2>&1 &
echo 'A54X LinuxInput-r6 INIT: exec framebuffer terminal' > /dev/kmsg
exec /fbterm >> /run/init.log 2>&1
