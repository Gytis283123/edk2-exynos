#!/usr/bin/env python3
"""Stage real PMIC key modules and audit the unchanged kernel's ABI/policy."""
from __future__ import annotations

import contextlib
import hashlib
import io
import json
from pathlib import Path
import re
import runpy
import shutil
import struct
import subprocess
import sys

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / 'out-a54x-linux-input-r5'
BASE = ROOT / 'out-v1382-linux'
BUILD = Path('/home/gycioc/a54x-v1372-kbuild')
ORIGINAL = Path('/home/gycioc/a54x')
SRC = ROOT / 'kernel-a54x/Kernel.tar/Kernel'
EXTRA = (
    'drivers/regulator/samsung/pmic/pmic_class.ko',
    'drivers/mfd/samsung/pmic/s2mpu16_mfd.ko',
    'drivers/mfd/samsung/pmic/s2mpu15_mfd.ko',
    'drivers/input/keyboard/samsung/pmic/s2mpu15_key_8835.ko',
)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def command(*args):
    return subprocess.check_output(args, text=True).strip()


def modinfo(path, field):
    return command('modinfo', '-F', field, str(path))


def exports(path):
    result = set()
    for row in command('llvm-nm', '--defined-only', str(path)).splitlines():
        name = row.split()[-1]
        if name.startswith('__ksymtab_') and name != '__ksymtab_strings':
            result.add(name.removeprefix('__ksymtab_'))
    return result


def imports(path):
    return {r.split()[-1] for r in command('llvm-nm', '-u', str(path)).splitlines()
            if len(r.split()) >= 2 and r.split()[-2] == 'U'}


def elf_symbols(path, wanted):
    """Read symbol values without depending on a host Python ELF package."""
    data = path.read_bytes()
    assert data[:6] == b'\x7fELF\x02\x01'
    off = struct.unpack_from('<Q', data, 40)[0]
    size, count, _ = struct.unpack_from('<HHH', data, 58)
    sections = [struct.unpack_from('<IIQQQQIIQQ', data, off + i * size) for i in range(count)]
    found = {}
    for sec in sections:
        if sec[1] != 2:  # SHT_SYMTAB
            continue
        strings = sections[sec[6]]
        names = data[strings[4]:strings[4] + strings[5]]
        for pos in range(sec[4], sec[4] + sec[5], sec[9]):
            nameoff, _, _, shndx, value, length = struct.unpack_from('<IBBHQQ', data, pos)
            name = names[nameoff:names.find(b'\0', nameoff)].decode(errors='replace')
            if name in wanted:
                found[name] = {'value': value, 'size': length}
                if shndx < len(sections):
                    target = sections[shndx]
                    start = target[4] + value - target[3]
                    found[name]['data'] = data[start:start + length]
    assert wanted <= found.keys(), wanted - found.keys()
    return found


def kernel_policy(image):
    """Verify generated GKI arrays against both vmlinux and the packed Image."""
    names = {'_text', 'bsearch', 'gki_is_module_protected_symbol', 'gki_is_module_exported_symbol'}
    symbols = elf_symbols(ORIGINAL / 'vmlinux', names)
    sets, evidence = {}, {}
    for kind, prefix in (('protected', 'PROTECTED'), ('exported', 'EXPORTED')):
        header_path = ORIGINAL / f'kernel/gki_module_{kind}.h'
        header = header_path.read_text()
        width = int(re.search(r'#define\s+MAX_' + prefix + r'_NAME_LEN\s+\(?(\d+)', header)[1])
        entries = re.findall(r'"([^"\n]+)"', header)
        count = len(entries)
        # This kernel retains a bsearch call even for empty policy lists.
        # Check the actual count=0, width=1 arguments and call destination.
        assert count == 0 and width == 1, 'Nonempty GKI policy requires array audit'
        symbol = symbols[f'gki_is_module_{kind}_symbol']
        offset = symbol['value'] - symbols['_text']['value']
        raw = symbol['data']
        assert len(raw) == 60
        assert raw[28:36] == bytes.fromhex('e2031faa23008052'), f'Unexpected {kind} bsearch arguments'
        call = struct.unpack_from('<I', raw, 36)[0]
        assert call >> 26 == 0b100101  # BL imm26
        delta = call & 0x3ffffff
        if delta & 0x2000000:
            delta -= 0x4000000
        assert symbol['value'] + 36 + delta * 4 == symbols['bsearch']['value']
        assert raw[40:48] == bytes.fromhex('1f0000f1e0079f1a')  # return result != NULL
        assert image[offset:offset + len(raw)] == raw, f'{kind} policy differs from packed Image'
        sets[kind] = set(entries)
        evidence[kind] = {'count': count, 'entry_bytes': width, 'image_offset': hex(offset),
                          'predicate_sha256': sha(raw), 'predicate_bsearch_count': 0,
                          'header_sha256': sha(header_path.read_bytes()),
                          'matches_actual_kernel_image': True}
    bsearch = symbols['bsearch']
    start = bsearch['value'] - symbols['_text']['value']
    assert image[start:start + bsearch['size']] == bsearch['data']
    bsearch_source = (SRC / 'include/linux/bsearch.h').read_text()
    assert 'while (num > 0)' in bsearch_source and 'return NULL;' in bsearch_source
    evidence['bsearch'] = {'image_offset': hex(start), 'bytes': bsearch['size'],
                           'sha256': sha(bsearch['data']), 'zero_count_returns_null': True,
                           'source_sha256': sha(bsearch_source.encode()),
                           'matches_actual_kernel_image': True}
    return sets, evidence


