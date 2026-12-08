#!/usr/bin/env python3
"""Build registration diagnostics over the exact R5 Synaptics adaptations."""
import argparse
import difflib
import hashlib
import json
import os
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parent.parent
BASE = ROOT / 'out-a54x-linux-input-r5'
ABI = ROOT / 'out-v1382-linux'
OUT = ROOT / 'out-a54x-linux-input-r6'
SRC = ROOT / 'kernel-a54x/Kernel.tar/Kernel'
CORE = 'drivers/input/sec_input/synaptics/synaptics_core.c'
INTERRUPT = 'drivers/input/sec_input/synaptics/synaptics_interrupt.c'
MODULE = 'drivers/input/sec_input/synaptics/synaptics_ts.ko'
OLD_REGISTRATION = 'module_i2c_driver(synaptics_ts_driver);'
NEW_REGISTRATION = '''#ifdef A54X_RAMROOT_TOUCH
static int __init synaptics_ts_driver_init(void)
{
\tint ret;

\tpr_info("A54X_TOUCH register enter\\n");
\tret = i2c_register_driver(THIS_MODULE, &synaptics_ts_driver);
\tpr_info("A54X_TOUCH register return=%d\\n", ret);
\treturn ret;
}
module_init(synaptics_ts_driver_init);

static void __exit synaptics_ts_driver_exit(void)
{
\ti2c_del_driver(&synaptics_ts_driver);
}
module_exit(synaptics_ts_driver_exit);
#else
module_i2c_driver(synaptics_ts_driver);
#endif'''


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def write_preserving(path, data):
    if path.exists():
        assert path.read_bytes() == data, f'Preserve unexpected staged edits: {path}'
    else:
        path.write_bytes(data)


def prepare():
    staged = OUT / 'driver-source'
    staged.mkdir(parents=True, exist_ok=True)
    inherited = BASE / 'driver-source'
    source = (inherited / 'synaptics_core.c').read_text()
    assert source.count(OLD_REGISTRATION) == 1
    modified = source.replace(OLD_REGISTRATION, NEW_REGISTRATION)
    # Copy every inherited source/patch so the common and HSI2C provenance
    # remains available even though this build rebuilds only Synaptics.
    for item in inherited.iterdir():
        assert item.is_file(), item
        target_name = item.name
        if item.name == 'provenance.json':
            target_name = 'r5-provenance.json'
        elif item.name == 'synaptics_core.c.patch':
            target_name = 'synaptics_core.c.r5.patch'
        data = modified.encode() if item.name == 'synaptics_core.c' else item.read_bytes()
        write_preserving(staged / target_name, data)
    provenance = json.loads((inherited / 'provenance.json').read_text())
    assert provenance['sources'][CORE]['modified_sha256'] == sha(inherited / 'synaptics_core.c')
    provenance['sources'][CORE]['r5_modified_sha256'] = provenance['sources'][CORE]['modified_sha256']
    provenance['sources'][CORE]['modified_sha256'] = sha(staged / 'synaptics_core.c')
    provenance['baseline_release'] = 'LinuxInput-r5'
    provenance['change'] = 'Log I2C driver registration entry and numeric return; preserve return and probe behavior'
    provenance['registration_markers'] = ['A54X_TOUCH register enter', 'A54X_TOUCH register return=%d']
    for before, after, filename in (
            (source, modified, 'registration-diagnostics.patch'),
            ((SRC / CORE).read_text(), modified, 'synaptics_core.c.patch')):
        patch = ''.join(difflib.unified_diff(before.splitlines(True), after.splitlines(True),
                                            fromfile='a/' + CORE, tofile='b/' + CORE))
        write_preserving(staged / filename, patch.encode())
    (staged / 'provenance.json').write_text(json.dumps(provenance, indent=2) + '\n')
    return provenance


