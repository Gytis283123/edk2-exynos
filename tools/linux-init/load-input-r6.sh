#!/bin/sh
# Every insmod requires an acknowledgement written after a displayed frame.
# Keep this shell compatible with the exact reduced BusyBox in the image.
RUN=${A54X_RUN:-/run}
PROC=${A54X_PROC:-/proc}
SYS=${A54X_SYS:-/sys}
DEV=${A54X_DEV:-/dev}
MODULES=${A54X_MODULES:-/lib/modules}
PUBLISH=${A54X_PUBLISH:-/fbterm}
INSMOD=${A54X_INSMOD:-/module-insert}
TIMER=${A54X_TIMER:-/module-insert}
MDEV=${A54X_MDEV:-/sbin/mdev}
DMESG=${A54X_DMESG:-dmesg}
GATE_SECONDS=${A54X_GATE_SECONDS:-60}
SETTLE_SECONDS=${A54X_SETTLE_SECONDS:-5}
DWELL_SECONDS=${A54X_DWELL_SECONDS:-1}
# Test fixtures may shorten delays, never extend or remove a real gate.
case "$GATE_SECONDS" in ''|*[!0-9]*) exit 2 ;; esac
case "$SETTLE_SECONDS" in 0|1|2|3|4|5) ;; *) exit 2 ;; esac
case "$DWELL_SECONDS" in 0|1) ;; *) exit 2 ;; esac
[ "$GATE_SECONDS" -ge 1 ] && [ "$GATE_SECONDS" -le 60 ] || exit 2

clock_seconds()
{
    "$TIMER" --clock
}

wait_report()
{
    printf 'phase=%s module=%s elapsed=%s limit=%s state=%s\n' \
        "$1" "$2" "$3" "$4" "$5" > "$RUN/.module-wait.loader-next"
    "$PUBLISH" --publish "$RUN/.module-wait.loader-next" "$RUN/module-wait"
}

wait_gate()
{
    GATE_PHASE=$1 GATE_MODULE=$2 GATE_FILE=$3 GATE_EXPECTED=$4
    GATE_START=$(clock_seconds) || {
        status 'GATE ERROR: monotonic clock unavailable; loading stopped'
        stage gate-clock-error "$GATE_MODULE"
        exit 1
    }
    while :; do
        GATE_ELAPSED=$("$TIMER" --elapsed "$GATE_START") || exit 1
        GATE_READY=
        if [ "$GATE_EXPECTED" = exists ]; then
            [ ! -e "$GATE_FILE" ] || GATE_READY=yes
        else
            GATE_VALUE=$(cat "$GATE_FILE" 2>/dev/null)
            [ "$GATE_VALUE" != "$GATE_EXPECTED" ] || GATE_READY=yes
        fi
        if [ "$GATE_READY" = yes ]; then
            wait_report "$GATE_PHASE" "$GATE_MODULE" "$GATE_ELAPSED" "$GATE_SECONDS" ready || exit 1
            return 0
        fi
        if [ "$GATE_ELAPSED" -ge "$GATE_SECONDS" ]; then
            wait_report "$GATE_PHASE" "$GATE_MODULE" "$GATE_ELAPSED" "$GATE_SECONDS" timeout
            status "GATE TIMEOUT $GATE_PHASE $GATE_MODULE elapsed=${GATE_ELAPSED}s; loading stopped"
            stage "gate-timeout-$GATE_PHASE" "$GATE_MODULE"
            snapshot gate-timeout
            exit 1
        fi
        wait_report "$GATE_PHASE" "$GATE_MODULE" "$GATE_ELAPSED" "$GATE_SECONDS" waiting || exit 1
        sleep 1
    done
}