def packed_key_dt():
    dtb = ROOT / 'kernel-ref/sboot-fdt-recovery-v1360.dtb'
    blob = dtb.read_bytes()
    payload = (BASE / 'uefi-a54x-v1382-linux-kernel').read_bytes()
    assert payload[0x2110000:0x2110000 + len(blob)] == blob
    argv = sys.argv
    try:
        sys.argv = ['parse-fdt.py', str(dtb)]
        with contextlib.redirect_stdout(io.StringIO()):
            parsed = runpy.run_path(str(ROOT / 'scripts/parse-fdt.py'))
    finally:
        sys.argv = argv
    nodes, words = parsed['nodes'], parsed['u32list']
    gpio = nodes['/gpio_keys/button@3']
    assert words(gpio['linux,code']) == [115] and words(gpio['gpios']) == [0x162, 0, 0xf]
    assert words(gpio['debounce-interval']) == [15]
    pmic = '/acpm_mfd_bus@11960000/s2mpu15mfd@1f'
    assert nodes[pmic]['compatible'] == b'samsung,s2mpu15mfd\0'
    assert words(nodes[pmic + '/s2mpu15-keys/button@1']['linux,code']) == [116]
    assert words(nodes[pmic + '/s2mpu15-keys/button@2']['linux,code']) == [114]
    return {'path': str(dtb.relative_to(ROOT)), 'sha256': sha(blob), 'payload_offset': '0x2110000',
            'exact_packed_bytes': True, 'dt_modified': False,
            'volume_up': {'dt_node': '/gpio_keys/button@3', 'driver': 'gpio-keys (built in)',
                          'keycode': 115, 'pin': 'gpa1-0', 'active_low': True, 'debounce_ms': 15},
            'volume_down': {'dt_node': pmic + '/s2mpu15-keys/button@2', 'keycode': 114,
                            'driver': 's2mpu15-power-keys'},
            'power': {'dt_node': pmic + '/s2mpu15-keys/button@1', 'keycode': 116,
                      'driver': 's2mpu15-power-keys'}}


