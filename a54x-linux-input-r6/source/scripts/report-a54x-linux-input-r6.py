#!/usr/bin/env python3
"""Consolidate current R6 evidence without claiming a physical-device pass."""
import hashlib
import json
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / 'out-a54x-linux-input-r6'
SRC = ROOT / 'kernel-a54x/Kernel.tar/Kernel'


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def read(name):
    return json.loads((OUT / name).read_text())


def main():
    verification = subprocess.run(
        [sys.executable, str(ROOT / 'scripts/package-a54x-linux-input-r6.py'), '--verify-only'],
        cwd=ROOT, capture_output=True, text=True, check=True)
    package = read('packaging-verification.json')
    tests = {name: read(name) for name in (
        'input-inspect-tests.json', 'integration-host-tests.json',
        'renderer-regression-tests.json', 'key-edge-host-tests.json',
        'touch-legacy-axis-tests.json', 'registration-host-tests.json',
        'module-insert-tests.json', 'loader-host-tests.json', 'monitor-host-tests.json')}
    assert package['verified'] and all(item['passed'] for item in tests.values())
    audit = read('module-audit.json')
    assert audit['passed'] and audit['module_count'] == 43
    assert audit['sha256'] == {name: sha(OUT / 'modules' / name) for name in audit['sha256']}

    touch = read('touch-registration-build.json')
    common = read('touch-driver-build.json')
    key = read('key-edge-provenance.json')
    restored = {}
    for name, item in touch['sources'].items():
        assert sha(SRC / name) == item['original_sha256'], name
        assert sha(OUT / 'driver-source' / Path(name).name) == item['modified_sha256'], name
        restored[name] = item['original_sha256']
    assert sha(SRC / key['source']) == key['original_sha256']
    assert sha(OUT / 'key-driver-source/s2mpu15_key_8835.c') == key['modified_sha256']
    restored[key['source']] = key['original_sha256']
    assert tests['touch-legacy-axis-tests.json']['source_sha256'] == touch['sources'][
        'drivers/input/sec_input/sec_common_fn.c']['modified_sha256']
    assert tests['key-edge-host-tests.json']['source_tests'][1]['source_sha256'] == key['modified_sha256']
    assert tests['input-inspect-tests.json']['source_sha256'] == sha(
        ROOT / 'edk2-exynos/tools/linux-init/linux-input-inspect.c')
    assert tests['input-inspect-tests.json']['binary_sha256'] == package['sha256']['input-inspect']
    assert audit['sha256']['sec_common_fn.ko'] == common['module']['sha256']
    assert audit['sha256']['synaptics_ts.ko'] == touch['module']['sha256']
    registration = tests['registration-host-tests.json']
    assert registration['source_sha256'] == sha(OUT / 'driver-source/synaptics_core.c')
    assert registration['binary']['sha256'] == audit['sha256']['synaptics_ts.ko']
    assert audit['sha256']['s2mpu15_key_8835.ko'] == next(
        item['sha256'] for item in read('key-module-verification.json')
        if item['name'] == 's2mpu15_key_8835.ko')

    abi = read('kernel-abi-verification.json')
    assert sha(ROOT / 'kernel-ref/a54x-kernel-v1369.Image') == abi['kernel_sha256']
    for path in (ROOT / 'out-v1382-linux/kernel.config', OUT / 'kernel.config',
                 Path('/home/gycioc/a54x/.config'), Path('/home/gycioc/a54x-v1372-kbuild/.config')):
        assert sha(path) == abi['kernel_config_sha256'], str(path)
    prior = {
        'out-a54x-native-input-r4/boot-a54x-native-input-r4.img':
            '98cbe78a9ec862d123db8fe9769277d11b48cfff434183f8331dd27f1f74e336',
        'out-a54x-native-input-r4/boot-a54x-native-input-r4.tar':
            '1066b7ee1e815e8cf0a3f8ad355c7537ed6972af4cd407b3d7da001a87cda487',
    }
    for path, expected in prior.items():
        assert sha(ROOT / path) == expected, path

    previous = json.loads((OUT / 'previous-release-sha256.json').read_text())
    for path, expected in previous.items():
        assert sha(ROOT / 'out-a54x-linux-input-r5' / path) == expected, path

    files = list((ROOT / 'scripts').glob('*r6*'))
    files += [ROOT / 'scripts/test-linux-input-inspect.c', ROOT / 'scripts/test-linux-input-inspect.py']
    files += [ROOT / 'edk2-exynos/tools/linux-init' / name for name in (
        'fbterm.c', 'linux-input-inspect.c', 'minimal-init-input-r6.sh',
        'load-input-r6.sh', 'touch-monitor-input-r6.sh', 'linux-module-insert.c', 'input-snapshot-r6.sh')]
    files += list((OUT / 'driver-source').glob('*'))
    files += list((OUT / 'key-driver-source').glob('*'))
    files += [ROOT / 'edk2-exynos/docs/A54X_LINUX_INPUT_R6.md', OUT / 'README.md']
    sources = {path.relative_to(ROOT).as_posix(): sha(path)
               for path in sorted(set(files)) if path.is_file()}
    report = {
        'revision': 'LinuxInput-r6', 'build_and_static_verification': 'PASS',
        'physical_validation': 'NOT TESTED', 'flashed_by_tools': False,
        'hardware_blocker': 'Physical SM-A546B runs Android with stock Synaptics bound at 4-004b. '
            'No physical R6 Linux boot or event logs are available. Protected stock binary extraction is denied.',
        'original_touch_registration_cause': 'UNCONFIRMED: need physical Linux loader/init/probe evidence',
        'confirmed_defects': [
            'R5 monitor conflated not-yet-attempted loading with absent registration',
            'Independent PMIC modules ran before Synaptics and could block reaching touch',
            'Display and renderer gates had no bounded failure state',
            'BusyBox insertion obscured original finit_module errno by retrying on any error',
            'Unrelated PMIC errors vetoed one-time normal touch reprobe'],
        'hardware_test_report': [
            {'component': component, 'detection': 'NOT TESTED', 'driver': driver,
             'driver_build_static_integration': 'PASS', 'physical_test': 'NOT TESTED',
             'initialization_logs': 'NOT CAPTURED ON PHYSICAL A54',
             'runtime_events': 'NOT CAPTURED ON PHYSICAL A54'}
            for component, driver in (
                ('Touchscreen', 'synaptics_ts + sec_common_fn / Exynos HSI2C'),
                ('Volume Up', 'gpio-keys (built in)'),
                ('Volume Down', 's2mpu15-power-keys'), ('Power', 's2mpu15-power-keys'))],
        'packaging': package,
        'module_count': 43,
        'module_symbol_crc_checks': sum(item['checked_symbol_crcs'] for item in audit['module_checks']),
        'tests': tests,
        'test_report_sha256': {name: sha(OUT / name) for name in tests},
        'module_audit_sha256': sha(OUT / 'module-audit.json'),
        'kernel_sha256': abi['kernel_sha256'],
        'kernel_config_sha256': abi['kernel_config_sha256'],
        'original_sources_restored_sha256': restored,
        'previous_artifacts_preserved_sha256': prior,
        'all_r5_output_hashes_preserved': True,
        'previous_r5_output_count': len(previous),
        'source_and_patch_sha256': sources,
        'instructions': 'README.md / Physical test procedure and Reproduce',
    }
    (OUT / 'investigation-results.json').write_text(json.dumps(report, indent=2) + '\n')
    message = ('PASS source restoration, pinned kernel/config, all R5 outputs and prior R4 preservation, '
               'module/test/source hash agreement; physical tests NOT TESTED.\n')
    (OUT / 'final-verification.log').write_text(verification.stdout + verification.stderr + message)
    print(verification.stdout, end='')
    print(message, end='')


if __name__ == '__main__':
    main()
