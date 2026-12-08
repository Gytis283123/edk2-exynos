#!/bin/sh
# R6: distinguish loader lifecycle from successful registration and probe.
# Every state below comes from the actual provider, client, driver or evdev.
# BusyBox is deliberately tiny: use -n for head/tail, no awk/sed/tr/mv/math.
RUN=${A54X_RUN:-/run}
SYS=${A54X_SYS:-/sys}
PROC=${A54X_PROC:-/proc}
DMESG=${A54X_DMESG:-dmesg}
PUBLISH=${A54X_PUBLISH:-/fbterm}

publish()
{
    "$PUBLISH" --publish "$RUN/.$1.next" "$RUN/$1" || {
        printf 'Touch monitor: atomic publish failed for %s\n' "$1" >&2
        return 1
    }
}

# A module's presence does not prove that every GPIO controller bound. These
# three devices provide the touch IRQ, IO rail and AVDD rail in the shipped DT.
pinctrl_binding()
{
    for pin_binding in "$SYS"/bus/platform/drivers/samsung-pinctrl/*; do
        [ -r "$pin_binding/of_node/compatible" ] || continue
        case "${pin_binding##*/}" in "$1"|"$1".*) printf 'bound'; return ;; esac
    done
    printf 'unbound'
}

# A blocked init syscall is not a rejected insertion. Read the completed helper
# result after its optional finit_module -> init_module ENOSYS fallback.
module_lifecycle()
{
    LOADER_PHASE=unknown LOADER_MODULE=none
    LOADER_STAGE=$(cat "$RUN/module-stage" 2>/dev/null)
    for value in $LOADER_STAGE; do
        case "$value" in
            phase=*) LOADER_PHASE=${value#*=} ;;
            module=*) LOADER_MODULE=${value#*=} ;;
        esac
    done
    MODULE_INITSTATE=$(cat "$SYS/module/synaptics_ts/initstate" 2>/dev/null)
    MODULE_INITSTATE=${MODULE_INITSTATE:-absent}
    ATTEMPT="$RUN/module-attempts/synaptics_ts.ko"
    ATTEMPT_STARTED=no ATTEMPT_RETURNED=no
    INSERT_EXIT=unknown INSERT_SYSCALL=unknown INSERT_ERRNO=unknown INSERT_RESULT=unknown
    if [ -d "$ATTEMPT.started" ] || [ -f "$ATTEMPT.before" ]; then
        ATTEMPT_STARTED=yes
    fi
    if [ -f "$ATTEMPT.result" ]; then
        ATTEMPT_RETURNED=yes
        while IFS= read -r attempt_line; do
            case "$attempt_line" in
                shell_exit=*) INSERT_EXIT=${attempt_line#*=} ;;
                MODULE_INSERT\ *)
                    for value in $attempt_line; do
                        case "$value" in
                            syscall=*) INSERT_SYSCALL=${value#*=} ;;
                            errno=*) INSERT_ERRNO=${value#*=} ;;
                            result=*) INSERT_RESULT=${value#*=} ;;
                        esac
                    done
                    ;;
            esac
        done < "$ATTEMPT.result"
    fi
    MODULE_LIFECYCLE=not-attempted
    if [ "$MODULE_INITSTATE" = coming ]; then
        MODULE_LIFECYCLE=loading
    elif [ "$REGISTERED" = yes ]; then
        MODULE_LIFECYCLE=registered-unbound
    elif [ "$ATTEMPT_RETURNED" = yes ]; then
        if [ "$INSERT_RESULT" = failure ] || { [ "$INSERT_EXIT" != 0 ] && [ "$INSERT_EXIT" != unknown ]; }; then
            MODULE_LIFECYCLE=insertion-failed
        else
            MODULE_LIFECYCLE=insertion-complete-no-driver
        fi
    elif [ "$ATTEMPT_STARTED" = yes ]; then
        MODULE_LIFECYCLE=loading
    elif [ "$MODULE_INITSTATE" != absent ]; then
        MODULE_LIFECYCLE=module-present-no-driver
    fi
    case "$MODULE_LIFECYCLE" in
        not-attempted) MODULE_MESSAGE="Touch not attempted; loader $LOADER_PHASE $LOADER_MODULE" ;;
        loading) MODULE_MESSAGE="Touch loading/registration in progress; init=$MODULE_INITSTATE" ;;
        insertion-failed) MODULE_MESSAGE="Touch insertion failed: $INSERT_SYSCALL errno=$INSERT_ERRNO exit=$INSERT_EXIT" ;;
        registered-unbound) MODULE_MESSAGE='Touch driver registered; awaiting client probe' ;;
        *) MODULE_MESSAGE="Touch $MODULE_LIFECYCLE; init=$MODULE_INITSTATE" ;;
    esac
    printf 'state=%s initstate=%s driver_registered=%s attempt_started=%s attempt_returned=%s shell_exit=%.32s syscall=%.32s errno=%.32s result=%.32s loader_phase=%.48s loader_module=%.64s\n' \
        "$MODULE_LIFECYCLE" "$MODULE_INITSTATE" "$REGISTERED" "$ATTEMPT_STARTED" "$ATTEMPT_RETURNED" \
        "$INSERT_EXIT" "$INSERT_SYSCALL" "$INSERT_ERRNO" "$INSERT_RESULT" "$LOADER_PHASE" "$LOADER_MODULE" > "$RUN/.touch-module-state.next"
}

