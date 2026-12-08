#!/usr/bin/env python3
"""Build/read back LinuxInput-r6 in the pinned working Linux wrapper; never flash."""
import argparse
import hashlib
import io
import json
from pathlib import Path
import shutil
import struct
import subprocess
import tarfile
import zlib

from package1382 import Zstd
from verify1382 import newc

ROOT = Path(__file__).resolve().parent.parent
BASE = ROOT / 'out-v1382-linux'
OUT = ROOT / 'out-a54x-linux-input-r6'
INIT = ROOT / 'edk2-exynos/tools/linux-init'
STAMP, SLOT, SLOT_SIZE = 0x217ff00, 0x2180000, 0x200000
BOOT_SHA = '43b1614db1fc9679709c03732f2bf520e31f330bf7a9409ecab6fa9ab6527b82'
PAYLOAD_SHA = '609fa9f05cd96e31f8a03a8c0f3f68dc1a1e00a2030bbf2b24eb9d458f08abaf'
DTB_SHA = '65be25ed868ac899e7360858c5a4a6c20cfe1c893de6acda07f1cf491dbf7e42'
IMAGE, ARCHIVE, PAYLOAD = ('boot-a54x-linux-input-r6.img', 'boot-a54x-linux-input-r6.tar',
                           'uefi-a54x-linux-input-r6-kernel')
SCRIPTS = {
    'init': 'minimal-init-input-r6.sh',
    'etc/load-touch.sh': 'load-input-r6.sh',
    'etc/touch-monitor.sh': 'touch-monitor-input-r6.sh',
    'etc/touch-status.sh': 'touch-status-v1382.sh',
    'etc/boot-success.sh': 'boot-success.sh',
    'etc/input-snapshot.sh': 'input-snapshot-r6.sh',
}


def sha(data):
    return hashlib.sha256(data).hexdigest()


def file_sha(path):
    return sha(path.read_bytes())


