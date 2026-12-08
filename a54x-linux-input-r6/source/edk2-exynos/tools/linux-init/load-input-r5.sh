#!/bin/sh
# Every insmod requires an acknowledgement written after a displayed frame.
# Keep this shell compatible with the exact reduced BusyBox in the image.
RUN=${A54X_RUN:-/run}
PROC=${A54X_PROC:-/proc}
SYS=${A54X_SYS:-/sys}
DEV=${A54X_DEV:-/dev}
MODULES=${A54X_MODULES:-/lib/modules}
PUBLISH=${A54X_PUBLISH:-/fbterm}
INSMOD=${A54X_INSMOD:-/sbin/insmod}
MDEV=${A54X_MDEV:-/sbin/mdev}
DMESG=${A54X_DMESG:-dmesg}

status()
{
    printf '%s\n' "$1" > "$RUN/.module-status.loader-next"
    "$PUBLISH" --publish "$RUN/.module-status.loader-next" "$RUN/module-status" || {
        printf 'FAIL: cannot publish module status; loading stopped\n' >&2
        exit 1
    }
}

stage()
{
    UPTIME=$(cat "$PROC/uptime" 2>/dev/null)
    printf 'phase=%s module=%s uptime=%s\n' "$1" "$2" "$UPTIME" > "$RUN/module-stage"
    printf 'TOUCH_LOAD phase=%s module=%s uptime=%s\n' "$1" "$2" "$UPTIME"
    printf 'TOUCH_LOAD phase=%s module=%s uptime=%s\n' "$1" "$2" "$UPTIME" > "$DEV/kmsg" 2>/dev/null
}

snapshot()
{
    "$DMESG" > "$RUN/.module-kernel.snapshot" 2>/dev/null
    {
        cat "$RUN/module-stage"
        printf '\nKernel tail at this checkpoint:\n'
        tail -n 80 "$RUN/.module-kernel.snapshot"
        printf '\nLoaded modules at this checkpoint:\n'
        cat "$PROC/modules" 2>/dev/null
    } > "$RUN/module-$1.log"
}

retain_module_failure()
{
    if [ -z "$FIRST_FAILED" ]; then
        FIRST_FAILED=$module FIRST_EXIT=$result
        printf '%s exit=%s\n' "$module" "$result" > "$RUN/module-first-failure"
    fi
    # Preserve the first failure and give the actual touch driver its own
    # visible rejection if an earlier dependency failed too.
    if [ -n "$SELECTED_FAILED" ] && [ "$module" != synaptics_ts.ko ]; then
        return 0
    fi
    SELECTED_FAILED=$module
    {
        printf 'FAIL %s exit=%s\n' "$module" "$result"
        MESSAGE=
        while IFS= read -r line; do
            [ -n "$line" ] || continue
            MESSAGE=$line
            break
        done < "$RUN/module-current-output"
        printf '%.512s\n' "${MESSAGE:-insmod exited without an error message}"
        # Require this module's prefix before selecting a kernel rejection;
        # an older unrelated Unknown symbol line is not its failure reason.
        grep -E "(^|[[:space:]])${module%.ko}:" "$RUN/.module-kernel.snapshot" |
            grep -Ei 'unknown symbol|disagrees about version|version magic|invalid module|signature|failed|error' |
            tail -n 1
    } > "$RUN/.module-failure.loader-next"
    "$PUBLISH" --publish "$RUN/.module-failure.loader-next" "$RUN/module-failure" || {
        printf 'FAIL: cannot preserve module failure\n' >&2
        exit 1
    }
}

probe_result()
{
    printf '%s\n' "$1" > "$RUN/.touch-probe-attempt.next"
    "$PUBLISH" --publish "$RUN/.touch-probe-attempt.next" "$RUN/touch-probe-attempt" || {
        printf 'Touch retry: cannot publish probe result\n' >&2
        return 1
    }
}

probe_client_write()
{
    # This is the normal bus rescan endpoint. Driver core still checks the
    # device's match, suppliers, pinctrl, IRQ and power-domain prerequisites.
    printf '%s\n' "$1" > "$SYS/bus/i2c/drivers_probe"
}