while :; do
    UPTIME=$(cat "$PROC/uptime" 2>/dev/null)
    UPTIME=${UPTIME%% *}
    [ -n "$UPTIME" ] || UPTIME=unavailable
    "$DMESG" > "$RUN/.kernel-all.next" 2> "$RUN/.dmesg-error.next"
    DMESG_RESULT=$?
    tail -n 160 "$RUN/.kernel-all.next" > "$RUN/.kernel-live.log.next"
    printf 'waiting\n' > "$RUN/.display-hold-ready.next"
    DISPLAY_STATUS=$(cat "$SYS/bus/platform/devices/a54x-boot-display/ramroot_status" 2>/dev/null)
    if [ -n "$DISPLAY_STATUS" ]; then
        printf 'DISPLAY %.96s\n' "$DISPLAY_STATUS" > "$RUN/.display-details.next"
        DISPLAY_HELD= DISPLAY_ENABLED=
        for value in $DISPLAY_STATUS; do
            case "$value" in
                held=1) DISPLAY_HELD=yes ;;
                enabled=1) DISPLAY_ENABLED=yes ;;
            esac
        done
        if [ "$DISPLAY_HELD" = yes ] && [ "$DISPLAY_ENABLED" = yes ]; then
            printf 'ready=1\n' > "$RUN/.display-hold-ready.next"
        fi
    else
        printf 'DISPLAY rail consumer: waiting for real status\n' > "$RUN/.display-details.next"
    fi
    # The loader needs this real regulator observation before long vendor
    # probes. Publish it independently of the slower touch diagnostics below.
    publish display-details || exit 1
    publish display-hold-ready || exit 1
    if [ ! -s "$RUN/kernel-first-fault.log" ]; then
        grep -En 'Kernel panic|Oops:|BUG:|Unable to handle|SError|Call trace:' "$RUN/.kernel-all.next" | head -n 12 > "$RUN/.kernel-first-fault.log.next"
        publish kernel-first-fault.log || exit 1
    fi

    printf 'waiting\n' > "$RUN/.touch-scan-ready.next"
    printf '\n' > "$RUN/.touch-ready-events.next"
    : > "$RUN/.touch-driver-status.next"
    : > "$RUN/.touch-irq.next"
    : > "$RUN/.touch-clients.next"
    : > "$RUN/.touch-deferred-reason.next"
    : > "$RUN/.touch-supplier-details.next"
    : > "$RUN/.touch-blocker.next"
    printf 'IRQ pending: no successful touch probe\n' > "$RUN/.touch-irq-details.next"

    REGISTERED=no
    [ ! -d "$SYS/bus/i2c/drivers/synaptics_ts" ] || REGISTERED=yes
    module_lifecycle
    AUTOPROBE=$(cat "$SYS/bus/i2c/drivers_autoprobe" 2>/dev/null)
    AUTOPROBE=${AUTOPROBE:-unknown}
    TSP_PINS=$(pinctrl_binding 11850000)
    IO_PINS=$(pinctrl_binding 11430000)
    AVDD_PINS=$(pinctrl_binding 10040000)
    REPROBE_STATE=none REPROBE_EXIT=? REPROBE_BOUND=?
    REPROBE=$(cat "$RUN/touch-probe-attempt" 2>/dev/null)
    for value in $REPROBE; do
        case "$value" in
            state=*) REPROBE_STATE=${value#*=} ;;
            write_exit=*) REPROBE_EXIT=${value#*=} ;;
            bound=*) REPROBE_BOUND=${value#*=} ;;
        esac
    done
    printf 'driver_registered=%s autoprobe=%s pinctrl11850000=%s pinctrl11430000=%s pinctrl10040000=%s\n' \
        "$REGISTERED" "$AUTOPROBE" "$TSP_PINS" "$IO_PINS" "$AVDD_PINS" > "$RUN/.touch-bind-details.next"

    PINS=missing
    [ ! -d "$SYS/module/pinctrl_samsung_core" ] || PINS=loaded
    CLOCK=unbound
    for binding in "$SYS"/bus/platform/drivers/s5e8835_clock/*; do
        [ ! -r "$binding/of_node/compatible" ] || CLOCK=bound
    done
    HSI2C=unbound
    HOSTS=
    for binding in "$SYS"/bus/platform/drivers/exynos5-hsi2c/*; do
        [ -r "$binding/of_node/compatible" ] || continue
        HOSTS="$HOSTS ${binding##*/}"
        # The packaged DT places touch under hsi2c@11520000. Another bound
        # adapter must not be mistaken for the touch controller's provider.
        case "${binding##*/}" in 11520000|11520000.*) HSI2C=bound ;; esac
    done
    printf 'GPIO=%s CLK=%s HSI2C=%s\n' "$PINS" "$CLOCK" "$HSI2C" > "$RUN/.touch-details.next"
    printf 'GPIO=%s CLK=%s HSI2C=%s touch_host=11520000 all_bound=%.96s TSP_PIN=%s IO_PIN=%s AVDD_PIN=%s\n' "$PINS" "$CLOCK" "$HSI2C" "${HOSTS:-none}" "$TSP_PINS" "$IO_PINS" "$AVDD_PINS" > "$RUN/.touch-providers.next"
    STAGE=client-not-created
    printf '%.192s\n' "$MODULE_MESSAGE" > "$RUN/.touch-hardware.next"
    READY=
    CLIENT=
    for device in "$SYS"/bus/i2c/devices/*-004b; do
        [ -d "$device" ] || continue
        # of_node/compatible contains NUL-separated strings. The real DT has
        # Synaptics first; modalias is a text fallback for secondary strings.
        if ! grep -q 'synaptics,synaptics_ts' "$device/of_node/compatible" 2>/dev/null; then
            grep -q 'synaptics,synaptics_ts' "$device/modalias" 2>/dev/null || continue
        fi
        NAME=${device##*/}
        CLIENT=$NAME
        BINDING=none
        [ ! -d "$device/driver" ] || BINDING=present
        if [ -r "$device/uevent" ]; then
            while IFS= read -r value; do
                case "$value" in DRIVER=*) BINDING=${value#*=} ;; esac
            done < "$device/uevent"
        fi
        printf 'client=%s driver=%.64s status=' "$NAME" "$BINDING" >> "$RUN/.touch-clients.next"
        STAGE=probe-pending
        printf 'I2C %s driver=%.40s; probe pending\n' "$NAME" "$BINDING" > "$RUN/.touch-hardware.next"
        WAITING=$(cat "$device/waiting_for_supplier" 2>/dev/null)
        WAITING=${WAITING:-unknown}
        printf 'client=%s binding=%s waiting_for_supplier=%s\n' "$NAME" "$BINDING" "$WAITING" >> "$RUN/.touch-bind-details.next"
        # Search the entire deferred list for this exact client. A bounded
        # generic head can omit a touch client created after vendor devices.
        DEFERRED_FOUND= DEFERRED_REASON=
        if [ -r "$SYS/kernel/debug/devices_deferred" ]; then
            while read -r deferred_name deferred_reason; do
                [ "$deferred_name" = "$NAME" ] || continue
                DEFERRED_FOUND=yes
                DEFERRED_REASON=$deferred_reason
                printf '%s %.512s\n' "$NAME" "${DEFERRED_REASON:-deferred; reason unavailable}" >> "$RUN/.touch-deferred-reason.next"
                break
            done < "$SYS/kernel/debug/devices_deferred"
        fi
        SUPPLIER_BLOCKER=
        for link in "$device"/supplier:*; do
            [ -d "$link" ] || continue
            LINK_NAME=${link##*/}
            LINK_NAME=${LINK_NAME#supplier:}
            LINK_STATUS=$(cat "$link/status" 2>/dev/null)
            LINK_SYNC=$(cat "$link/sync_state_only" 2>/dev/null)
            SUPPLIER_DRIVER=none
            # supplier:* points at a device-link object, whose supplier
            # symlink points at the actual provider device and its driver.
            [ ! -d "$link/supplier/driver" ] || SUPPLIER_DRIVER=present
            if [ -r "$link/supplier/uevent" ]; then
                while IFS= read -r value; do
                    case "$value" in DRIVER=*) SUPPLIER_DRIVER=${value#*=} ;; esac
                done < "$link/supplier/uevent"
            fi
            printf '%s supplier=%.128s status=%.40s sync_state_only=%s driver=%.64s\n' \
                "$NAME" "$LINK_NAME" "${LINK_STATUS:-unreadable}" "${LINK_SYNC:-unknown}" "$SUPPLIER_DRIVER" >> "$RUN/.touch-supplier-details.next"
            # Sync-only links never enforce probe ordering. Unknown flags
            # also do not establish that this particular link blocks probe.
            if [ "$LINK_SYNC" = 0 ] && [ -z "$SUPPLIER_BLOCKER" ]; then
                case "$LINK_STATUS" in
                    dormant|'supplier unbinding') SUPPLIER_BLOCKER="$LINK_NAME $LINK_STATUS driver=$SUPPLIER_DRIVER" ;;
                esac
            fi
        done
        BLOCKER= BLOCKER_CONCRETE=
        if [ ! -r "$device/ramroot_status" ]; then
            printf 'absent\n' >> "$RUN/.touch-clients.next"
            if [ "$MODULE_LIFECYCLE" = loading ] || [ "$REGISTERED" != yes ]; then
                STAGE=$MODULE_LIFECYCLE
                BLOCKER="$NAME: $MODULE_MESSAGE"
                BLOCKER_CONCRETE=yes
            elif [ -n "$DEFERRED_REASON" ]; then
                BLOCKER="$NAME: $DEFERRED_REASON"
                BLOCKER_CONCRETE=yes
            elif [ -n "$SUPPLIER_BLOCKER" ]; then
                BLOCKER="$NAME: $SUPPLIER_BLOCKER"
                BLOCKER_CONCRETE=yes
            elif [ "$WAITING" = 1 ]; then
                BLOCKER="$NAME: waiting for unresolved supplier"
                BLOCKER_CONCRETE=yes
            elif [ "$TSP_PINS" != bound ]; then
                BLOCKER="$NAME: pinctrl11850000 unbound; touch IRQ provider"
            elif [ "$IO_PINS" != bound ]; then
                BLOCKER="$NAME: pinctrl11430000 unbound; touch IO rail"
            elif [ "$AVDD_PINS" != bound ]; then
                BLOCKER="$NAME: pinctrl10040000 unbound; touch AVDD rail"
            elif [ "$DEFERRED_FOUND" = yes ]; then
                BLOCKER="$NAME: deferred; reason unavailable"
            elif [ "$AUTOPROBE" = 0 ]; then
                BLOCKER="$NAME: I2C automatic probing disabled"
                BLOCKER_CONCRETE=yes
            else
                BLOCKER="$NAME: probe pending; no deferred reason available"
            fi
            printf '%.512s\n' "$BLOCKER" > "$RUN/.touch-blocker.next"
            printf '%.192s\n' "$BLOCKER" > "$RUN/.touch-hardware.next"
            printf 'REG=%s WAIT=%s PIN=%s/%s/%s RETRY=%s/%s B=%s\n' "$REGISTERED" "$WAITING" "$TSP_PINS" "$IO_PINS" "$AVDD_PINS" "$REPROBE_STATE" "$REPROBE_EXIT" "$REPROBE_BOUND" > "$RUN/.touch-irq-details.next"
            continue
        fi
        STATUS=$(cat "$device/ramroot_status" 2>/dev/null)
        if [ -z "$STATUS" ]; then
            STAGE=probe-status-unreadable
            printf 'unreadable\n' >> "$RUN/.touch-clients.next"
            continue
        fi
        printf 'readable\n' >> "$RUN/.touch-clients.next"
        printf '%s %.2048s\n' "$NAME" "$STATUS" >> "$RUN/.touch-driver-status.next"
        IRQ= MODE=? RAIL=? ENABLED=? PRESSES=? ERRORS=? PROBED=
        GPIO=? ENTERS=? GATES=? READS=? READ_ERRORS=? LAST_RET=? CODE=? LENGTH=? COORD=? SHORT=?
        for value in $STATUS; do
            case "$value" in
                ready=1) PROBED=yes ;;
                irq=*) IRQ=${value#*=} ;;
                mode=*) MODE=${value#*=} ;;
                rail=*) RAIL=${value#*=} ;;
                enabled=*) ENABLED=${value#*=} ;;
                presses=*) PRESSES=${value#*=} ;;
                i2c_errors=*) ERRORS=${value#*=} ;;
                gpio=*) GPIO=${value#*=} ;;
                irq_entries=*) ENTERS=${value#*=} ;;
                irq_gate_rejects=*) GATES=${value#*=} ;;
                irq_reads=*) READS=${value#*=} ;;
                irq_read_errors=*) READ_ERRORS=${value#*=} ;;
                irq_last_ret=*) LAST_RET=${value#*=} ;;
                irq_last_code=*) CODE=${value#*=} ;;
                irq_last_len=*) LENGTH=${value#*=} ;;
                coord_packets=*) COORD=${value#*=} ;;
                irq_short_packets=*) SHORT=${value#*=} ;;
            esac
        done
        printf 'FW=%s rail=%s on=%s presses=%s I2Cerr=%s\n' "$MODE" "$RAIL" "$ENABLED" "$PRESSES" "$ERRORS" > "$RUN/.touch-details.next"
        printf 'IRQ=%s G=%s code=%s len=%s ret=%s in=%s gate=%s rd=%s err=%s co=%s bad=%s\n' "${IRQ:-?}" "$GPIO" "$CODE" "$LENGTH" "$LAST_RET" "$ENTERS" "$GATES" "$READS" "$READ_ERRORS" "$COORD" "$SHORT" > "$RUN/.touch-irq-details.next"
        case "$IRQ" in
            ''|*[!0-9]*) ;;
            *) grep -E "^[[:space:]]*$IRQ:" "$PROC/interrupts" > "$RUN/.touch-irq.next" 2>/dev/null ;;
        esac
        STAGE=probe-not-ready
        [ "$PROBED" = yes ] || continue
        : > "$RUN/.touch-blocker.next"
        STAGE=evdev-pending
        printf 'Touch probed %s; waiting for evdev\n' "$NAME" > "$RUN/.touch-hardware.next"
        for event in "$device"/input/input*/event*; do
            [ -d "$event" ] || continue
            EVENT=${event##*/}
            NUMBER=${EVENT#event}
            case "$NUMBER" in ''|*[!0-9]*) continue ;; esac
            printf '%s\n' "$EVENT" >> "$RUN/.touch-ready-events.next"
            READY=yes
        done
        if [ "$READY" = yes ]; then
            STAGE=evdev-ready
            printf 'state=ready client=%s driver_registered=%s initstate=%s\n' "$NAME" "$REGISTERED" "$MODULE_INITSTATE" > "$RUN/.touch-module-state.next"
            printf 'TOUCH READY %s; opening evdev\n' "$NAME" > "$RUN/.touch-hardware.next"
            printf 'ready=1\n' > "$RUN/.touch-scan-ready.next"
            break
        fi
    done
    printf 'stage=%s client=%s\n' "$STAGE" "${CLIENT:-none}" > "$RUN/.touch-stage.next"

    # Prefer actual errors to later routine info; always provide a readable
    # fallback so a silent probe never leaves the UI's initial waiting text.
    grep -Ei 'A54X_TOUCH.*ret=-|unknown symbol|invalid module|cannot get.*clock|failed.*(regulator|bare data|detect protocol|application firmware)|firmware unavailable|Unable to request.*irq' "$RUN/.kernel-all.next" | tail -n 1 > "$RUN/.touch-probe-tail.next"
    PROBE_ERROR=
    [ ! -s "$RUN/.touch-probe-tail.next" ] || PROBE_ERROR=yes
    if [ ! -s "$RUN/.touch-probe-tail.next" ]; then
        grep -Ei 'A54X_TOUCH|synaptics|sec_input|tsp|probe.*fail|regulator' "$RUN/.kernel-all.next" | tail -n 1 > "$RUN/.touch-probe-tail.next"
    fi
    if [ ! -s "$RUN/.touch-probe-tail.next" ]; then
        printf 'No touch log yet; stage=%s dmesg_exit=%s\n' "$STAGE" "$DMESG_RESULT" > "$RUN/.touch-probe-tail.next"
    fi
    if [ -s "$RUN/.touch-blocker.next" ] && { [ "$BLOCKER_CONCRETE" = yes ] || [ "$PROBE_ERROR" != yes ]; }; then
        # The existing header displays this file without requiring input.
        # Prefer the concrete pre-probe reason over unrelated regulator logs.
        head -n 1 "$RUN/.touch-blocker.next" > "$RUN/.touch-probe-tail.next"
    fi
    FAILURE_SUMMARY= FAILURE_OUTPUT= FAILURE_KERNEL=
    if [ -r "$RUN/module-failure" ]; then
        # One atomically published snapshot keeps the module name, captured
        # insmod output and module-specific kernel rejection together.
        {
            IFS= read -r FAILURE_SUMMARY
            IFS= read -r FAILURE_OUTPUT
            IFS= read -r FAILURE_KERNEL
        } < "$RUN/module-failure"
    fi
    TOUCH_FAILURE=no
    case "$FAILURE_SUMMARY" in 'FAIL synaptics_ts.ko '*) TOUCH_FAILURE=yes ;; esac
    # Other modules retain their own loader checkpoint/failure records. Their
    # rejection does not establish that touch insertion was attempted or failed.
    if [ "$TOUCH_FAILURE" = yes ] && [ "$READY" != yes ] && [ "$MODULE_LIFECYCLE" != loading ]; then
        FAILURE_SHORT=$FAILURE_OUTPUT
        case "$FAILURE_SHORT" in *': '*) FAILURE_SHORT=${FAILURE_SHORT##*: } ;; esac
        printf '%.112s\n' "$FAILURE_SUMMARY" > "$RUN/.touch-hardware.next"
        printf 'insmod: %.100s\n' "$FAILURE_SHORT" > "$RUN/.touch-details.next"
        printf '%.240s\n' "${FAILURE_KERNEL:-$FAILURE_SHORT}" > "$RUN/.touch-probe-tail.next"
    fi
    # A later unrelated failure must not replace this module's own errno.
    if [ "$MODULE_LIFECYCLE" = insertion-failed ] && [ "$READY" != yes ]; then
        printf '%.192s\n' "$MODULE_MESSAGE" > "$RUN/.touch-hardware.next"
        printf 'syscall=%.32s errno=%.32s result=%.32s exit=%.32s\n' \
            "$INSERT_SYSCALL" "$INSERT_ERRNO" "$INSERT_RESULT" "$INSERT_EXIT" > "$RUN/.touch-details.next"
        head -n 3 "$ATTEMPT.output" 2>/dev/null |
            while IFS= read -r excerpt; do printf '%.240s\n' "$excerpt"; done > "$RUN/.touch-probe-tail.next"
        if [ ! -s "$RUN/.touch-probe-tail.next" ]; then
            printf '%.192s\n' "$MODULE_MESSAGE" > "$RUN/.touch-probe-tail.next"
        fi
    fi
    if [ -r "$SYS/kernel/debug/devices_deferred" ]; then
        head -n 24 "$SYS/kernel/debug/devices_deferred" > "$RUN/.devices-deferred.log.next"
    else
        printf 'Deferred-device debugfs unavailable\n' > "$RUN/.devices-deferred.log.next"
    fi
    LOADER=$(head -n 1 "$RUN/module-status" 2>/dev/null)
    printf '%.112s\n' "${LOADER:-Module loader status not published yet}" > "$RUN/.touch-loader-progress.next"
    tail -n 4 "$RUN/modules.log" >> "$RUN/.touch-loader-progress.next" 2>/dev/null
    printf 'uptime=%s dmesg_exit=%s stage=%s\n' "$UPTIME" "$DMESG_RESULT" "$STAGE" > "$RUN/.touch-monitor-state.next"
    printf '%s\n' "$UPTIME" > "$RUN/.touch-monitor-heartbeat.next"
    {
        cat "$RUN/.touch-monitor-state.next" "$RUN/.touch-providers.next" "$RUN/.touch-stage.next" "$RUN/.touch-clients.next"
        printf '\nActual touch module lifecycle:\n'
        cat "$RUN/.touch-module-state.next"
        printf '\nPreserved touch insertion result/output:\n'
        head -n 6 "$ATTEMPT.result" 2>/dev/null |
            while IFS= read -r excerpt; do printf '%.512s\n' "$excerpt"; done
        head -n 6 "$ATTEMPT.output" 2>/dev/null |
            while IFS= read -r excerpt; do printf '%.512s\n' "$excerpt"; done
        printf '\nLoader phase/module and separate wait observation:\n'
        head -n 1 "$RUN/module-stage" 2>/dev/null
        head -n 1 "$RUN/module-wait" 2>/dev/null
        printf '\nTouch binding and exact deferred reason:\n'
        cat "$RUN/.touch-bind-details.next" "$RUN/.touch-deferred-reason.next" "$RUN/.touch-blocker.next"
        printf '\nActual device-link suppliers:\n'
        cat "$RUN/.touch-supplier-details.next"
        printf '\nOne-time normal-core reprobe observation:\n'
        head -n 2 "$RUN/touch-probe-attempt" 2>/dev/null
        printf '\nReal display-rail consumer:\n'
        cat "$RUN/display-details" "$RUN/display-hold-ready"
        printf '\nActual post-probe status:\n'
        cat "$RUN/.touch-driver-status.next"
        printf '\nActual interrupt row:\n'
        cat "$RUN/.touch-irq.next"
        printf '\nLoader progress:\n'
        cat "$RUN/.touch-loader-progress.next"
        printf '\nModule failures:\n'
        cat "$RUN/module-failure" 2>/dev/null
        tail -n 12 "$RUN/module-errors" 2>/dev/null
        printf '\nDeferred devices (first 24):\n'
        cat "$RUN/.devices-deferred.log.next"
        printf '\nLatest relevant kernel message:\n'
        cat "$RUN/.touch-probe-tail.next"
        if [ "$DMESG_RESULT" != 0 ]; then
            printf '\nDmesg failure:\n'
            head -n 2 "$RUN/.dmesg-error.next"
        fi
    } > "$RUN/.touch-evidence.log.next"

    # Never expose a half-written allowlist. Revoke a changed old snapshot
    # first, then publish the complete allowlist and finally its ready gate.
    OLD_EVENTS=$(cat "$RUN/touch-ready-events" 2>/dev/null)
    NEXT_EVENTS=$(cat "$RUN/.touch-ready-events.next")
    if [ "$READY" != yes ] || [ "$OLD_EVENTS" != "$NEXT_EVENTS" ]; then
        printf 'waiting\n' > "$RUN/.touch-revoke.next"
        "$PUBLISH" --publish "$RUN/.touch-revoke.next" "$RUN/touch-scan-ready" || exit 1
    fi
    for name in kernel-live.log touch-driver-status touch-irq touch-details touch-hardware touch-stage touch-providers touch-clients touch-bind-details touch-deferred-reason touch-supplier-details touch-blocker touch-module-state touch-probe-tail devices-deferred.log touch-loader-progress touch-monitor-state touch-evidence.log touch-irq-details touch-ready-events touch-scan-ready touch-monitor-heartbeat; do
        publish "$name" || exit 1
    done
    [ "${A54X_DIAG_ONCE:-0}" != 1 ] || exit 0
    sleep 1
done
