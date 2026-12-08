#!/usr/bin/env python3
"""Validate the actual R6 loader/helper without inserting any real module.

The shell runs under the exact packaged ARM BusyBox. Sysfs and module outcomes
are isolated fixtures; these tests cannot establish physical phone operation.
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
import threading
import time

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / 'out-a54x-linux-input-r6'
INIT = ROOT / 'edk2-exynos/tools/linux-init'
LOADER = INIT / 'load-input-r6.sh'
BUSYBOX = ROOT / 'out-v1378-linux/busybox'


def run(command, **kwargs):
    return subprocess.run(command, check=True, text=True, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, timeout=40, **kwargs)


def executable(path, source):
    path.write_text(source)
    path.chmod(0o755)
    return path


def read(path):
    try:
        return path.read_text()
    except FileNotFoundError:
        return ''


def wait_for(condition, message, timeout=12):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if condition():
            return
        time.sleep(0.02)
    raise AssertionError(message)


def helper_tests(qemu):
    source = INIT / 'linux-module-insert.c'
    arm = OUT / 'module-insert'
    host = OUT / 'module-insert-host'
    native_test = OUT / 'module-insert-flow-host-tests'
    arm_test = OUT / 'module-insert-flow-arm-tests'
    flags = ['-Os', '-static', '-s', '-Wall', '-Wextra', '-Werror']
    run(['gcc', *flags, str(source), '-o', str(host)])
    run(['aarch64-linux-gnu-gcc', *flags, str(source), '-o', str(arm)])
    for compiler, target in [('gcc', native_test), ('aarch64-linux-gnu-gcc', arm_test)]:
        run([compiler, *flags, str(ROOT / 'scripts/test-a54x-linux-loader-r6.c'), '-o', str(target)])
    native_output = run([str(native_test)]).stdout
    arm_output = run([qemu, str(arm_test)]).stdout
    assert native_output == arm_output
    assert 'syscall=finit_module errno=1 result=failure' in native_output
    assert 'syscall=init_module errno=129 result=failure' in native_output
    actual = []
    with tempfile.TemporaryDirectory(prefix='a54x-helper-r6-') as temporary:
        invalid = Path(temporary) / 'invalid.ko'
        invalid.write_bytes(b'This is deliberately not an ELF kernel module.\n')
        for architecture, command in [('native', [str(host)]), ('arm-qemu', [qemu, str(arm)])]:
            clock = run(command + ['--clock']).stdout.strip()
            assert clock.isdigit()
            elapsed = run(command + ['--elapsed', clock]).stdout.strip()
            assert elapsed.isdigit() and int(elapsed) <= 1
            missing = subprocess.run(command + [str(invalid) + '.absent'], text=True,
                                     capture_output=True, timeout=10)
            assert missing.returncode == 1
            assert missing.stdout == 'MODULE_INSERT syscall=open errno=2 result=failure\n'
            rejection = subprocess.run(command + [str(invalid), 'lcd_id=00800005'], text=True,
                                       capture_output=True, timeout=10)
            assert rejection.returncode == 1
            lines = rejection.stdout.splitlines()
            assert all(re.fullmatch(r'MODULE_INSERT syscall=\w+ errno=\d+ result=failure', line) for line in lines)
            assert lines and lines[0].startswith('MODULE_INSERT syscall=finit_module errno=')
            assert (len(lines) == 1 or
                    (len(lines) == 2 and 'errno=38 ' in lines[0] and
                     lines[1].startswith('MODULE_INSERT syscall=init_module ')))
            actual.append({'architecture': architecture, 'returncode': rejection.returncode,
                           'actual_rejection': lines})
    report = {'passed': True, 'physical_device_tested': False,
              'source_sha256': hashlib.sha256(source.read_bytes()).hexdigest(),
              'arm_binary_sha256': hashlib.sha256(arm.read_bytes()).hexdigest(),
              'binary_sha256': hashlib.sha256(arm.read_bytes()).hexdigest(),
              'arm_binary_bytes': arm.stat().st_size,
              'checks': ['real native and ARM syscall rejection', 'missing file errno=2',
                         'flags=0 and exact lcd_id parameters', 'success and numeric failure records',
                         'no fallback for EPERM EINVAL ENOEXEC EKEYREJECTED ELIBBAD',
                         'ENOSYS-only init_module fallback and bounded fallback image'],
              'actual_syscall_results': actual, 'injected_control_flow_output': native_output}
    (OUT / 'module-insert-tests.json').write_text(json.dumps(report, indent=2) + '\n')
    return report['checks']


class Fixture:
    def __init__(self, base, qemu, modules, gate=3):
        self.base, self.qemu = base, qemu
        self.run, self.proc, self.sys, self.dev, self.modules, binary = [base / name for name in
            ('run', 'proc', 'sys', 'dev', 'modules', 'bin')]
        for path in (self.run, self.proc, self.sys, self.dev, self.modules, binary):
            path.mkdir(parents=True)
        (self.proc / 'uptime').symlink_to('/proc/uptime')
        (self.proc / 'modules').write_text('fixture_modules only\n')
        (self.proc / 'cmdline').write_text('sec_common_fn.lcd_id=00800005\n')
        (self.modules / 'load_order').write_text('\n'.join(modules) + '\n')
        independent = {'pmic_class.ko', 's2mpu16_mfd.ko', 's2mpu15_mfd.ko', 's2mpu15_key_8835.ko'}
        (self.modules / 'touch_load_closure').write_text('\n'.join(name for name in modules if name not in independent) + '\n')
        (self.sys / 'bus/i2c/devices/4-004b').mkdir(parents=True)
        (self.sys / 'bus/i2c/devices/4-004b/modalias').write_text('of:NtouchscreenT(null)Csynaptics,synaptics_ts\n')
        (self.sys / 'bus/i2c/drivers').mkdir(parents=True)
        (self.sys / 'bus/i2c/drivers_probe').write_text('')
        self.calls = base / 'calls.jsonl'
        self.calls.write_text('')
        publisher = executable(base / 'publish', '''#!/usr/bin/python3
import os,sys
assert sys.argv[1] == '--publish'
os.replace(sys.argv[2], sys.argv[3])
''')
        helper = executable(base / 'insert', '''#!/usr/bin/python3
import json,os,pathlib,sys,time
root=pathlib.Path(os.environ['FIXTURE_ROOT'])
name=pathlib.Path(sys.argv[1]).name
expected='LOADING '+name+'\\n'
assert (root/'run/module-visible').read_text()==expected
assert (root/'run/module-status').read_text()==expected
assert 'phase=before-insmod module='+name in (root/'run/module-attempts'/ (name+'.before')).read_text()
with (root/'calls.jsonl').open('a') as out:
    out.write(json.dumps({'name':name,'args':sys.argv[1:]})+'\\n')
if name==os.environ.get('FIXTURE_BLOCK', 'blocked.ko'):
    while not (root/'release').exists(): time.sleep(0.02)
if name=='synaptics_ts.ko':
    (root/'sys/bus/i2c/drivers/synaptics_ts').mkdir(parents=True)
    (root/'sys/module/synaptics_ts').mkdir(parents=True)
error=129 if name==os.environ.get('FIXTURE_FAIL') else 0
print('MODULE_INSERT syscall=finit_module errno='+str(error)+' result='+('failure' if error else 'success'))
sys.exit(1 if error else 0)
''')
        dmesg = executable(base / 'dmesg', '#!/bin/sh\nprintf "fixture kernel checkpoint\\n"\n')
        mdev = executable(base / 'mdev', '#!/bin/sh\nexit 0\n')
        for applet in ('cat', 'tail', 'sleep', 'mkdir', 'grep', 'head'):
            executable(binary / applet, '#!/bin/sh\nexec ' + shlex.quote(qemu) + ' ' +
                       shlex.quote(str(BUSYBOX)) + ' ' + applet + ' "$@"\n')
        self.env = dict(os.environ, PATH=str(binary), A54X_RUN=str(self.run), A54X_PROC=str(self.proc),
                        A54X_SYS=str(self.sys), A54X_DEV=str(self.dev), A54X_MODULES=str(self.modules),
                        A54X_PUBLISH=str(publisher), A54X_INSMOD=str(helper), A54X_DMESG=str(dmesg),
                        A54X_TIMER=str(OUT / 'module-insert-host'),
                        A54X_MDEV=str(mdev), A54X_GATE_SECONDS=str(gate), A54X_SETTLE_SECONDS='0',
                        A54X_DWELL_SECONDS='0', FIXTURE_ROOT=str(base), LC_ALL='C')
        self.process = None
        self.ack_stop = threading.Event()

    def start(self, auto_ack=False):
        self.log = (self.base / 'loader.log').open('w')
        self.process = subprocess.Popen([self.qemu, str(BUSYBOX), 'sh', str(LOADER)],
                                        env=self.env, stdout=self.log, stderr=subprocess.STDOUT)
        if auto_ack:
            def acknowledge():
                while not self.ack_stop.is_set():
                    status = read(self.run / 'module-status')
                    if status.startswith('LOADING ') and read(self.run / 'module-visible') != status:
                        (self.run / '.ack-next').write_text(status)
                        (self.run / '.ack-next').replace(self.run / 'module-visible')
                    time.sleep(0.01)
            self.thread = threading.Thread(target=acknowledge)
            self.thread.start()

    def close(self):
        (self.base / 'release').touch()
        self.ack_stop.set()
        if hasattr(self, 'thread'):
            self.thread.join()
        if self.process and self.process.poll() is None:
            self.process.terminate()
            self.process.wait(timeout=5)
        if hasattr(self, 'log'):
            self.log.close()

    def names(self):
        return [json.loads(line)['name'] for line in read(self.calls).splitlines()]


def loader_tests(qemu):
    checks = []
    run([qemu, str(BUSYBOX), 'sh', '-n', str(LOADER)])
    # The packaged shell has arithmetic disabled. Timing uses the real helper.
    assert '$((' not in LOADER.read_text()
    with tempfile.TemporaryDirectory(prefix='a54x-loader-r6-') as temporary:
        root = Path(temporary)
        for mode in ('display-ready', 'module-visible', 'display-supply'):
            modules = ['a54x_boot_display.ko', 'pinctrl-samsung-core.ko', 'never.ko']
            fixture = Fixture(root / mode, qemu, modules, gate=1)
            if mode != 'display-ready':
                (fixture.run / 'display-ready').touch()
            if mode == 'module-visible':
                (fixture.run / 'module-visible').write_text('LOADING a54x_boot_display.ko\nextra\n')
            if mode == 'display-supply':
                (fixture.run / 'display-hold-ready').write_text('ready=1\nextra\n')
            try:
                fixture.start(auto_ack=mode == 'display-supply')
                assert fixture.process.wait(timeout=20) == 1, read(fixture.base / 'loader.log')
                status = read(fixture.run / 'module-status')
                assert status.startswith('GATE TIMEOUT ' + mode + ' '), (status,
                    read(fixture.base / 'loader.log'), read(fixture.run / 'module-current-output'))
                assert 'state=timeout' in read(fixture.run / 'module-wait')
                assert 'limit=1' in read(fixture.run / 'module-wait')
                assert fixture.names() == (modules[:2] if mode == 'display-supply' else [])
                checks.append(mode + '_deadline_stops_before_later_insertion')
                (OUT / ('loader-' + mode + '-test.log')).write_text(read(fixture.base / 'loader.log'))
            finally:
                fixture.close()

        fixture = Fixture(root / 'production-limit', qemu, [], gate=60)
        del fixture.env['A54X_GATE_SECONDS']
        try:
            fixture.start()
            wait_for(lambda: 'limit=60 state=waiting' in read(fixture.run / 'module-wait'), 'Production deadline not60')
            checks.append('production_gate_limit_is_60_seconds')
        finally:
            fixture.close()

        modules = ['a54x_boot_display.ko', 'pinctrl-samsung-core.ko', 'sec_common_fn.ko',
                   'blocked.ko', 'synaptics_ts.ko', 's2mpu15_key_8835.ko']
        fixture = Fixture(root / 'complete', qemu, modules)
        (fixture.run / 'display-ready').touch()
        (fixture.run / 'display-hold-ready').write_text('ready=1\n')
        fixture.env['FIXTURE_FAIL'] = 's2mpu15_key_8835.ko'
        try:
            fixture.start(auto_ack=True)
            wait_for(lambda: fixture.names() == modules[:4], 'Blocked fixture not reached')
            time.sleep(2.1)
            assert fixture.names() == modules[:4] and fixture.process.poll() is None
            assert read(fixture.run / 'module-status') == 'LOADING blocked.ko\n'
            wait = read(fixture.run / 'module-wait')
            assert 'phase=insmod module=blocked.ko' in wait and 'limit=none state=waiting' in wait
            assert int(re.search(r'elapsed=(\d+)', wait).group(1)) >= 1
            attempt = fixture.run / 'module-attempts/blocked.ko'
            assert Path(str(attempt) + '.before').is_file()
            assert Path(str(attempt) + '.output').is_file()
            assert not Path(str(attempt) + '.result').exists()
            assert not Path(str(attempt) + '.after').exists()
            checks.append('blocked_insertion_keeps_exact_ack_token_reports_elapsed_without_kill_or_retry')
            (fixture.base / 'release').touch()
            assert fixture.process.wait(timeout=30) == 0, read(fixture.base / 'loader.log')
            assert fixture.names() == modules
            rows = [json.loads(line) for line in read(fixture.calls).splitlines()]
            assert rows[2]['args'][-1] == 'lcd_id=00800005'
            for name in modules:
                for suffix in ('before', 'output', 'result', 'after'):
                    assert (fixture.run / 'module-attempts' / (name + '.' + suffix)).is_file()
            rejection = read(fixture.run / 'module-attempts/s2mpu15_key_8835.ko.result')
            assert 'shell_exit=1' in rejection and 'syscall=finit_module errno=129 result=failure' in rejection
            assert read(fixture.run / 'module-first-failure') == 's2mpu15_key_8835.ko exit=1\n'
            assert read(fixture.sys / 'bus/i2c/drivers_probe') == '4-004b\n'
            assert 'state=still-unbound' in read(fixture.run / 'touch-probe-attempt')
            checks.extend(['every_attempt_preserves_before_output_numeric_result_and_after',
                           'lcd_id_parameter_unchanged', 'independent_pmic_failure_does_not_suppress_touch_reprobe'])
            before = {path.name: path.read_bytes() for path in (fixture.run / 'module-attempts').glob('*.*') if path.is_file()}
            # Starting twice must not reinsert or overwrite any recorded attempt.
            second = subprocess.run([qemu, str(BUSYBOX), 'sh', str(LOADER)], env=fixture.env,
                                    capture_output=True, text=True, timeout=15)
            assert second.returncode == 1 and fixture.names() == modules
            assert 'prior insertion attempt' in read(fixture.run / 'module-status')
            assert before == {path.name: path.read_bytes() for path in (fixture.run / 'module-attempts').glob('*.*') if path.is_file()}
            checks.append('second_loader_run_never_reinserts_or_overwrites_prior_attempts')
            (OUT / 'loader-complete-test.log').write_text(read(fixture.base / 'loader.log'))
        finally:
            fixture.close()

        fixture = Fixture(root / 'key-blocked', qemu, ['synaptics_ts.ko', 's2mpu15_key_8835.ko'])
        (fixture.run / 'display-ready').touch()
        fixture.env['FIXTURE_BLOCK'] = 's2mpu15_key_8835.ko'
        try:
            fixture.start(auto_ack=True)
            wait_for(lambda: fixture.names() == ['synaptics_ts.ko', 's2mpu15_key_8835.ko'],
                     'Independent key insertion not reached', timeout=20)
            assert 'state=still-unbound' in read(fixture.run / 'touch-probe-attempt')
            assert read(fixture.sys / 'bus/i2c/drivers_probe') == '4-004b\n'
            time.sleep(1.1)
            assert fixture.process.poll() is None
            assert read(fixture.run / 'module-status') == 'LOADING s2mpu15_key_8835.ko\n'
            (fixture.base / 'release').touch()
            assert fixture.process.wait(timeout=12) == 0
            checks.append('touch_once_reprobe_finishes_before_independent_blocked_key_probe')
        finally:
            fixture.close()

        # A rejected touch provider must still suppress hardware reprobe.
        fixture = Fixture(root / 'touch-error', qemu, ['sec_common_fn.ko', 'synaptics_ts.ko'])
        (fixture.run / 'display-ready').touch()
        fixture.env['FIXTURE_FAIL'] = 'sec_common_fn.ko'
        try:
            fixture.start(auto_ack=True)
            assert fixture.process.wait(timeout=25) == 0, read(fixture.base / 'loader.log')
            assert 'reason=module-errors' in read(fixture.run / 'touch-probe-attempt')
            assert not read(fixture.sys / 'bus/i2c/drivers_probe')
            checks.append('touch_provider_failure_suppresses_normal_reprobe')
        finally:
            fixture.close()
        for value in ('0', '61', 'bad'):
            fixture = Fixture(root / ('invalid-' + value), qemu, [])
            fixture.env['A54X_GATE_SECONDS'] = value
            try:
                fixture.start()
                assert fixture.process.wait(timeout=4) == 2 and not fixture.names()
            finally:
                fixture.close()
        checks.append('invalid_test_deadline_overrides_are_rejected')
    return checks


def main():
    OUT.mkdir(exist_ok=True)
    qemu = shutil.which('qemu-aarch64')
    assert qemu and BUSYBOX.is_file(), 'Exact packaged BusyBox and ARM QEMU required'
    helper_checks = helper_tests(qemu)
    checks = loader_tests(qemu)
    report = {'passed': True, 'physical_device_tested': False,
              'loader_sha256': hashlib.sha256(LOADER.read_bytes()).hexdigest(),
              'source_sha256': hashlib.sha256(LOADER.read_bytes()).hexdigest(),
              'packaged_busybox_sha256': hashlib.sha256(BUSYBOX.read_bytes()).hexdigest(),
              'busybox_sha256': hashlib.sha256(BUSYBOX.read_bytes()).hexdigest(),
              'packaged_busybox_shell_and_applets_emulated': True,
              'checks': checks, 'helper_checks': helper_checks,
              'limitation': 'isolated sysfs/procfs and module outcomes; no phone touch validation'}
    (OUT / 'loader-host-tests.json').write_text(json.dumps(report, indent=2) + '\n')
    for check in helper_checks + checks:
        print('PASS', check)


if __name__ == '__main__':
    main()