def main():
    OUT.mkdir(exist_ok=True)
    modules = OUT / 'modules'
    modules.mkdir(exist_ok=True)
    image = (ORIGINAL / 'arch/arm64/boot/Image').read_bytes()
    assert image == (ROOT / 'kernel-ref/a54x-kernel-v1369.Image').read_bytes()
    baseline_abi = json.loads((BASE / 'kernel-abi-verification.json').read_text())
    assert sha(image) == baseline_abi['kernel_sha256']
    config = (ORIGINAL / '.config').read_bytes()
    assert config == (BUILD / '.config').read_bytes() == (BASE / 'kernel.config').read_bytes()
    assert b'CONFIG_MODULE_SIG_PROTECT=y\n' in config and b'# CONFIG_MODULE_SIG_FORCE is not set\n' in config
    policy, policy_evidence = kernel_policy(image)
    old_order = (BASE / 'module-load-order.txt').read_text().splitlines()
    old_verification = json.loads((BASE / 'module-verification.json').read_text())
    assert old_order == [m['name'] for m in old_verification] and len(old_order) == 39
    inherited = {}
    for entry in old_verification:
        source = BASE / 'modules' / entry['name']
        assert sha(source.read_bytes()) == entry['sha256']
        destination = modules / source.name
        if destination.exists():
            assert destination.read_bytes() == source.read_bytes(), f'Refusing to replace modified {destination}'
        else:
            shutil.copyfile(source, destination)
        inherited[source.name] = entry['sha256']
    versions, available = {}, {}
    symvers_paths = (BASE / 'vmlinux.symvers', BASE / 'modules-only.symvers', OUT / 'key-build-modules-only.symvers')
    for source in symvers_paths:
        for row in source.read_text().splitlines():
            fields = row.split()
            if len(fields) < 4:
                continue
            crc, symbol, owner = int(fields[0], 16), fields[1], fields[2]
            assert symbol not in versions or versions[symbol] == crc, f'Conflicting CRC for {symbol}'
            versions[symbol] = crc
            if owner == 'vmlinux':
                available[symbol] = 'vmlinux'
    for name in old_order:
        for symbol in exports(modules / name):
            available[symbol] = name
    records, audits = [], []
    magic = modinfo(modules / old_order[0], 'vermagic')
    for target in EXTRA:
        source = BUILD / target
        destination = modules / source.name
        assert modinfo(source, 'vermagic') == magic
        # Preserve any existing signed artifact exactly; never strip a signature.
        signer = modinfo(source, 'signer')
        if signer:
            shutil.copyfile(source, destination)
        else:
            subprocess.run(['llvm-strip', '--strip-debug', '-o', str(destination), str(source)], check=True)
        needed, provided = imports(destination), exports(destination)
        missing = needed - available.keys()
        blocked_imports = needed & policy['protected']
        blocked_exports = provided & policy['exported']
        assert not missing, f'{destination.name}: absent exports: {sorted(missing)}'
        assert not blocked_imports and not blocked_exports, (destination.name, sorted(blocked_imports), sorted(blocked_exports))
        checked = {}
        for row in command('modprobe', '--show-modversions', str(destination)).splitlines():
            value, symbol = row.split()
            assert versions.get(symbol) == int(value, 16), f'{destination.name}: CRC mismatch {symbol}'
            checked[symbol] = value
        assert 'module_layout' in checked
        record = {'name': destination.name, 'source': target, 'bytes': destination.stat().st_size,
                  'sha256': sha(destination.read_bytes()), 'vermagic': magic,
                  'checked_symbol_crcs': len(checked), 'depends': modinfo(destination, 'depends'),
                  'softdep': modinfo(destination, 'softdep'), 'signer': signer,
                  'license': modinfo(destination, 'license')}
        records.append(record)
        audits.append({'name': destination.name, 'required_import_count': len(needed),
                       'providers': {s: available[s] for s in sorted(needed)},
                       'crc_versions': checked, 'exported_symbols': sorted(provided),
                       'gki_protected_imports': sorted(blocked_imports),
                       'gki_reserved_exports': sorted(blocked_exports),
                       'sha256': record['sha256']})
        for symbol in provided:
            available[symbol] = destination.name
    order = old_order + [r['name'] for r in records]
    positions = {Path(name).stem.replace('-', '_'): i for i, name in enumerate(order)}
    for record in records:
        for dependency in filter(None, record['depends'].split(',')):
            assert positions[dependency.replace('-', '_')] < positions[Path(record['name']).stem.replace('-', '_')]
    provenance = {}
    source_dir = OUT / 'key-driver-source'
    source_dir.mkdir(exist_ok=True)
    edge = json.loads((OUT / 'key-edge-provenance.json').read_text()) if (OUT / 'key-edge-provenance.json').exists() else None
    edge_tests = json.loads((OUT / 'key-edge-host-tests.json').read_text()) if edge else None
    if edge:
        assert edge_tests['passed'] and edge_tests['rapid_opposite_edges_preserved']
        assert edge_tests['source_tests'][1]['source_sha256'] == edge['modified_sha256']
    for relative in ('drivers/input/keyboard/gpio_keys.c',
                     'drivers/input/keyboard/samsung/pmic/s2mpu15_key_8835.c',
                     'drivers/mfd/samsung/pmic/s2mpu15_core_8835.c',
                     'drivers/mfd/samsung/pmic/s2mpu15_irq_8835.c',
                     'drivers/mfd/samsung/pmic/s2mpu16_core_8835.c',
                     'drivers/mfd/samsung/pmic/s2mpu16_notifier_8835.c',
                     'drivers/regulator/samsung/pmic/pmic_class.c'):
        source = SRC / relative
        if edge and relative == edge['source']:
            assert sha(source.read_bytes()) == edge['original_sha256']
            assert sha((source_dir / source.name).read_bytes()) == edge['modified_sha256']
            provenance[relative] = dict(edge)
        else:
            shutil.copyfile(source, source_dir / source.name)
            provenance[relative] = {'sha256': sha(source.read_bytes()), 'stock_source_unchanged': True}
    key_source = (source_dir / 's2mpu15_key_8835.c').read_text()
    assert 'kernel_power_off(' not in key_source and 'orderly_poweroff(' not in key_source
    assert not any('hard_reset_hook' in name or 'sec_key_notifier' in name for name in order)
    result = {'passed': True, 'kernel_rebuilt': False, 'kernel_sha256': sha(image),
              'kernel_config_sha256': sha(config), 'kernel_config_changed': False,
              'inherited39_module_sha256': inherited, 'inherited_modules_changed': False,
              'new_modules': records, 'extra_module_count': len(records),
              'all_imports_and_crcs_checked': True, 'gki_policy_from_actual_image': policy_evidence,
              'module_signature_protection_changed': False, 'signature_enforcement_disabled': False,
              'unsigned_vendor_modules_permitted_by_existing_kernel_policy': True,
              'reserved_gki_imports_or_exports': [], 'module_insertion_tested': False,
              'key_driver_calls_shutdown': False, 'hard_reset_hook_included': False,
              'stock_driver_edge_coalescing_risk': 'Baseline failure reproduced by extracted IRQ callback test; isolated direct-edge publication enabled.' if edge else 'Press/release bool plus queued work can collapse rapid opposite edges; physical validation pending.',
              'key_edge_fix_enabled': bool(edge), 'key_edge_host_tests': edge_tests,
              'dt': packed_key_dt(), 'physical_keys_tested': False,
              'key_driver_source_provenance': provenance,
              'symvers_sources': {str(p.relative_to(ROOT)): sha(p.read_bytes()) for p in symvers_paths}}
    (OUT / 'key-module-verification.json').write_text(json.dumps(records, indent=2) + '\n')
    (OUT / 'key-module-load-order.txt').write_text('\n'.join(r['name'] for r in records) + '\n')
    (OUT / 'key-module-import-audit.json').write_text(json.dumps(audits, indent=2) + '\n')
    (OUT / 'key-module-abi-policy.json').write_text(json.dumps(result, indent=2) + '\n')
    # Full manifest contract for the final initramfs packager. Later intentional
    # touch-module changes must update that module's hash and ABI audit together.
    combined = old_verification + records
    (OUT / 'module-load-order.txt').write_text('\n'.join(order) + '\n')
    (OUT / 'module-verification.json').write_text(json.dumps(combined, indent=2) + '\n')
    merged = {}
    for path in (BASE / 'modules-only.symvers', OUT / 'key-build-modules-only.symvers'):
        for row in path.read_text().splitlines():
            fields = row.split()
            if fields:
                assert fields[1] not in merged or merged[fields[1]].split() == fields
                merged[fields[1]] = row
    combined_symvers = ''.join(merged[name] + '\n' for name in sorted(merged))
    (OUT / 'modules-only.symvers').write_text(combined_symvers)
    for filename in ('kernel.config', 'kernel-v1369.config', 'vmlinux.symvers'):
        shutil.copyfile(BASE / filename, OUT / filename)
    abi = dict(baseline_abi)
    abi.update({'module_count': len(combined),
                'modules_symvers_sha256': sha(combined_symvers.encode()),
                'checked_symbol_crcs': sum(r['checked_symbol_crcs'] for r in combined),
                'key_module_count': len(records), 'key_modules_rebuilt': True,
                'key_module_policy_report': 'key-module-abi-policy.json',
                'key_driver_source_provenance': provenance})
    (OUT / 'kernel-abi-verification.json').write_text(json.dumps(abi, indent=2) + '\n')
    old_audits = json.loads((BASE / 'module-export-audit.json').read_text())['module_imports']
    combined_audit = {'passed': True, 'module_count': len(combined),
                      'kernel_and_preceding_module_exports_checked': True,
                      'module_imports': old_audits + audits,
                      'runtime_module_insertion_tested': False}
    (OUT / 'module-export-audit.json').write_text(json.dumps(combined_audit, indent=2) + '\n')
    print(json.dumps({'passed': True, 'extra_modules': [r['name'] for r in records],
                      'checked_symbol_crcs': sum(r['checked_symbol_crcs'] for r in records),
                      'kernel_unchanged': True, 'actual_image_gki_policy_checked': True,
                      'physical_keys_tested': False}, indent=2))


if __name__ == '__main__':
    main()