retry_touch_probe_once()
{
    # Acquire the boot-local marker before any write, even if probe blocks or
    # fails. Re-running the loader must never loop hardware initialization.
    if ! mkdir "$RUN/touch-probe-attempted" 2>/dev/null; then
        [ -d "$RUN/touch-probe-attempted" ] && return 0
        probe_result 'state=skipped client=none reason=once-marker-unavailable'
        return
    fi
    if [ -n "$FAILED" ]; then
        probe_result 'state=skipped client=none reason=module-errors'
        return
    fi
    CLIENT= DEVICE=
    for candidate in "$SYS"/bus/i2c/devices/*-004b; do
        [ -d "$candidate" ] || continue
        NAME=${candidate##*/}
        BUS=${NAME%-004b}
        case "$BUS" in ''|*[!0-9]*) continue ;; esac
        # The kernel's text modalias encodes complete compatible strings
        # with a C separator. Reject prefix matches and unrelated clients.
        ALIAS=$(cat "$candidate/modalias" 2>/dev/null)
        case "$ALIAS" in
            of:*Csynaptics,synaptics_ts|of:*Csynaptics,synaptics_tsC*) ;;
            *) continue ;;
        esac
        CLIENT=$NAME
        DEVICE=$candidate
        break
    done
    if [ -z "$DEVICE" ]; then
        probe_result 'state=skipped client=none reason=matching-client-missing'
        return
    fi
    if [ -d "$DEVICE/driver" ]; then
        probe_result "state=skipped client=$CLIENT reason=already-bound"
        return
    fi
    DRIVER="$SYS/bus/i2c/drivers/synaptics_ts"
    if [ ! -d "$DRIVER" ] || [ ! -d "$SYS/module/synaptics_ts" ]; then
        probe_result "state=skipped client=$CLIENT reason=driver-not-registered"
        return
    fi
    if [ ! -w "$SYS/bus/i2c/drivers_probe" ] || [ -d "$SYS/bus/i2c/drivers_probe" ]; then
        probe_result "state=skipped client=$CLIENT reason=probe-endpoint-unavailable"
        return
    fi
    status "TOUCH PROBE: retry $CLIENT through driver core"
    stage touch-probe-retry "$CLIENT"
    snapshot touch-probe-before
    probe_result "state=attempting client=$CLIENT write_exit=pending bound=0 ready=0" || return
    if probe_client_write "$CLIENT" 2> "$RUN/touch-probe-write-error"; then
        WRITE_EXIT=0
    else
        WRITE_EXIT=$?
    fi
    # drivers_probe can accept the write while device_attach still leaves
    # the client unbound. Observe binding and post-probe status separately.
    BOUND=0 READY=0
    if [ -d "$DEVICE/driver" ] && [ -d "$DRIVER/$CLIENT" ]; then
        BOUND=1
        OBSERVED=$(cat "$DEVICE/ramroot_status" 2>/dev/null)
        for value in $OBSERVED; do
            [ "$value" != ready=1 ] || READY=1
        done
    fi
    PROBE_STATE=still-unbound
    [ "$BOUND" != 1 ] || PROBE_STATE=bound
    probe_result "state=$PROBE_STATE client=$CLIENT write_exit=$WRITE_EXIT bound=$BOUND ready=$READY"
    stage "touch-probe-$PROBE_STATE" "$CLIENT"
    snapshot touch-probe-after
}

while [ ! -e "$RUN/display-ready" ]; do sleep 1; done
printf 'DISPLAY READY: settling before touch-module load\n'
for seconds in 5 4 3 2 1; do
    status "TOUCH START IN ${seconds}s; display settling"
    stage settling "$seconds"
    sleep 1
done

