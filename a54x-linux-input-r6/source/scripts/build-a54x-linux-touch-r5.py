#!/usr/bin/env python3
"""Stage and build the isolated real-slot legacy-axis correction for RAM Linux."""
from pathlib import Path
import argparse
import difflib
import hashlib
import json
import os
import subprocess

ROOT = Path(__file__).resolve().parent.parent
BASE = ROOT / 'out-v1382-linux'
OUT = ROOT / 'out-a54x-linux-input-r5'
SRC = ROOT / 'kernel-a54x/Kernel.tar/Kernel'
COMMON = 'drivers/input/sec_input/sec_common_fn.c'


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def prepare():
    staged = OUT / 'driver-source'
    staged.mkdir(parents=True, exist_ok=True)
    provenance = json.loads((BASE / 'driver-source/provenance.json').read_text())
    common = (BASE / 'driver-source/sec_common_fn.c').read_text()
    old = '\tif (pdata->fill_slot)\n\t\tinput_sync(pdata->input_dev);'
    new = '''\tif (pdata->fill_slot) {
#ifdef A54X_RAMROOT_TOUCH
\t\t/* Derive legacy axes from the hardware slots updated in this frame. */
\t\tinput_mt_sync_frame(pdata->input_dev);
#endif
\t\tinput_sync(pdata->input_dev);
\t}'''
    assert common.count(old) == 1
    modified = common.replace(old, new)
    start = modified.index('void sec_input_release_all_finger(')
    end = modified.index('EXPORT_SYMBOL(sec_input_release_all_finger);', start)
    release = modified[start:end]
    old = '\tpdata->hw_param.check_multi = 0;\n\n\tinput_sync(pdata->input_dev);'
    new = '''\tpdata->hw_param.check_multi = 0;

#ifdef A54X_RAMROOT_TOUCH
\t/* All tracked slots above are now inactive; synchronize that release. */
\tinput_mt_sync_frame(pdata->input_dev);
#endif
\tinput_sync(pdata->input_dev);'''
    assert release.count(old) == 1
    modified = modified[:start] + release.replace(old, new) + modified[end:]
    for source in (BASE / 'driver-source').iterdir():
        if not source.is_file():
            continue
        if source.name == 'provenance.json':
            target, data = staged / 'baseline-provenance.json', source.read_bytes()
        elif source.name == 'sec_common_fn.c':
            target, data = staged / source.name, modified.encode()
        elif source.name == 'sec_common_fn.c.patch':
            target, data = staged / 'sec_common_fn.c.baseline.patch', source.read_bytes()
        else:
            target, data = staged / source.name, source.read_bytes()
        if target.exists():
            assert target.read_bytes() == data, f'Preserve unexpected staged edits: {target}'
        else:
            target.write_bytes(data)
    baseline_hash = provenance['sources'][COMMON]['modified_sha256']
    assert baseline_hash == sha(BASE / 'driver-source/sec_common_fn.c')
    provenance['sources'][COMMON]['baseline_modified_sha256'] = baseline_hash
    provenance['sources'][COMMON]['modified_sha256'] = sha(staged / 'sec_common_fn.c')
    provenance['baseline_release'] = 'v13.82'
    provenance['change'] = 'Synchronize legacy ABS_X/Y from real MT slots at filled frames and forced release'
    (staged / 'provenance.json').write_text(json.dumps(provenance, indent=2) + '\n')
    for before, after, filename in (
            (common, modified, 'legacy-axis-fix.patch'),
            ((SRC / COMMON).read_text(), modified, 'sec_common_fn.c.patch')):
        patch = ''.join(difflib.unified_diff(before.splitlines(True), after.splitlines(True),
                                            fromfile='a/' + COMMON, tofile='b/' + COMMON))
        (staged / filename).write_text(patch)
    return provenance


