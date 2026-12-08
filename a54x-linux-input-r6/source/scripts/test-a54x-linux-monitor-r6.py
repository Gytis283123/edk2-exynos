#!/usr/bin/env python3
"""Run the real monitor against synthetic sysfs, including packaged BusyBox.

The ARM shell and applets are emulated when qemu-user is installed. No phone,
controller, interrupt, regulator, or physical touch is emulated or claimed.
"""
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import tempfile

from verify1382 import newc

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / 'out-a54x-linux-input-r6'
MONITOR = ROOT / 'edk2-exynos/tools/linux-init/touch-monitor-input-r6.sh'
# R6 preserves the baseline CPIO's BusyBox byte-for-byte. The editable root/
# tree contains a different build, so exercise the inherited release binary.
BUSYBOX = ROOT / 'out-v1382-linux/busybox'


def executable(path, content):
    path.write_text(content)
    path.chmod(0o755)
    return path


def suite(mode, qemu):
    checks = []
    with tempfile.TemporaryDirectory(prefix='a54x-monitor-r6-') as temporary:
        sandbox = Path(temporary)
        run, sys, proc, binaries = (sandbox / name for name in ('run', 'sys', 'proc', 'bin'))
        for path in (run, sys, proc, binaries):
            path.mkdir()
        (proc / 'interrupts').write_text('           CPU0       CPU1\n')
        (proc / 'uptime').write_text('42.75 11.00\n')
        log = sandbox / 'dmesg.log'
        log.write_text('')
        trace = sandbox / 'publish.jsonl'
        applets = sandbox / 'applets.log'
        fake_dmesg = executable(sandbox / 'dmesg',
            '#!/bin/sh\n'
            'if [ "${A54X_DMESG_FAIL:-0}" = 1 ]; then\n'
            '  printf "dmesg: permission denied\\n" >&2; exit 13\n'
            'fi\nexec cat "$A54X_DMESG_LOG"\n')
        publisher = executable(sandbox / 'publish', r'''#!/usr/bin/python3
import json, os, pathlib, sys
assert len(sys.argv) == 4 and sys.argv[1] == '--publish'
source, target = map(pathlib.Path, sys.argv[2:])
assert source.parent == target.parent
assert source.name.startswith('.') and source.name.endswith('.next')
data = source.read_text()
def previous(name):
    path = target.parent / name
    return path.read_text() if path.exists() else None
record = {'target': target.name, 'data': data,
          'events': previous('touch-ready-events'),
          'gate': previous('touch-scan-ready'),
          'hardware': previous('touch-hardware'),
          'details': previous('touch-details')}
with open(os.environ['A54X_PUBLISH_TRACE'], 'a') as output:
    output.write(json.dumps(record) + '\n')
if target.name == os.environ.get('A54X_PUBLISH_FAIL'):
    sys.exit(71)
if target.name == 'touch-scan-ready' and data == 'ready=1\n':
    assert record['events'] and record['events'].startswith('\n')
    assert record['events'].endswith('\n')
    assert len(record['events']) > 1
os.replace(source, target)
''')
        # Restrict PATH so an emulated shell cannot accidentally execute GNU
        # head/tail/grep and hide a bug in the actual initramfs applet subset.
        for applet in ('head', 'tail', 'cat', 'grep', 'sleep'):
            if mode == 'packaged_busybox_qemu':
                command = [qemu, str(BUSYBOX), applet]
            else:
                command = [shutil.which(applet)]
            assert all(command), command
            executable(binaries / applet,
                '#!/bin/sh\n'
                f'printf "%s\\n" {shlex.quote(applet)} >> "$A54X_APPLET_TRACE"\n'
                + ('case "$1" in -[0-9]*) exit 98 ;; esac\n'
                   if mode == 'native_strict_applets' and applet in ('head', 'tail') else '')
                + 'exec ' + ' '.join(map(shlex.quote, command)) + ' "$@"\n')
        shell = [qemu, str(BUSYBOX), 'sh'] if mode == 'packaged_busybox_qemu' else ['/bin/sh']
        env = dict(os.environ, A54X_RUN=str(run), A54X_SYS=str(sys),
                   A54X_PROC=str(proc), A54X_DMESG=str(fake_dmesg),
                   A54X_DMESG_LOG=str(log), A54X_PUBLISH=str(publisher),
                   A54X_PUBLISH_TRACE=str(trace), A54X_APPLET_TRACE=str(applets),
                   A54X_DIAG_ONCE='1', LC_ALL='C', PATH=str(binaries))

        def text(name):
            return (run / name).read_text()

        def records():
            return [json.loads(line) for line in trace.read_text().splitlines()]

        def invoke(fail=False):
            trace.write_text('')
            result = subprocess.run(shell + [str(MONITOR)], env=env,
                                    stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                    text=True, timeout=60)
            assert (result.returncode != 0) if fail else (result.returncode == 0), (
                f'{mode}: monitor exited {result.returncode}: {result.stdout}\n{result.stderr}')
            return result

        def not_ready():
            assert text('touch-scan-ready') == 'waiting\n'
            assert text('touch-ready-events') == '\n'

        # A fresh snapshot must revoke the previous boot's ready/event files.
        (run / 'touch-scan-ready').write_text('ready=1\n')
        (run / 'touch-ready-events').write_text('\nevent99\n')
        (run / 'touch-hardware').write_text('previous hardware\n')
        (run / 'touch-details').write_text('previous details\n')
        invoke()
        not_ready()
        assert text('touch-hardware') == 'Touch not attempted; loader unknown none\n'
        assert 'state=not-attempted' in text('touch-module-state')
        assert text('touch-details') == 'GPIO=missing CLK=unbound HSI2C=unbound\n'
        assert text('touch-driver-status') == text('touch-irq') == ''
        assert text('touch-stage') == 'stage=client-not-created client=none\n'
        assert 'No touch log yet; stage=client-not-created dmesg_exit=0' in text('touch-probe-tail')
        assert 'Module loader status not published yet' in text('touch-loader-progress')
        assert text('touch-monitor-heartbeat') == '42.75\n'
        assert 'dmesg_exit=0 stage=client-not-created' in text('touch-monitor-state')
        assert text('display-hold-ready') == 'waiting\n'
        assert text('display-details') == 'DISPLAY rail consumer: waiting for real status\n'
        first = records()[0]
        assert first['hardware'] == 'previous hardware\n'
        assert first['details'] == 'previous details\n'
        checks.append('missing_providers_client_and_logs_publish_readable_diagnostics_and_revoke_stale_ready')
        checks.append('displayed_files_remain_intact_until_atomic_publisher_runs')

        display_status = sys / 'bus/platform/devices/a54x-boot-display/ramroot_status'
        display_status.parent.mkdir(parents=True)
        for observed in ('held=0 enabled=1\n', 'held=1 enabled=0\n',
                         'held=1 enabled=-22\n', 'held=0 enabled=0\n'):
            display_status.write_text(observed)
            invoke()
            assert text('display-hold-ready') == 'waiting\n'
            assert text('display-details') == 'DISPLAY ' + observed
        checks.append('display_gate_requires_successful_real_consumer_hold_and_positive_enabled_state')
        display_status.write_text('held=1 enabled=1\n')
        invoke()
        assert text('display-hold-ready') == 'ready=1\n'
        assert text('display-details') == 'DISPLAY held=1 enabled=1\n'
        publications = records()
        details_index = next(i for i, row in enumerate(publications) if row['target'] == 'display-details')
        ready_index = next(i for i, row in enumerate(publications) if row['target'] == 'display-hold-ready')
        assert details_index < ready_index
        assert 'DISPLAY held=1 enabled=1' in text('touch-evidence.log')
        checks.append('actual_enabled_display_hold_is_atomically_published_before_loader_ready_gate')
        display_status.write_text('held=1 enabled=0\n')
        invoke()
        assert text('display-hold-ready') == 'waiting\n'
        display_status.unlink()
        invoke()
        assert text('display-hold-ready') == 'waiting\n'
        assert 'waiting for real status' in text('display-details')
        checks.append('disabled_or_removed_display_consumer_revokes_previous_ready_gate')

        (sys / 'module/pinctrl_samsung_core').mkdir(parents=True)
        clock = sys / 'bus/platform/drivers/s5e8835_clock/13000000.clock/of_node'
        clock.mkdir(parents=True)
        (clock / 'compatible').write_bytes(b'samsung,s5e8835-clock\0')
        unrelated_host = sys / 'bus/platform/drivers/exynos5-hsi2c/11200000.hsi2c/of_node'
        unrelated_host.mkdir(parents=True)
        (unrelated_host / 'compatible').write_bytes(b'samsung,exynos5-hsi2c\0')
        invoke()
        assert 'HSI2C=unbound' in text('touch-providers')
        assert '11200000.hsi2c' in text('touch-providers')
        checks.append('another_bound_i2c_adapter_cannot_hide_missing_actual_touch_host')
        host = sys / 'bus/platform/drivers/exynos5-hsi2c/11520000.hsi2c/of_node'
        host.mkdir(parents=True)
        (host / 'compatible').write_bytes(b'samsung,exynos5-hsi2c\0')
        device = sys / 'bus/i2c/devices/17-004b'
        (device / 'of_node').mkdir(parents=True)
        (device / 'of_node/compatible').write_bytes(
            b'synaptics,synaptics_ts\0vendor,secondary-compatible\0')
        events = [device / 'input/input37' / event for event in ('event53', 'event97')]
        for event in events:
            event.mkdir(parents=True)
        (device / 'input/input37/eventnotnumber').mkdir()
        invoke()
        not_ready()
        assert '17-004b: Touch not attempted; loader unknown none' in text('touch-hardware')
        assert 'Touch not attempted' in text('touch-probe-tail')
        assert 'driver_registered=no' in text('touch-bind-details')
        checks.append('client_without_attempt_is_not_misreported_as_insertion_failure')
        (run / 'module-stage').write_text('phase=before-insmod module=cmupmucal.ko uptime=42.75 11.00\n')
        (run / 'module-wait').write_text('phase=insmod module=cmupmucal.ko elapsed=812 limit=none state=waiting\n')
        invoke()
        assert 'Touch not attempted; loader before-insmod cmupmucal.ko' in text('touch-hardware')
        assert 'loader_phase=before-insmod loader_module=cmupmucal.ko' in text('touch-module-state')
        assert 'elapsed=812 limit=none state=waiting' in text('touch-evidence.log')
        checks.append('untouched_touch_module_reports_actual_prior_loader_module_instead_of_failure')

        attempts = run / 'module-attempts'
        attempts.mkdir()
        started = attempts / 'synaptics_ts.ko.started'
        before = attempts / 'synaptics_ts.ko.before'
        insertion_output = attempts / 'synaptics_ts.ko.output'
        insertion_result = attempts / 'synaptics_ts.ko.result'
        started.mkdir()
        before.write_text('phase=before-insmod module=synaptics_ts.ko uptime=100.00\n')
        (run / 'module-stage').write_text('phase=before-insmod module=synaptics_ts.ko uptime=100.00\n')
        # Even a preliminary finit_module rejection is not final until the
        # helper returns: init_module may be its intentional ENOSYS fallback.
        insertion_output.write_text('MODULE_INSERT syscall=finit_module errno=38 result=failure\n')
        (run / 'module-failure').write_text('FAIL unrelated.ko exit=1\nunrelated dependency rejected\n')
        invoke()
        assert 'state=loading' in text('touch-module-state')
        assert 'attempt_returned=no' in text('touch-module-state')
        assert 'loading/registration in progress' in text('touch-hardware')
        assert 'insertion failed' not in text('touch-hardware')
        assert 'unrelated dependency rejected' not in text('touch-hardware')
        (run / 'module-failure').unlink()
        checks.append('started_attempt_without_return_remains_loading_even_with_preliminary_helper_output')

        module_initstate = sys / 'module/synaptics_ts/initstate'
        module_initstate.parent.mkdir(parents=True)
        module_initstate.write_text('coming\n')
        started.rmdir()
        before.unlink()
        invoke()
        assert 'state=loading initstate=coming' in text('touch-module-state')
        assert 'loading/registration in progress; init=coming' in text('touch-hardware')
        assert 'attempt_started=no' in text('touch-module-state')
        module_initstate.unlink()
        module_initstate.parent.rmdir()
        started.mkdir()
        before.write_text('phase=before-insmod module=synaptics_ts.ko uptime=100.00\n')
        checks.append('actual_kernel_coming_state_is_registration_in_progress')

        insertion_result.write_text('shell_exit=1\nMODULE_INSERT syscall=finit_module errno=8 result=failure\n')
        insertion_output.write_text('MODULE_INSERT syscall=finit_module errno=8 result=failure\n')
        (run / 'module-failure').write_text('FAIL unrelated.ko exit=1\nstale unrelated error\n')
        invoke()
        assert 'state=insertion-failed' in text('touch-module-state')
        assert text('touch-hardware') == 'Touch insertion failed: finit_module errno=8 exit=1\n'
        assert text('touch-details') == 'syscall=finit_module errno=8 result=failure exit=1\n'
        assert text('touch-probe-tail') == insertion_output.read_text()
        assert 'errno=8' in text('touch-evidence.log')
        insertion_output.write_text('MODULE_INSERT syscall=finit_module errno=2 result=failure\n' + 'x' * 5000 + '\n')
        insertion_result.write_text('shell_exit=1\nMODULE_INSERT syscall=finit_module errno=2 result=failure\n')
        invoke()
        assert 'errno=2' in text('touch-hardware')
        assert len(text('touch-probe-tail')) <= 3 * 241
        assert len(text('touch-evidence.log')) < 8192
        (run / 'module-failure').unlink()
        checks.append('final_insertion_errno_overrides_unrelated_failure_and_preserved_excerpts_are_bounded')

        insertion_result.write_text('shell_exit=0\nMODULE_INSERT syscall=finit_module errno=38 result=failure\n'
                                    'MODULE_INSERT syscall=init_module errno=0 result=success\n')
        insertion_output.write_text(insertion_result.read_text())
        invoke()
        assert 'state=insertion-complete-no-driver' in text('touch-module-state')
        assert 'syscall=init_module errno=0 result=success' in text('touch-module-state')
        assert 'insertion failed' not in text('touch-hardware')
        checks.append('enosys_fallback_uses_final_init_module_result_and_does_not_claim_registration')
        for path in (before, insertion_output, insertion_result):
            path.unlink()
        started.rmdir()
        (run / 'module-stage').unlink()
        (run / 'module-wait').unlink()

        driver = sys / 'bus/i2c/drivers/synaptics_ts'
        driver.mkdir(parents=True)
        (sys / 'bus/i2c/drivers_autoprobe').write_text('1\n')
        invoke()
        assert 'state=registered-unbound' in text('touch-module-state')
        assert 'pinctrl11850000 unbound; touch IRQ provider' in text('touch-probe-tail')
        assert 'pinctrl11850000=unbound' in text('touch-bind-details')
        # A loaded pinctrl module and working display GPIO provider do not
        # prove that the separate touch-IRQ or IO GPIO providers bound.
        for address in ('10040000', '11850000', '11430000'):
            binding = sys / f'bus/platform/drivers/samsung-pinctrl/{address}.pinctrl/of_node'
            binding.mkdir(parents=True)
            (binding / 'compatible').write_bytes(b'samsung,s5e8835-pinctrl\0')
            if address == '10040000':
                invoke()
                assert 'pinctrl11850000 unbound' in text('touch-probe-tail')
            elif address == '11850000':
                invoke()
                assert 'pinctrl11430000 unbound' in text('touch-probe-tail')
        invoke()
        assert '17-004b: probe pending; no deferred reason available' in text('touch-hardware')
        assert 'pinctrl11850000=bound' in text('touch-bind-details')
        assert text('touch-details') == 'GPIO=loaded CLK=bound HSI2C=bound\n'
        assert '11520000.hsi2c' in text('touch-providers')
        assert 'client=17-004b driver=none status=absent' in text('touch-clients')
        checks.append('actual_gpio_clock_i2c_bindings_and_dynamic_client_are_reported')
        checks.append('nul_dt_compatible_and_early_evdev_nodes_do_not_bypass_post_probe_gate')
        checks.append('required_touch_irq_io_and_avdd_pinctrl_bindings_are_individually_observed')
        checks.append('registered_driver_without_ready_client_is_registered_unbound')

        deferred = sys / 'kernel/debug/devices_deferred'
        deferred.parent.mkdir(parents=True, exist_ok=True)
        deferred_reason = 'supplier fixed-regulator.1 not ready'
        deferred.write_text(''.join(f'device{n} waiting for supplier\n' for n in range(50)) +
                            '17-004bx wrong prefix must not match\n' +
                            '17-004b\t' + deferred_reason + '\n')
        (device / 'waiting_for_supplier').write_text('0\n')
        invoke()
        assert text('touch-deferred-reason') == '17-004b ' + deferred_reason + '\n'
        assert text('touch-probe-tail') == '17-004b: ' + deferred_reason + '\n'
        assert text('touch-hardware') == '17-004b: ' + deferred_reason + '\n'
        assert len(text('devices-deferred.log').splitlines()) == 24
        assert '17-004b' not in text('devices-deferred.log')
        assert deferred_reason in text('touch-evidence.log')
        assert text('touch-scan-ready') == 'waiting\n'
        checks.append('exact_client_deferred_reason_beyond_first_24_rows_is_visible_without_touch')

        deferred.write_text('17-004bx not the client\n')
        (device / 'waiting_for_supplier').write_text('1\n')
        invoke()
        assert not text('touch-deferred-reason')
        assert 'waiting for unresolved supplier' in text('touch-probe-tail')
        checks.append('exact_deferred_name_matching_and_unresolved_fwnode_supplier_are_distinguished')

        (device / 'waiting_for_supplier').write_text('0\n')
        link = device / 'supplier:platform:fixed-regulator.1'
        link.mkdir()
        (link / 'status').write_text('dormant\n')
        (link / 'sync_state_only').write_text('0\n')
        supplier = sys / 'bus/platform/devices/fixed-regulator.1'
        supplier.mkdir(parents=True)
        (link / 'supplier').symlink_to(supplier, target_is_directory=True)
        (link / 'driver').mkdir()  # A decoy at the wrong sysfs level.
        invoke()
        assert 'platform:fixed-regulator.1 dormant driver=none' in text('touch-probe-tail')
        assert 'waiting_for_supplier=0' in text('touch-bind-details')
        assert 'sync_state_only=0 driver=none' in text('touch-supplier-details')
        # The device-link object's driver is not the supplier driver's proof.
        (supplier / 'driver').mkdir()
        (supplier / 'uevent').write_text('DRIVER=reg-fixed-voltage\n')
        invoke()
        assert 'driver=reg-fixed-voltage' in text('touch-supplier-details')
        checks.append('dormant_enforced_device_link_blocks_even_with_waiting_for_supplier_zero')
        checks.append('supplier_driver_observation_follows_actual_link_supplier_device')

        (link / 'sync_state_only').write_text('1\n')
        invoke()
        assert 'dormant' in text('touch-supplier-details')
        assert 'dormant' not in text('touch-probe-tail')
        (link / 'sync_state_only').unlink()
        invoke()
        assert 'dormant' not in text('touch-probe-tail')
        (link / 'sync_state_only').write_text('0\n')
        (link / 'status').write_text('available\n')
        invoke()
        assert 'probe pending; no deferred reason available' in text('touch-probe-tail')
        checks.append('sync_only_unknown_flags_and_available_links_are_never_claimed_as_supplier_blockers')

        (run / 'touch-probe-attempt').write_text(
            'state=still-unbound client=17-004b write_exit=0 bound=0 ready=0\n')
        invoke()
        assert 'RETRY=still-unbound/0 B=0' in text('touch-irq-details')
        assert len(text('touch-irq-details').strip()) <= 112
        assert 'state=still-unbound client=17-004b write_exit=0' in text('touch-evidence.log')
        assert text('touch-scan-ready') == 'waiting\n'
        checks.append('successful_reprobe_write_without_binding_stays_not_ready_and_visible')

        failure = '[2] A54X_TOUCH stage=regulator ret=-517 supply=tsp_avdd_ldo'
        log.write_text(failure + '\n')
        invoke()
        assert text('touch-probe-tail') == failure + '\n'
        deferred.write_text('17-004b\n')
        invoke()
        assert 'deferred; reason unavailable' in text('touch-deferred-reason')
        assert text('touch-probe-tail') == failure + '\n'
        log.write_text('')
        invoke()
        assert 'deferred; reason unavailable' in text('touch-probe-tail')
        deferred.write_text('')
        checks.append('actual_driver_failure_survives_generic_or_reasonless_preprobe_fallback')

        load_failure = run / 'module-failure'
        load_failure.write_text('FAIL synaptics_ts.ko exit=1\n'
                                "insmod: cannot insert '/lib/modules/synaptics_ts.ko': Unknown symbol in module\n"
                                '[42] synaptics_ts: Unknown symbol example_missing_symbol (err -2)\n')
        invoke()
        not_ready()
        assert text('touch-hardware') == 'FAIL synaptics_ts.ko exit=1\n'
        assert text('touch-details') == 'insmod: Unknown symbol in module\n'
        assert text('touch-probe-tail') == '[42] synaptics_ts: Unknown symbol example_missing_symbol (err -2)\n'
        assert 'FAIL synaptics_ts.ko exit=1' in text('touch-evidence.log')
        log.write_text('[43] regulator: routine unrelated status\n')
        invoke()
        assert 'example_missing_symbol' in text('touch-probe-tail')
        load_failure.write_text('FAIL synaptics_ts.ko exit=1\n'
                                "insmod: cannot insert '/lib/modules/synaptics_ts.ko': Exec format error\n")
        invoke()
        assert text('touch-probe-tail') == 'Exec format error\n'
        load_failure.write_text('FAIL synaptics_ts.ko exit=1\n'
                                'insmod exited without an error message\n')
        invoke()
        assert text('touch-probe-tail') == 'insmod exited without an error message\n'
        load_failure.unlink()
        log.write_text('')
        checks.append('persistent_module_rejection_overrides_generic_probe_wait_and_unrelated_later_logs')
        checks.append('module_errno_remains_visible_without_kernel_error_or_video')

        (device / 'driver').mkdir()
        (device / 'uevent').write_text('DRIVER=synaptics_ts\nMODALIAS=of:touchscreen\n')
        invoke()
        not_ready()
        assert 'driver=synaptics_ts status=absent' in text('touch-clients')
        checks.append('driver_binding_alone_is_not_reported_as_successful_probe')

        status = device / 'ramroot_status'
        status.write_text('ready=0 irq=271 mode=00 enabled=0 power=0 rail=0 '
                          'fingers=0 presses=0 i2c_errors=2 resets=0\n')
        invoke()
        not_ready()
        assert '17-004b ready=0' in text('touch-driver-status')
        assert text('touch-details') == 'FW=00 rail=0 on=0 presses=0 I2Cerr=2\n'
        assert 'stage=probe-not-ready' in text('touch-stage')
        checks.append('ready_zero_attribute_does_not_open_evdev')

        ready_status = ('ready=1 irq=271 mode=01 enabled=1 power=1 rail=1 '
                        'fingers=2 presses=19 i2c_errors=7 resets=3 gpio=1 '
                        'irq_entries=31 irq_gate_rejects=2 irq_reads=29 irq_read_errors=1 '
                        'irq_last_ret=0 irq_last_code=11 irq_last_len=16 '
                        'coord_packets=19 irq_short_packets=0\n')
        status.write_text(ready_status)
        irq_line = ' 271:         10          7     GICv3  53 Level synaptics_ts\n'
        (proc / 'interrupts').write_text(
            '           CPU0       CPU1\n' + irq_line +
            ' 272:         99         22     GICv3  54 Level unrelated\n')
        invoke()
        assert text('touch-scan-ready') == 'ready=1\n'
        assert 'state=ready client=17-004b' in text('touch-module-state')
        assert text('touch-ready-events') == '\nevent53\nevent97\n'
        assert text('touch-hardware') == 'TOUCH READY 17-004b; opening evdev\n'
        assert text('touch-driver-status') == '17-004b ' + ready_status
        assert text('touch-details') == 'FW=01 rail=1 on=1 presses=19 I2Cerr=7\n'
        assert text('touch-irq') == irq_line
        assert text('touch-irq-details') == (
            'IRQ=271 G=1 code=11 len=16 ret=0 in=31 gate=2 rd=29 err=1 co=19 bad=0\n')
        published = records()
        event_index = next(i for i, row in enumerate(published) if row['target'] == 'touch-ready-events')
        ready_index = next(i for i, row in enumerate(published)
                           if row['target'] == 'touch-scan-ready' and row['data'] == 'ready=1\n')
        assert event_index < ready_index
        assert published[ready_index]['events'] == '\nevent53\nevent97\n'
        assert published[-1]['target'] == 'touch-monitor-heartbeat'
        checks.append('successful_probe_exposes_real_irq_gpio_decoder_counters_and_dynamic_events_above_63')
        checks.append('atomic_event_allowlist_precedes_ready_gate_and_heartbeat_marks_completed_snapshot')
        load_failure.write_text('FAIL old.ko exit=1\nstale failure\n')
        invoke()
        assert text('touch-hardware') == 'TOUCH READY 17-004b; opening evdev\n'
        assert text('touch-details').startswith('FW=01 ')
        load_failure.unlink()
        checks.append('actual_touch_ready_state_is_not_hidden_by_earlier_module_failure')

        for event in events:
            event.rmdir()
        invoke()
        not_ready()
        assert 'stage=evdev-pending' in text('touch-stage')
        for event in events:
            event.mkdir()
        checks.append('successful_probe_without_valid_event_nodes_stays_pending')

        invoke()
        assert text('touch-scan-ready') == 'ready=1\n'
        status.write_text(ready_status.replace('ready=1', 'ready=0', 1))
        invoke()
        not_ready()
        status.write_text(ready_status)
        checks.append('lost_post_probe_readiness_revokes_previous_event_allowlist')

        unrelated = sys / 'bus/i2c/devices/4-004b'
        (unrelated / 'of_node').mkdir(parents=True)
        (unrelated / 'of_node/compatible').write_bytes(b'vendor,unrelated-device\0')
        (unrelated / 'input/input2/event1').mkdir(parents=True)
        (unrelated / 'ramroot_status').write_text(ready_status)
        status.write_text(ready_status.replace('ready=1', 'ready=0', 1))
        invoke()
        not_ready()
        assert '4-004b' not in text('touch-driver-status')
        status.write_text(ready_status)
        checks.append('unrelated_fixed_bus_address_cannot_supply_readiness')

        (device / 'of_node/compatible').write_bytes(
            b'vendor,primary\0synaptics,synaptics_ts\0')
        (device / 'modalias').write_text('of:NtouchscreenT(null)Cvendor,primaryCsynaptics,synaptics_ts\n')
        invoke()
        assert text('touch-ready-events') == '\nevent53\nevent97\n'
        checks.append('text_modalias_supports_secondary_nul_compatible_with_tiny_grep')

        failure = '[    2.125] A54X_TOUCH stage=regulator ret=-517 supply=tsp_avdd_ldo'
        log.write_text('[    1.000] synaptics: starting probe\n' + failure + '\n'
                       '[    3.000] synaptics: periodic controller information\n'
                       '[    4.000] sec_input: routine touch status\n')
        invoke()
        assert text('touch-probe-tail') == failure + '\n'
        assert 'routine touch status' in text('kernel-live.log')
        assert text('touch-scan-ready') == 'ready=1\n'
        checks.append('meaningful_deferred_probe_error_survives_later_routine_messages')

        fault = '[    5.000] Oops: first initiating fault'
        log.write_text(fault + '\n' + ''.join(f'[5] Call trace: frame{n}\n' for n in range(20))
                       + ''.join(f'[6] routine line{n}\n' for n in range(200)))
        deferred = sys / 'kernel/debug/devices_deferred'
        deferred.parent.mkdir(parents=True, exist_ok=True)
        deferred.write_text(''.join(f'device{n} waiting for supplier\n' for n in range(50)))
        (run / 'module-status').write_text('LOADING synaptics_ts.ko\n')
        (run / 'modules.log').write_text(''.join(f'loader line{n}\n' for n in range(20)))
        (run / 'module-errors').write_text(''.join(f'failed{n}.ko exit=1\n' for n in range(20)))
        invoke()
        assert text('kernel-first-fault.log').startswith('1:' + fault)
        assert len(text('kernel-first-fault.log').splitlines()) == 12
        assert len(text('kernel-live.log').splitlines()) == 160
        assert len(text('devices-deferred.log').splitlines()) == 24
        assert text('touch-loader-progress') == ('LOADING synaptics_ts.ko\n' +
            ''.join(f'loader line{n}\n' for n in range(16, 20)))
        evidence = text('touch-evidence.log')
        assert 'failed7.ko' not in evidence and 'failed8.ko' in evidence
        assert 'device23 waiting' in evidence and 'device24 waiting' not in evidence
        assert len(evidence) < 8192
        first_fault = text('kernel-first-fault.log')
        log.write_text('[9] Oops: later fault\n')
        invoke()
        assert text('kernel-first-fault.log') == first_fault
        checks.append('first_fault_is_preserved_and_kernel_loader_deferred_failure_evidence_is_bounded')

        env['A54X_DMESG_FAIL'] = '1'
        invoke()
        assert 'dmesg_exit=13' in text('touch-monitor-state')
        assert 'No touch log yet;' in text('touch-probe-tail')
        assert 'dmesg: permission denied' in text('touch-evidence.log')
        assert text('kernel-first-fault.log') == first_fault
        del env['A54X_DMESG_FAIL']
        checks.append('dmesg_failure_has_a_visible_exit_code_and_error_instead_of_silent_waiting')

        # A failed atomic allowlist publication must not leave a ready gate.
        (run / 'touch-ready-events').write_text('\nevent99\n')
        (run / 'touch-scan-ready').write_text('ready=1\n')
        env['A54X_PUBLISH_FAIL'] = 'touch-ready-events'
        result = invoke(fail=True)
        assert 'atomic publish failed for touch-ready-events' in result.stderr
        assert text('touch-scan-ready') == 'waiting\n'
        assert not any(row['target'] == 'touch-monitor-heartbeat' for row in records())
        checks.append('publisher_failure_leaves_touch_not_ready_and_stops_snapshot_heartbeat')

        used_applets = set(applets.read_text().splitlines())
        # BusyBox ash can run its compiled head applet internally; this is
        # still the packaged ARM implementation, never a host PATH fallback.
        expected_wrappers = {'tail', 'grep', 'cat'}
        if mode == 'native_strict_applets':
            expected_wrappers.add('head')
        assert expected_wrappers <= used_applets, used_applets
        # This compatibility control fails on the exact reduced head/tail, so
        # PATH cannot silently substitute the host's permissive GNU applets.
        for applet, old_option in (('head', '-12'), ('tail', '-1')):
            result = subprocess.run(shell + ['-c', f'{applet} {old_option} "$A54X_DMESG_LOG"'],
                                    env=env, text=True, stdout=subprocess.PIPE,
                                    stderr=subprocess.PIPE, timeout=10)
            assert result.returncode != 0, f'{mode}: legacy {applet} unexpectedly accepted'
            result = subprocess.run(shell + ['-c', f'{applet} -n 1 "$A54X_DMESG_LOG"'],
                                    env=env, text=True, stdout=subprocess.PIPE,
                                    stderr=subprocess.PIPE, timeout=10)
            assert result.returncode == 0, (mode, applet, result.stderr)
            assert result.stdout == '[9] Oops: later fault\n'
        checks.append('restricted_path_executes_required_applets_and_rejects_legacy_head_tail_control')
    return checks


