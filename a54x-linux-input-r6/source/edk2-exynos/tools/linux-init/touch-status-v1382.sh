#!/bin/sh
printf '\nKernel:\n'
uname -srm
printf '\nTouch monitor, hardware and IRQ evidence:\n'
cat /run/touch-evidence.log 2>/dev/null
printf '\nBoot/module stage:\n'
cat /run/module-status
printf '\nModule failures (if any):\n'
cat /run/module-errors 2>/dev/null
printf '\nRecent touch coordinates (Z(P) is pressure, not depth):\n'
tail -n 40 /run/touch.log 2>/dev/null
printf '\nLoaded modules:\n'
cat /proc/modules
printf '\nInput devices:\n'
cat /proc/bus/input/devices
printf '\nInput event nodes:\n'
ls /dev/input
printf '\nActual Synaptics I2C clients:\n'
for device in /sys/bus/i2c/devices/*-004b; do
    [ -d "$device" ] || continue
    if ! grep -q 'synaptics,synaptics_ts' "$device/of_node/compatible" 2>/dev/null; then
        grep -q 'synaptics,synaptics_ts' "$device/modalias" 2>/dev/null || continue
    fi
    printf '%s\n' "$device"
    ls "$device"
    cat "$device/ramroot_status" 2>/dev/null
done
printf '\nModule loading log (last 40):\n'
tail -n 40 /run/modules.log
printf '\nFirst captured kernel fault:\n'
cat /run/kernel-first-fault.log 2>/dev/null
printf '\nRecent kernel messages:\n'
dmesg | tail -n 100