insertion_reporter()
{
    # This observer never kills or retries init_module/finit_module. A blocked
    # kernel probe remains the sole insertion attempt, with its name visible.
    INSERT_START=$(clock_seconds) || return 1
    while [ ! -s "$ATTEMPT/returned" ]; do
        INSERT_ELAPSED=$("$TIMER" --elapsed "$INSERT_START") || return 1
        wait_report insmod "$module" "$INSERT_ELAPSED" none waiting || return 1
        sleep 1
    done
    INSERT_ELAPSED=$("$TIMER" --elapsed "$INSERT_START") || return 1
    wait_report insmod "$module" "$INSERT_ELAPSED" none returned
}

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
        [ -s "$RUN/module-first-failure" ] || printf '%s exit=%s\n' "$module" "$result" > "$RUN/module-first-failure"
    fi
    # Preserve the first failure and give the actual touch driver its own
    # visible rejection if an earlier dependency failed too.
    if [ -n "$SELECTED_FAILED" ] && [ "$module" != synaptics_ts.ko ]; then
        return 0
    fi
    SELECTED_FAILED=$module
    {
        printf 'FAIL %s exit=%s\n' "$module" "$result"
        MESSAGE=$(grep '^MODULE_INSERT ' "$RUN/module-current-output" | tail -n 1)
        if [ -z "$MESSAGE" ]; then
            while IFS= read -r line; do
                [ -n "$line" ] || continue
                MESSAGE=$line
                break
            done < "$RUN/module-current-output"
        fi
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
    if [ -n "$TOUCH_FAILED" ]; then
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

stage waiting-for-display-ready none
wait_gate display-ready none "$RUN/display-ready" exists
printf 'DISPLAY READY: settling before touch-module load\n'
for seconds in 5 4 3 2 1; do
    [ "$seconds" -le "$SETTLE_SECONDS" ] || continue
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
TOUCH_FAILED=
if [ ! -s "$MODULES/touch_load_closure" ]; then
    status 'ERROR: touch dependency manifest missing; loading stopped'
    stage missing-touch-closure none
    exit 1
fi
FIRST_FAILED= FIRST_EXIT= SELECTED_FAILED=
DISPLAY_HOLD_REQUESTED=
mkdir -p "$RUN/module-attempts" || exit 1
while IFS= read -r module; do
    [ -n "$module" ] || continue
    case "$module" in *[!a-zA-Z0-9_.-]*|.*|*..*) status 'ERROR: invalid module name; loading stopped'; exit 1 ;; esac
    case "$module" in
        mcd-panel.ko|exynos-cpupm.ko) status "ERROR: excluded module $module; loading stopped"; exit 1 ;;
    esac
    status "LOADING $module"
    stage waiting-for-display "$module"
    printf '\nWAITING FOR DISPLAY: LOADING %s\n' "$module"
    wait_gate module-visible "$module" "$RUN/module-visible" "LOADING $module"
    stage displayed "$module"
    # The renderer has presented this exact name. Leave it visible before
    # entering a probe that may synchronously blank, hang or fault the device.
    sleep "$DWELL_SECONDS"
    ATTEMPT="$RUN/module-attempts/$module.started"
    if ! mkdir "$ATTEMPT" 2>/dev/null; then
        status "ERROR: prior insertion attempt $module; loading stopped"
        stage duplicate-attempt "$module"
        exit 1
    fi
    stage before-insmod "$module"
    snapshot before
    cat "$RUN/module-before.log" > "$RUN/module-attempts/$module.before"
    insertion_reporter &
    REPORTER=$!
    printf '\nLOADING %s (uptime ' "$module"
    cat "$PROC/uptime"
    case "$module" in
        sec_common_fn.ko) "$INSMOD" "$MODULES/$module" "lcd_id=${PANEL_ID#0x}" > "$RUN/module-attempts/$module.output" 2>&1 ;;
        *) "$INSMOD" "$MODULES/$module" > "$RUN/module-attempts/$module.output" 2>&1 ;;
    esac
    result=$?
    printf 'returned\n' > "$ATTEMPT/returned"
    wait "$REPORTER"
    cat "$RUN/module-attempts/$module.output" > "$RUN/module-current-output"
    cat "$RUN/module-current-output"
    stage "insmod-returned-$result" "$module"
    snapshot after
    cat "$RUN/module-after.log" > "$RUN/module-attempts/$module.after"
    {
        printf 'shell_exit=%s\n' "$result"
        grep '^MODULE_INSERT ' "$RUN/module-attempts/$module.output" | head -n 8
    } > "$RUN/.module-result.loader-next"
    "$PUBLISH" --publish "$RUN/.module-result.loader-next" "$RUN/module-attempts/$module.result" || exit 1
    if [ "$result" = 0 ]; then
        printf 'OK %s\n' "$module"
        printf 'TOUCH: loaded %s\n' "$module" > "$DEV/kmsg" 2>/dev/null
    else
        printf 'FAIL %s exit=%s\n' "$module" "$result"
        FAILED="$FAILED $module"
        while IFS= read -r touch_dependency; do
            if [ "$touch_dependency" = "$module" ]; then
                TOUCH_FAILED="$TOUCH_FAILED $module"
                break
            fi
        done < "$MODULES/touch_load_closure"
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
            exit 1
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
        wait_gate display-supply "$module" "$RUN/display-hold-ready" ready=1
        stage display-supply-held "$module"
        snapshot display-held
    fi
    if [ "$module" = synaptics_ts.ko ] && [ "$result" = 0 ]; then
        # Its complete dependency phase precedes this driver. Do not let a
        # later independent PMIC key probe delay the single normal retry.
        retry_touch_probe_once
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