def module_report(path):
    baseline = next(row for row in json.loads((BASE / 'module-verification.json').read_text())
                    if row['name'] == 'synaptics_ts.ko')
    def info(module, field):
        return subprocess.check_output(['modinfo', '-F', field, str(module)], text=True).strip()
    assert info(path, 'vermagic') == baseline['vermagic']
    assert not info(path, 'signer')
    versions = {}
    for filename in ('vmlinux.symvers', 'modules-only.symvers'):
        for row in (ABI / filename).read_text().splitlines():
            fields = row.split()
            if len(fields) >= 2:
                assert fields[1] not in versions or versions[fields[1]] == int(fields[0], 16)
                versions[fields[1]] = int(fields[0], 16)
    checked = {}
    for row in subprocess.check_output(['modprobe', '--show-modversions', str(path)], text=True).splitlines():
        crc, name = row.split()
        assert versions.get(name) == int(crc, 16), f'CRC mismatch: {name}'
        checked[name] = crc
    assert 'module_layout' in checked and 'i2c_register_driver' in checked
    def imports(module):
        output = subprocess.check_output(['llvm-nm', '-u', str(module)], text=True)
        return {row.split()[-1] for row in output.splitlines()
                if len(row.split()) >= 2 and row.split()[-2] == 'U'}
    required = imports(path)
    assert required == imports(BASE / 'modules/synaptics_ts.ko'), 'Registration logs must not change the required ABI'
    assert required <= versions.keys()
    def exports(module):
        output = subprocess.check_output(['llvm-nm', '--defined-only', str(module)], text=True)
        return {row.split()[-1] for row in output.splitlines()
                if row.split()[-1].startswith('__ksymtab_')}
    assert exports(path) == exports(BASE / 'modules/synaptics_ts.ko')
    for field in ('depends', 'softdep'):
        assert info(path, field) == baseline[field]
    destination = OUT / 'touch-modules/synaptics_ts.ko'
    destination.parent.mkdir(exist_ok=True)
    subprocess.run(['llvm-strip', '--strip-debug', '-o', str(destination), str(path)], check=True)
    for marker in ('A54X_TOUCH register enter', 'A54X_TOUCH register return=%d',
                   'A54X_TOUCH stage=%s ret=%d', 'irq_entries=%u'):
        assert marker.encode() in destination.read_bytes(), marker
    return {'name': destination.name, 'path': str(destination.relative_to(ROOT)),
            'bytes': destination.stat().st_size, 'sha256': sha(destination),
            'vermagic': info(path, 'vermagic'), 'depends': info(path, 'depends'),
            'softdep': info(path, 'softdep'), 'checked_symbol_crcs': len(checked),
            'required_import_count': len(required), 'required_imports_unchanged': True,
            'exported_abi_unchanged': True, 'registration_markers_in_binary': True,
            'inherited_probe_and_irq_markers_in_binary': True,
            'baseline_module_sha256': baseline['sha256']}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--prepare-only', action='store_true')
    args = parser.parse_args()
    provenance = prepare()
    if args.prepare_only:
        print('Prepared R6 registration diagnostics over complete R5 source provenance')
        return
    if os.name != 'posix' or os.geteuid() != 0:
        raise SystemExit('Build in WSL as root; --prepare-only also works on Windows')
    subprocess.run(['python3', str(ROOT / 'scripts/test-a54x-linux-registration-r6.py')], check=True)
    import fcntl
    cache = Path('/home/gycioc/a54x-v1372-kbuild')
    original_build = Path('/home/gycioc/a54x')
    protected = [original_build / '.config', cache / '.config', original_build / 'arch/arm64/boot/Image',
                 ROOT / 'kernel-ref/a54x-kernel-v1369.Image', ABI / 'kernel.config',
                 original_build / 'vmlinux.symvers', cache / 'vmlinux.symvers']
    # Hold the same lock used by the common/key builds through module readback.
    with open('/tmp/a54x-linux-input-r5-kbuild.lock', 'w') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        protected_hashes = {str(path): sha(path) for path in protected}
        mounted = []
        try:
            for relative in (CORE, INTERRUPT):
                original = SRC / relative
                modified = OUT / 'driver-source' / original.name
                hashes = provenance['sources'][relative]
                assert not original.is_mount() and sha(original) == hashes['original_sha256']
                assert sha(modified) == hashes['modified_sha256']
                subprocess.run(['mount', '--bind', str(modified), str(original)], check=True)
                mounted.append((original, hashes['original_sha256']))
            subprocess.run(['runuser', '-u', 'gycioc', '--', '/bin/bash',
                            str(ROOT / 'scripts/build-a54x-linux-touch-r6.sh')], check=True)
        finally:
            for original, expected in reversed(mounted):
                subprocess.run(['umount', str(original)], check=True)
                assert sha(original) == expected, f'Original source changed: {original}'
            for name, expected in protected_hashes.items():
                assert sha(Path(name)) == expected, f'Protected build input changed: {name}'
        result = {'kernel_rebuilt': False, 'kernel_config_modified': False,
                  'baseline_release': 'LinuxInput-r5', 'variant': 'A54X_RAMROOT_TOUCH',
                  'original_sources_restored': True, 'protected_build_input_sha256': protected_hashes,
                  'sources': provenance['sources'], 'module': module_report(cache / MODULE),
                  'probe_behavior_changed': False, 'phone_tested': False,
                  'physical_touch_events_verified': False}
        (OUT / 'touch-registration-build.json').write_text(json.dumps(result, indent=2) + '\n')
    subprocess.run(['python3', str(ROOT / 'scripts/test-a54x-linux-registration-r6.py')], check=True)
    print(json.dumps(result['module'], indent=2))


if __name__ == '__main__':
    main()