PANEL_ID=0x00800005
for argument in $(cat "$PROC/cmdline"); do
    case "$argument" in
        mcd-panel.boot_panel_id=*|mcd_panel.boot_panel_id=*|sec_common_fn.lcd_id=*) PANEL_ID=${argument#*=} ;;
    esac
done

FAILED=
FIRST_FAILED= FIRST_EXIT= SELECTED_FAILED=
DISPLAY_HOLD_REQUESTED=
while IFS= read -r module; do
    [ -n "$module" ] || continue
    status "LOADING $module"
    stage waiting-for-display "$module"
    printf '\nWAITING FOR DISPLAY: LOADING %s\n' "$module"
    while :; do
        VISIBLE=$(cat "$RUN/module-visible" 2>/dev/null)
        [ "$VISIBLE" != "LOADING $module" ] || break
        sleep 1
    done
    stage displayed "$module"
    # The renderer has presented this exact name. Leave it visible before
    # entering a probe that may synchronously blank, hang or fault the device.
    sleep 1
    stage before-insmod "$module"
    snapshot before
    printf '\nLOADING %s (uptime ' "$module"
    cat "$PROC/uptime"
    case "$module" in
        sec_common_fn.ko) "$INSMOD" "$MODULES/$module" "lcd_id=${PANEL_ID#0x}" > "$RUN/module-current-output" 2>&1 ;;
        mcd-panel.ko) status 'ERROR: full panel driver excluded'; exit 1 ;;
        exynos-cpupm.ko) status 'ERROR: vendor CPU-idle driver excluded'; exit 1 ;;
        *) "$INSMOD" "$MODULES/$module" > "$RUN/module-current-output" 2>&1 ;;
    esac
    result=$?
    cat "$RUN/module-current-output"
    stage "insmod-returned-$result" "$module"
    snapshot after
    if [ "$result" = 0 ]; then
        printf 'OK %s\n' "$module"
        printf 'TOUCH: loaded %s\n' "$module" > "$DEV/kmsg" 2>/dev/null
    else
        printf 'FAIL %s exit=%s\n' "$module" "$result"
        FAILED="$FAILED $module"
        printf '%s exit=%s\n' "$module" "$result" >> "$RUN/module-errors"
        retain_module_failure
        printf 'TOUCH: failed %s exit=%s\n' "$module" "$result" > "$DEV/kmsg" 2>/dev/null
        status "FAIL $module exit=$result"
        sleep 1
    fi
    if [ "$module" = a54x_boot_display.ko ] || [ "$module" = pinctrl-samsung-core.ko ]; then
        if [ "$result" != 0 ]; then
            status "DISPLAY HOLD FAILED exit=$result; loading stopped"
            stage display-hold-failed "$module"
            snapshot display-hold-failed
            # Loading the remaining drivers cannot repair an insmod error.
            # Keep the desktop and checkpoint visible until manual restart.
            while :; do sleep 1; done
        fi
    fi
    if [ "$module" = a54x_boot_display.ko ]; then
        # Register the real consumer before GPIO/regulator providers. Its
        # first probe may defer until pinctrl makes that physical rail usable.
        DISPLAY_HOLD_REQUESTED=yes
    fi
    if [ "$module" = pinctrl-samsung-core.ko ] && [ "$DISPLAY_HOLD_REQUESTED" = yes ]; then
        status 'DISPLAY HOLD: waiting for real supply'
        stage waiting-for-display-supply "$module"
        printf 'DISPLAY HOLD: insmod returned; awaiting held=1 enabled=1 from real regulator\n'
        while :; do
            HOLD=$(cat "$RUN/display-hold-ready" 2>/dev/null)
            [ "$HOLD" != ready=1 ] || break
            sleep 1
        done
        stage display-supply-held "$module"
        snapshot display-held
    fi
done < "$MODULES/load_order"

retry_touch_probe_once
"$MDEV" -s
if [ -n "$FAILED" ]; then
    status "FIRST FAIL $FIRST_FAILED exit=$FIRST_EXIT"
else
    status 'MODULES LOADED: waiting for touch events'
fi
stage complete "${FAILED:-none}"
"$DMESG" > "$RUN/kernel-after-modules.log"
printf '\nModule load finished. Failures:%s\n' "${FAILED:- none}"
