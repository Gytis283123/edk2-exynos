#!/usr/bin/env python3
"""Integrate separately audited R5 modules without changing previous releases."""
from pathlib import Path
import hashlib
import json
import shutil

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / 'out-a54x-linux-input-r5'
BASE = ROOT / 'out-v1382-linux'


def main():
    build = json.loads((OUT / 'touch-driver-build.json').read_text())
    module = build['module']
    assert build['original_sources_restored'] and not build['kernel_rebuilt']
    source = OUT / 'touch-modules' / module['name']
    assert hashlib.sha256(source.read_bytes()).hexdigest() == module['sha256']
    manifest = json.loads((OUT / 'module-verification.json').read_text())
    current = next(item for item in manifest if item['name'] == module['name'])
    assert current['sha256'] in (module['baseline_module_sha256'], module['sha256'])
    destination = OUT / 'modules' / module['name']
    assert hashlib.sha256(destination.read_bytes()).hexdigest() in (module['baseline_module_sha256'], module['sha256'])
    shutil.copyfile(source, destination)
    for key in ('bytes', 'sha256', 'vermagic', 'depends', 'softdep', 'checked_symbol_crcs'):
        current[key] = module[key]
    current['source'] = 'touch-modules/' + module['name']
    current['variant'] = 'A54X_RAMROOT_TOUCH / legacy real-MT frame synchronization'
    abi_path = OUT / 'kernel-abi-verification.json'
    abi = json.loads(abi_path.read_text())
    abi['checked_symbol_crcs'] = sum(item['checked_symbol_crcs'] for item in manifest)
    abi['touch_driver_build'] = build
    abi['final_module_count'] = len(manifest)
    abi['inherited_touch_common_module_changed'] = True
    (OUT / 'module-verification.json').write_text(json.dumps(manifest, indent=2) + '\n')
    abi_path.write_text(json.dumps(abi, indent=2) + '\n')
    extras = {'pmic_class.ko', 's2mpu16_mfd.ko', 's2mpu15_mfd.ko', 's2mpu15_key_8835.ko'}
    assert extras <= {item['name'] for item in manifest}
    baseline = {item['name']: item['sha256'] for item in json.loads((BASE / 'module-verification.json').read_text())}
    assert all(item['sha256'] == baseline[item['name']] for item in manifest
               if item['name'] in baseline and item['name'] != 'sec_common_fn.ko')
    # Start the independent PMIC keys before the touchscreen's synchronous probe.
    order = [item['name'] for item in manifest]
    for name in extras:
        order.remove(name)
    index = order.index('synaptics_ts.ko')
    order[index:index] = ['pmic_class.ko', 's2mpu16_mfd.ko', 's2mpu15_mfd.ko', 's2mpu15_key_8835.ko']
    by_name = {item['name']: item for item in manifest}
    manifest = [by_name[name] for name in order]
    (OUT / 'module-verification.json').write_text(json.dumps(manifest, indent=2) + '\n')
    (OUT / 'module-load-order.txt').write_text('\n'.join(order) + '\n')
    shutil.copyfile(ROOT / 'edk2-exynos/docs/A54X_LINUX_INPUT_R5.md', OUT / 'README.md')
    print(f'Integrated {len(manifest)} real modules; PMIC keys precede touch probe; inherited38 module bytes preserved')


if __name__ == '__main__':
    main()
