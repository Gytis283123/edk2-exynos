#!/usr/bin/env python3
"""Integrate registration diagnostics and prioritize touch before PMIC keys."""
import hashlib
import json
from pathlib import Path
import shutil

ROOT = Path(__file__).resolve().parent.parent
BASE = ROOT / 'out-a54x-linux-input-r5'
OUT = ROOT / 'out-a54x-linux-input-r6'


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    build = json.loads((OUT / 'touch-registration-build.json').read_text())
    assert build['original_sources_restored'] and not build['kernel_rebuilt']
    module = build['module']
    assert module['name'] == 'synaptics_ts.ko'
    source = OUT / 'touch-modules' / module['name']
    assert sha(source) == module['sha256']
    manifest = json.loads((BASE / 'module-verification.json').read_text())
    current = next(item for item in manifest if item['name'] == module['name'])
    assert current['sha256'] == sha(BASE / 'modules' / module['name'])
    shutil.copyfile(source, OUT / 'modules' / module['name'])
    for key in ('bytes', 'sha256', 'vermagic', 'depends', 'softdep', 'checked_symbol_crcs'):
        current[key] = module[key]
    current['source'] = 'touch-modules/synaptics_ts.ko'
    current['variant'] = 'A54X_RAMROOT_TOUCH / registration entry and return diagnostics'
    extras = ['pmic_class.ko', 's2mpu16_mfd.ko', 's2mpu15_mfd.ko', 's2mpu15_key_8835.ko']
    by_name = {item['name']: item for item in manifest}
    order = [item['name'] for item in manifest if item['name'] not in extras] + extras
    assert order[-6:] == ['acpm-mfd-bus.ko', 'synaptics_ts.ko'] + extras
    old_order = (BASE / 'module-load-order.txt').read_text().splitlines()
    assert order[:38] == old_order[:38]
    manifest = [by_name[name] for name in order]
    for item in manifest:
        assert sha(OUT / 'modules' / item['name']) == item['sha256']
    (OUT / 'module-verification.json').write_text(json.dumps(manifest, indent=2) + '\n')
    (OUT / 'module-load-order.txt').write_text('\n'.join(order) + '\n')
    # All preceding 38 modules are touch/runtime prerequisites. The independent
    # PMIC key closure follows touch and must not veto its one normal reprobe.
    (OUT / 'touch-load-closure.txt').write_text('\n'.join(order[:39]) + '\n')
    abi = json.loads((BASE / 'kernel-abi-verification.json').read_text())
    abi['inherited_driver_source_provenance'] = abi['driver_source_provenance']
    abi['driver_source_provenance'] = json.loads((OUT / 'driver-source/provenance.json').read_text())
    abi['key_module_policy_report'] = 'module-audit.json'
    abi['touch_registration_build'] = build
    abi['checked_symbol_crcs'] = sum(item['checked_symbol_crcs'] for item in manifest)
    abi['synaptics_precedes_independent_pmic_keys'] = True
    (OUT / 'kernel-abi-verification.json').write_text(json.dumps(abi, indent=2) + '\n')
    shutil.copyfile(ROOT / 'edk2-exynos/docs/A54X_LINUX_INPUT_R6.md', OUT / 'README.md')
    print('Integrated R6 Synaptics diagnostic module; first38 providers preserved; four PMIC modules follow touch')


if __name__ == '__main__':
    main()
