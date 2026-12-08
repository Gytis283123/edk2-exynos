#!/usr/bin/env python3
"""Audit every final R6 module against the exact kernel and preceding exports."""
import hashlib
import importlib.util
import json
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parent.parent
BASE = ROOT / 'out-v1382-linux'
OUT = ROOT / 'out-a54x-linux-input-r6'


def main():
    spec = importlib.util.spec_from_file_location('r6keys', ROOT / 'scripts/prepare-a54x-linux-keys-r5.py')
    keys = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(keys)
    image = (ROOT / 'kernel-ref/a54x-kernel-v1369.Image').read_bytes()
    assert image == (keys.ORIGINAL / 'arch/arm64/boot/Image').read_bytes()
    policy, policy_evidence = keys.kernel_policy(image)
    version_sources = [BASE / 'vmlinux.symvers', BASE / 'modules-only.symvers', OUT / 'key-build-modules-only.symvers']
    versions, available = {}, {}
    for source in version_sources:
        for row in source.read_text().splitlines():
            fields = row.split()
            if len(fields) < 4:
                continue
            crc, symbol, owner = int(fields[0], 16), fields[1], fields[2]
            assert symbol not in versions or versions[symbol] == crc, f'CRC conflict: {symbol}'
            versions[symbol] = crc
            if owner == 'vmlinux':
                available[symbol] = 'vmlinux'
    order = (OUT / 'module-load-order.txt').read_text().splitlines()
    assert len(order) == len(set(order)) and len(order) >= 43
    manifest = json.loads((OUT / 'module-verification.json').read_text())
    assert order == [item['name'] for item in manifest]
    modules = OUT / 'modules'
    assert set(p.name for p in modules.glob('*.ko')) == set(order)
    rows, hashes = [], {}
    expected_magic = keys.modinfo(BASE / 'modules/synaptics_ts.ko', 'vermagic')
    loaded_names = set()
    for item in manifest:
        name = item['name']
        path = modules / name
        digest = hashlib.sha256(path.read_bytes()).hexdigest()
        assert item['sha256'] == digest, name
        assert keys.modinfo(path, 'vermagic') == expected_magic
        softdep = keys.modinfo(path, 'softdep')
        pre = False
        for token in softdep.split():
            if token == 'pre:':
                pre = True
            elif token == 'post:':
                pre = False
            elif pre:
                assert token.replace('-', '_') in loaded_names, (name, 'missing pre-softdep', token)
        imports, exports = keys.imports(path), keys.exports(path)
        assert not imports - available.keys(), (name, sorted(imports - available.keys()))
        assert not imports & policy['protected'], name
        assert not exports & policy['exported'], name
        assert not exports & available.keys(), (name, sorted(exports & available.keys()))
        checked = {}
        for row in subprocess.check_output(['modprobe', '--show-modversions', str(path)], text=True).splitlines():
            crc, symbol = row.split()
            assert versions.get(symbol) == int(crc, 16), (name, symbol, crc)
            checked[symbol] = crc
        assert 'module_layout' in checked
        rows.append({'name': name, 'sha256': digest, 'imports': {s: available[s] for s in sorted(imports)},
                     'checked_symbol_crcs': len(checked), 'export_count': len(exports),
                     'gki_protected_imports': [], 'gki_reserved_exports': []})
        available.update({symbol: name for symbol in exports})
        loaded_names.add(name.removesuffix('.ko').replace('-', '_'))
        hashes[name] = digest
    config = (BASE / 'kernel.config').read_bytes()
    assert config == (keys.ORIGINAL / '.config').read_bytes()
    for setting in ('CONFIG_INPUT=y', 'CONFIG_INPUT_EVDEV=y', 'CONFIG_INPUT_KEYBOARD=y',
                    'CONFIG_KEYBOARD_GPIO=y', 'CONFIG_KEYBOARD_S2MPU15_8835=m',
                    'CONFIG_MFD_S2MPU15_8835=m', 'CONFIG_MFD_S2MPU16_8835=m'):
        assert (setting + '\n').encode() in config
    report = {
        'passed': True, 'module_count': len(order), 'sha256': hashes,
        'module_import_order_checked': True, 'explicit_pre_softdep_order_checked': True,
        'all_symbol_crcs_checked': True,
        'duplicate_exports_checked': True, 'gki_policy_checked_against_actual_image': True,
        'gki_policy': policy_evidence, 'kernel_config_unchanged': True,
        'kernel_config_sha256': hashlib.sha256(config).hexdigest(),
        'module_checks': rows, 'physical_module_insertion_tested': False,
    }
    (OUT / 'module-audit.json').write_text(json.dumps(report, indent=2) + '\n')
    print(f'PASS all {len(order)} R6 modules: actual prior exports, CRCs, vermagic, no duplicate exports and compiled GKI policy')


if __name__ == '__main__':
    main()
