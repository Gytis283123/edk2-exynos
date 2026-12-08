#!/bin/sh
# Read-only, bounded input bring-up evidence. All output stays in RAM.
RUN=${A54X_RUN:-/run}
SYS=${A54X_SYS:-/sys}
PROC=${A54X_PROC:-/proc}
DMESG=${A54X_DMESG:-dmesg}
PUBLISH=${A54X_PUBLISH:-/fbterm}
mkdir -p "$RUN"

capture()
{
    # The FDT blob is the kernel's actual tree, not a similarly named source DTS.
    if [ -r "$SYS/firmware/fdt" ] && [ ! -s "$RUN/running.dtb" ]; then
        cat "$SYS/firmware/fdt" > "$RUN/running.dtb"
    fi
    {
        printf 'LinuxInput-r6: runtime observations, physical validation pending\n'
        for name in version cmdline uptime modules interrupts bus/input/devices; do
            printf '\n/proc/%s\n' "$name"
            head -n 512 "$PROC/$name" 2>/dev/null
        done
        printf '\nLoaded tree model / compatible (raw NUL-separated values):\n'
        cat "$SYS/firmware/devicetree/base/model" "$SYS/firmware/devicetree/base/compatible" 2>/dev/null
        printf '\nDeferred devices:\n'
        head -n 128 "$SYS/kernel/debug/devices_deferred" 2>/dev/null
        printf '\nGPIO debug:\n'
        head -n 256 "$SYS/kernel/debug/gpio" 2>/dev/null
        printf '\nI2C devices:\n'
        for device in "$SYS"/bus/i2c/devices/*; do
            [ -d "$device" ] || continue
            printf '\n%s\n' "${device##*/}"
            cat "$device/name" "$device/modalias" "$device/uevent" "$device/ramroot_status" 2>/dev/null
        done
        printf '\nInput device identities/capabilities:\n'
        for device in "$SYS"/class/input/event*; do
            [ -d "$device" ] || continue
            printf '\n%s\n' "${device##*/}"
            cat "$device/dev" "$device/device/name" "$device/device/phys" "$device/device/uevent" 2>/dev/null
            for capability in ev key abs prop; do
                printf '%s=' "$capability"
                cat "$device/device/capabilities/$capability" 2>/dev/null
            done
        done
        printf '\nDriver-loader evidence:\n'
        for name in module-stage module-status module-wait module-first-failure module-failure module-errors touch-probe-attempt touch-bind-details touch-blocker display-details input-summary; do
            printf '\n%s\n' "$name"
            head -n 32 "$RUN/$name" 2>/dev/null
        done
        printf '\nSynaptics module insertion evidence:\n'
        for record in "$RUN"/module-attempts/synaptics_ts.ko.*; do
            [ -f "$record" ] || continue
            printf '\n%s\n' "${record##*/}"
            head -n 32 "$record" 2>/dev/null
        done
    } > "$RUN/.input-runtime.next"
    "$PUBLISH" --publish "$RUN/.input-runtime.next" "$RUN/input-runtime.log" || return 1
    "$DMESG" 2>/dev/null | tail -n 512 > "$RUN/.input-dmesg.next"
    "$PUBLISH" --publish "$RUN/.input-dmesg.next" "$RUN/input-dmesg.log"
}

while :; do
    capture || exit 1
    [ "${1:-}" != --once ] || exit 0
    sleep 5
done