def module_report(path):
    baseline = next(row for row in json.loads((BASE / 'module-verification.json').read_text())
                    if row['name'] == 'sec_common_fn.ko')
    def info(field):
        return subprocess.check_output(['modinfo', '-F', field, str(path)], text=True).strip()
    assert info('vermagic') == baseline['vermagic']
    assert not info('signer'), 'Only strip debug from the unsigned vendor module'
    versions = {}
    for name in ('vmlinux.symvers', 'modules-only.symvers'):
        for line in (BASE / name).read_text().splitlines():
            fields = line.split()
            if len(fields) >= 2:
                versions[fields[1]] = int(fields[0], 16)
    checked = {}
    for line in subprocess.check_output(['modprobe', '--show-modversions', str(path)], text=True).splitlines():
        crc, name = line.split()
        assert versions.get(name) == int(crc, 16), f'CRC mismatch: {name}'
        checked[name] = crc
    assert checked['input_mt_sync_frame'] == '0x83e03fd9'
    assert 'module_layout' in checked
    imports = {line.split()[-1] for line in subprocess.check_output(['llvm-nm', '-u', str(path)], text=True).splitlines()
               if len(line.split()) >= 2 and line.split()[-2] == 'U'}
    assert imports <= versions.keys(), sorted(imports - versions.keys())
    assert 'input_mt_sync_frame' in imports
    assert not {'get_lcd_info', 'get_lcd_attached'} & imports
    def exports(module):
        output = subprocess.check_output(['llvm-nm', '--defined-only', str(module)], text=True)
        return {line.split()[-1] for line in output.splitlines()
                if line.split()[-1].startswith('__ksymtab_')}
    assert exports(path) == exports(BASE / 'modules/sec_common_fn.ko')
    destination = OUT / 'touch-modules/sec_common_fn.ko'
    destination.parent.mkdir(exist_ok=True)
    subprocess.run(['llvm-strip', '--strip-debug', '-o', str(destination), str(path)], check=True)
    return {'name': destination.name, 'path': str(destination.relative_to(ROOT)),
            'bytes': destination.stat().st_size, 'sha256': sha(destination),
            'vermagic': info('vermagic'), 'depends': info('depends'), 'softdep': info('softdep'),
            'checked_symbol_crcs': len(checked), 'new_import': 'input_mt_sync_frame',
            'new_import_crc': checked['input_mt_sync_frame'], 'exported_abi_unchanged': True,
            'baseline_module_sha256': baseline['sha256']}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--prepare-only', action='store_true')
    args = parser.parse_args()
    provenance = prepare()
    if args.prepare_only:
        print('Prepared isolated R5 driver sources; existing sources and v13.82 outputs preserved')
        return
    if os.name != 'posix' or os.geteuid() != 0:
        raise SystemExit('Build in WSL as root; --prepare-only also works on Windows')
    import fcntl
    mounted = []
    # Serialize both the temporary source mount and the shared cached make.
    with open('/tmp/a54x-linux-input-r5-kbuild.lock', 'w') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        try:
            original = SRC / COMMON
            expected = provenance['sources'][COMMON]['original_sha256']
            assert not original.is_mount() and sha(original) == expected
            modified = OUT / 'driver-source/sec_common_fn.c'
            assert sha(modified) == provenance['sources'][COMMON]['modified_sha256']
            subprocess.run(['mount', '--bind', str(modified), str(original)], check=True)
            mounted.append((original, expected))
            subprocess.run(['runuser', '-u', 'gycioc', '--', '/bin/bash',
                            str(ROOT / 'scripts/build-a54x-linux-touch-r5.sh')], check=True)
        finally:
            for original, expected in reversed(mounted):
                subprocess.run(['umount', str(original)], check=True)
                assert sha(original) == expected, f'Original source changed: {original}'
        cache = Path('/home/gycioc/a54x-v1372-kbuild')
        result = {'kernel_rebuilt': False, 'kernel_config_modified': False,
                  'baseline_release': 'v13.82', 'variant': 'A54X_RAMROOT_TOUCH',
                  'original_sources_restored': True,
                  'sources': provenance['sources'], 'module': module_report(cache / COMMON.replace('.c', '.ko')),
                  'phone_tested': False, 'physical_touch_events_verified': False}
        (OUT / 'touch-driver-build.json').write_text(json.dumps(result, indent=2) + '\n')
        print(json.dumps(result['module'], indent=2))


if __name__ == '__main__':
    main()