def main():
    source = MONITOR.read_text()
    assert not re.search(r'\b(?:head|tail)\s+-\d', source)
    subprocess.run(['/bin/sh', '-n', str(MONITOR)], check=True)
    qemu = shutil.which('qemu-aarch64')
    assert qemu, 'qemu-aarch64 is required to check the packaged shell and applets'
    assert BUSYBOX.read_bytes() == newc(
        (ROOT / 'out-v1382-linux/rootfs.cpio').read_bytes())['bin/busybox'][1], (
            'monitor test BusyBox differs from the inherited initramfs binary')
    modes = ['native_strict_applets', 'packaged_busybox_qemu']
    results = {}
    for mode in modes:
        results[mode] = suite(mode, qemu)
        for check in results[mode]:
            print(f'PASS {mode}: {check}', flush=True)
    OUT.mkdir(exist_ok=True)
    report = {
        'passed': True,
        'test_environment': 'synthetic sysfs/procfs, actual monitor, atomic rename publisher',
        'actual_monitor_script': str(MONITOR),
        'final_monitor_sha256': hashlib.sha256(MONITOR.read_bytes()).hexdigest(),
        'source_sha256': hashlib.sha256(MONITOR.read_bytes()).hexdigest(),
        'checks_by_execution_mode': results,
        'check_count': sum(map(len, results.values())),
        'packaged_busybox_shell_and_applets_emulated': 'packaged_busybox_qemu' in results,
        'busybox_sha256': hashlib.sha256(BUSYBOX.read_bytes()).hexdigest() if BUSYBOX.is_file() else None,
        'busybox_matches_inherited_initramfs': True,
        'phone_boot_or_touch_tested': False,
        'physical_device_validated': False,
    }
    (OUT / 'monitor-host-tests.json').write_text(json.dumps(report, indent=2) + '\n')


if __name__ == '__main__':
    main()