def pack_entries(entries):
    # Preserve the old rootfs metadata, including links and character devices.
    import importlib.util
    spec = importlib.util.spec_from_file_location('r6newc', INIT / 'mkrootfs.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    result = bytearray()
    for ino, name in enumerate(sorted(entries, key=lambda n: (n != '.', n)), 1):
        fields, data = entries[name]
        result += module.entry(name, fields[1], data, ino, fields[4], fields[9], fields[10])
    result += module.entry('TRAILER!!!', 0, b'', 0, 1)
    result += bytes(-len(result) % 512)
    return bytes(result)


def changed_entries():
    modules = (OUT / 'module-load-order.txt').read_text().splitlines()
    manifest = json.loads((OUT / 'module-verification.json').read_text())
    assert modules == [entry['name'] for entry in manifest]
    assert len(set(modules)) == len(modules)
    assert {'synaptics_ts.ko', 's2mpu15_mfd.ko', 's2mpu16_mfd.ko', 's2mpu15_key_8835.ko'} <= set(modules)
    assert not {'sec_hard_reset_hook.ko', 'sec_key_notifier.ko', 'mcd-panel.ko', 'exynos-cpupm.ko'} & set(modules)
    for item in manifest:
        assert '/' not in item['name'] and '\\' not in item['name']
        assert file_sha(OUT / 'modules' / item['name']) == item['sha256']
    updates = {'lib/modules/' + name: (OUT / 'modules' / name).read_bytes() for name in modules}
    updates['lib/modules/load_order'] = ('\n'.join(modules) + '\n').encode()
    closure = (OUT / 'touch-load-closure.txt').read_text().splitlines()
    assert closure == modules[:39] and closure[-1] == 'synaptics_ts.ko'
    updates['lib/modules/touch_load_closure'] = ('\n'.join(closure) + '\n').encode()
    for target, source in SCRIPTS.items():
        content = (INIT / source).read_bytes().replace(b'\r\n', b'\n')
        assert content.startswith(b'#!/bin/sh\n') and b'\r' not in content
        subprocess.run(['/bin/sh', '-n'], input=content, check=True)
        updates[target] = content
    updates['fbterm'] = (OUT / 'fbterm').read_bytes()
    updates['input-inspect'] = (OUT / 'input-inspect').read_bytes()
    updates['module-insert'] = (OUT / 'module-insert').read_bytes()
    updates['etc/input-build.json'] = (json.dumps({
        'revision': 'LinuxInput-r6', 'physical_device_tested': False,
        'expected_dtb_sha256': DTB_SHA, 'baseline_boot_sha256': BOOT_SHA,
        'test': 'Press/release each key; tap, drag, release, edges and two fingers.',
        'evidence': ['/run/module-stage', '/run/module-wait', '/run/module-attempts',
                     '/run/input-report.json', '/run/input-events.jsonl', '/run/input-runtime.log',
                     '/run/input-dmesg.log', '/run/running.dtb'],
    }, indent=2) + '\n').encode()
    return modules, updates


def verify(baseline_boot, baseline_payload):
    boot = (OUT / IMAGE).read_bytes()
    payload = (OUT / PAYLOAD).read_bytes()
    assert len(boot) == len(baseline_boot) and len(payload) == len(baseline_payload)
    assert boot[:4096] == baseline_boot[:4096] and boot[4096 + len(payload):] == baseline_boot[4096 + len(payload):]
    assert boot[4096:4096 + len(payload)] == payload
    assert payload[:STAMP] == baseline_payload[:STAMP]
    assert payload[SLOT + SLOT_SIZE:] == baseline_payload[SLOT + SLOT_SIZE:]
    dtb = (ROOT / 'kernel-ref/sboot-fdt-recovery-v1360.dtb').read_bytes()
    assert sha(dtb) == DTB_SHA and payload[0x2110000:0x2110000 + len(dtb)] == dtb
    length, crc, tag = struct.unpack_from('<III', payload, STAMP)
    assert 512 < length <= SLOT_SIZE and tag == 0x4f495043
    archive = payload[SLOT:SLOT + length]
    assert archive == (OUT / 'initramfs.bin').read_bytes()
    assert zlib.crc32(archive) & 0xffffffff == crc
    assert payload[STAMP:SLOT] == (OUT / 'initramfs.len').read_bytes()
    assert not any(payload[SLOT + length:SLOT + SLOT_SIZE])
    assert set(newc(archive[:512])) == {'.'} and archive[512:516] == b'\x28\xb5\x2f\xfd'
    raw = (OUT / 'rootfs.cpio').read_bytes()
    assert Zstd().decompress(archive[512:], len(raw)) == raw
    entries = newc(raw)
    modules, updates = changed_entries()
    old_entries = newc((BASE / 'rootfs.cpio').read_bytes())
    assert set(entries) == set(old_entries) | set(updates)
    for name, (fields, data) in entries.items():
        assert data == updates.get(name, old_entries.get(name, (None, None))[1]), name
        if name in updates:
            assert fields[1] == (0o100755 if name in SCRIPTS or name in ('fbterm', 'input-inspect', 'module-insert') else 0o100644)
        else:
            assert fields[1] == old_entries[name][0][1]
    for name in ('fbterm', 'input-inspect', 'module-insert', 'bin/busybox'):
        blob = entries[name][1]
        assert blob[:6] == b'\x7fELF\x02\x01' and struct.unpack_from('<H', blob, 18)[0] == 183
        offset = struct.unpack_from('<Q', blob, 32)[0]
        size, count = struct.unpack_from('<HH', blob, 54)
        assert all(struct.unpack_from('<I', blob, offset + index * size)[0] != 3 for index in range(count))
    assert b'Input-r6' in entries['fbterm'][1]
    assert b'/run/module-wait' in entries['fbterm'][1]
    assert b'/module-insert' in entries['etc/load-touch.sh'][1]
    assert b'A54X_TOUCH register enter' in entries['lib/modules/synaptics_ts.ko'][1]
    assert b'A54X_TOUCH register return=%d' in entries['lib/modules/synaptics_ts.ko'][1]
    assert modules[-6:] == ['acpm-mfd-bus.ko', 'synaptics_ts.ko', 'pmic_class.ko',
                            's2mpu16_mfd.ko', 's2mpu15_mfd.ko', 's2mpu15_key_8835.ko']
    r5_manifest = json.loads((ROOT / 'out-a54x-linux-input-r5/module-verification.json').read_text())
    inherited = {item['name']: item['sha256'] for item in r5_manifest}
    assert all(file_sha(OUT / 'modules' / name) == digest for name, digest in inherited.items()
               if name != 'synaptics_ts.ko')
    assert b'/input-inspect >> /run/input-inspect.log 2>&1 &' in entries['init'][1]
    assert b'/bin/sh /etc/input-snapshot.sh' in entries['init'][1]
    assert b'exec /fbterm' in entries['init'][1]
    with tarfile.open(OUT / ARCHIVE, 'r:') as tf:
        members = tf.getmembers()
        assert len(members) == 1 and members[0].isfile() and members[0].name == 'boot.img'
        assert tf.extractfile(members[0]).read() == boot
    audit = json.loads((OUT / 'module-audit.json').read_text())
    assert audit['passed'] and audit['module_count'] == len(modules)
    assert audit['sha256'] == {name: file_sha(OUT / 'modules' / name) for name in modules}
    for name in ('integration-host-tests.json', 'input-inspect-tests.json', 'touch-legacy-axis-tests.json',
                 'key-edge-host-tests.json', 'renderer-regression-tests.json',
                 'module-insert-tests.json', 'loader-host-tests.json', 'monitor-host-tests.json',
                 'registration-host-tests.json'):
        assert json.loads((OUT / name).read_text())['passed'], name
    for report_name, source in (('loader-host-tests.json', 'load-input-r6.sh'),
                                ('monitor-host-tests.json', 'touch-monitor-input-r6.sh')):
        report = json.loads((OUT / report_name).read_text())
        assert report['source_sha256'] == file_sha(INIT / source), report_name
    helper = json.loads((OUT / 'module-insert-tests.json').read_text())
    assert helper['source_sha256'] == file_sha(INIT / 'linux-module-insert.c')
    assert helper['binary_sha256'] == file_sha(OUT / 'module-insert')
    for name in ('loader-host-tests.json', 'monitor-host-tests.json'):
        report = json.loads((OUT / name).read_text())
        assert report['busybox_sha256'] == sha(entries['bin/busybox'][1]), name
        assert report['packaged_busybox_shell_and_applets_emulated'], name
    registration = json.loads((OUT / 'registration-host-tests.json').read_text())
    assert registration['source_sha256'] == file_sha(OUT / 'driver-source/synaptics_core.c')
    assert registration['binary']['sha256'] == file_sha(OUT / 'modules/synaptics_ts.ko')
    frontend = json.loads((OUT / 'integration-host-tests.json').read_text())
    assert frontend['frontend_source_sha256'] == file_sha(INIT / 'fbterm.c')
    assert frontend['snapshot_source_sha256'] == file_sha(INIT / 'input-snapshot-r6.sh')
    files = [IMAGE, ARCHIVE, PAYLOAD, 'initramfs.bin', 'rootfs.cpio', 'fbterm', 'input-inspect', 'module-insert',
             'a54x-running-tree-reference.dtb']
    return {
        'verified': True, 'revision': 'LinuxInput-r6', 'physical_device_tested': False, 'flashed': False,
        'baseline_boot_sha256': BOOT_SHA, 'baseline_payload_sha256': PAYLOAD_SHA,
        'kernel_rebuilt': False, 'kernel_config_changed': False, 'device_tree_changed': False,
        'dtb_sha256': DTB_SHA, 'dtb_payload_offset': '0x2110000',
        'only_changed_payload_ranges': {'stamp': [STAMP, 256], 'initramfs': [SLOT, SLOT_SIZE]},
        'module_count': len(modules), 'modules': modules,
        'synaptics_precedes_pmic_keys': True, 'numeric_module_errno_recorded': True,
        'display_ack_and_supply_gate_timeout_seconds': 60,
        'live_module_initialization_forcibly_cancelled': False,
        'module_imports_crcs_policy_checked': True,
        'boot_image_bytes': len(boot), 'odin_tar_bytes': (OUT / ARCHIVE).stat().st_size,
        'initramfs_bytes': len(archive), 'initramfs_free_bytes': SLOT_SIZE - len(archive),
        'initramfs_format': 'newc prefix + zstd(newc)', 'rootfs_bytes': len(raw),
        'sha256': {name: file_sha(OUT / name) for name in files},
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--verify-only', action='store_true')
    args = parser.parse_args()
    baseline_boot = (BASE / 'boot-v1382-linux.img').read_bytes()
    baseline_payload = (BASE / 'uefi-a54x-v1382-linux-kernel').read_bytes()
    assert sha(baseline_boot) == BOOT_SHA and sha(baseline_payload) == PAYLOAD_SHA
    assert baseline_boot[4096:4096 + len(baseline_payload)] == baseline_payload
    if not args.verify_only:
        entries = newc((BASE / 'rootfs.cpio').read_bytes())
        modules, updates = changed_entries()
        for name, data in updates.items():
            mode = 0o100755 if name in SCRIPTS or name in ('fbterm', 'input-inspect', 'module-insert') else 0o100644
            fields = [0, mode, 0, 0, 1, 0, len(data), 0, 0, 0, 0, len(name) + 1, 0]
            entries[name] = fields, data
        raw = pack_entries(entries)
        prefix = pack_entries({'.': entries['.']})
        assert len(prefix) == 512
        archive = prefix + Zstd().compress(raw)
        assert len(archive) <= SLOT_SIZE, f'Initramfs exceeds preserved slot: {len(archive)}'
        crc = zlib.crc32(archive) & 0xffffffff
        stamp = struct.pack('<III', len(archive), crc, 0x4f495043) + bytes(244)
        payload = bytearray(baseline_payload)
        payload[STAMP:SLOT] = stamp
        payload[SLOT:SLOT + SLOT_SIZE] = archive + bytes(SLOT_SIZE - len(archive))
        boot = baseline_boot[:4096] + payload + baseline_boot[4096 + len(payload):]
        (OUT / PAYLOAD).write_bytes(payload)
        (OUT / IMAGE).write_bytes(boot)
        (OUT / 'initramfs.bin').write_bytes(archive)
        (OUT / 'initramfs.len').write_bytes(stamp)
        (OUT / 'rootfs.cpio').write_bytes(raw)
        shutil.copyfile(ROOT / 'kernel-ref/sboot-fdt-recovery-v1360.dtb', OUT / 'a54x-running-tree-reference.dtb')
        with tarfile.open(OUT / ARCHIVE, 'w', format=tarfile.USTAR_FORMAT) as tf:
            info = tarfile.TarInfo('boot.img')
            info.size, info.mode, info.mtime = len(boot), 0o644, 0
            tf.addfile(info, io.BytesIO(boot))
    report = verify(baseline_boot, baseline_payload)
    sums = ''.join(f'{value}  {name}\n' for name, value in report['sha256'].items())
    if args.verify_only:
        assert (OUT / 'SHA256SUMS').read_text() == sums
    else:
        (OUT / 'SHA256SUMS').write_text(sums)
    (OUT / 'packaging-verification.json').write_text(json.dumps(report, indent=2) + '\n')
    print('PASS LinuxInput-r6: unchanged kernel/DT/boot route, real modules/recorder, rootfs readback, Odin TAR')
    print(f'Image: {OUT / IMAGE}\nOdin AP: {OUT / ARCHIVE}')
    print(f'Initramfs {report["initramfs_bytes"]}/{SLOT_SIZE} bytes. Physical tests: NOT TESTED.')


if __name__ == '__main__':
    main()
