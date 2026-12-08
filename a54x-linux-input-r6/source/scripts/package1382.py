#!/usr/bin/env python3
"""Package the real touch modules with the existing kernel; run in WSL.

A small uncompressed newc archive satisfies the unchanged firmware's CPIO
header gate. The next archive is a Zstandard-compressed newc root filesystem,
which the original kernel's initramfs parser and CONFIG_RD_ZSTD support.
"""
import ctypes
import ctypes.util
import hashlib
import io
import json
from pathlib import Path
import runpy
import shutil
import struct
import tarfile
import tempfile
import zlib

ROOT = Path(__file__).resolve().parent.parent
BASE = ROOT / 'out-v1370-linux'
STAGE = ROOT / 'out-v1382-linux'
OUT = ROOT / 'out-v1382-linux'
INIT = ROOT / 'edk2-exynos/tools/linux-init'
STAMP, SLOT, SLOT_SIZE = 0x217FF00, 0x2180000, 0x200000
KERNEL_SHA256 = '16233c2161e3d93dbe8109a75f09fa598d91fafa9c36d589898e1659c58ecfad'


class Zstd:
    def __init__(self):
        name = ctypes.util.find_library('zstd')
        if not name:
            raise RuntimeError('Run packaging in WSL with the installed libzstd.')
        self.lib = ctypes.CDLL(name)
        for name, args, result in (
                ('ZSTD_compressBound', [ctypes.c_size_t], ctypes.c_size_t),
                ('ZSTD_compress', [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_int], ctypes.c_size_t),
                ('ZSTD_decompress', [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_size_t], ctypes.c_size_t),
                ('ZSTD_isError', [ctypes.c_size_t], ctypes.c_uint),
                ('ZSTD_getErrorName', [ctypes.c_size_t], ctypes.c_char_p)):
            fn = getattr(self.lib, name); fn.argtypes = args; fn.restype = result

    def check(self, result):
        if self.lib.ZSTD_isError(result):
            raise RuntimeError(self.lib.ZSTD_getErrorName(result).decode())
        return result

    def compress(self, data):
        source = ctypes.create_string_buffer(data, len(data))
        output = ctypes.create_string_buffer(self.lib.ZSTD_compressBound(len(data)))
        length = self.check(self.lib.ZSTD_compress(output, len(output), source, len(data), 19))
        return output.raw[:length]

    def decompress(self, data, size):
        source = ctypes.create_string_buffer(data, len(data))
        output = ctypes.create_string_buffer(size)
        length = self.check(self.lib.ZSTD_decompress(output, size, source, len(data)))
        assert length == size
        return output.raw[:length]


def digest(data):
    return hashlib.sha256(data).hexdigest()


def main():
    OUT.mkdir(exist_ok=True)
    baseline = (BASE / 'uefi-a54x-v1370-linux-kernel').read_bytes()
    old_boot = (BASE / 'boot-v1370-linux.img').read_bytes()
    assert digest(old_boot) == 'e1a22a3c003e830a3a43dd9c67f7195022064836159d48fdb02d3f249a17a645'
    assert len(baseline) == 0x2380000 and old_boot[4096:4096 + len(baseline)] == baseline
    abi = json.loads((STAGE / 'kernel-abi-verification.json').read_text())
    assert abi['kernel_sha256'] == KERNEL_SHA256 and abi['all_symbol_crcs_checked']
    config = (STAGE / 'kernel-v1369.config').read_text()
    assert 'CONFIG_RD_ZSTD=y' in config and 'CONFIG_DECOMPRESS_ZSTD=y' in config
    modules = (STAGE / 'module-load-order.txt').read_text().splitlines()
    verification = json.loads((STAGE / 'module-verification.json').read_text())
    assert modules == [m['name'] for m in verification] and len(modules) == abi['module_count']
    for entry in verification:
        assert '/' not in entry['name'] and '\\' not in entry['name']
        assert digest((STAGE / 'modules' / entry['name']).read_bytes()) == entry['sha256']
    links = {f'bin/{name}': 'busybox' for name in (
        'sh', 'mount', 'umount', 'cat', 'ls', 'echo', 'sleep', 'dmesg', 'tail', 'head',
        'grep', 'mkdir', 'df', 'ps', 'free', 'date', 'pwd', 'whoami', 'uname', 'tty', 'clear')}
    links.update({'sbin/insmod': '../bin/busybox', 'sbin/mdev': '../bin/busybox'})
    devices = {'dev/console': (5, 1), 'dev/null': (1, 3), 'dev/zero': (1, 5),
               'dev/tty': (5, 0), 'dev/kmsg': (1, 11), 'dev/ptmx': (5, 2), 'dev/mem': (1, 1), 'dev/fb0': (29, 0)}
    executables = ('init', 'bin/busybox', 'fbterm', 'etc/boot-success.sh', 'etc/touch-status.sh', 'etc/load-touch.sh', 'etc/touch-monitor.sh')
    pack = runpy.run_path(str(INIT / 'mkrootfs.py'))
    with tempfile.TemporaryDirectory(prefix='a54x-v1382-') as temporary:
        tree = Path(temporary)
        for name in ('bin', 'sbin', 'dev/pts', 'dev/input', 'proc', 'sys', 'run', 'tmp', 'etc', 'root', 'lib/modules'):
            (tree / name).mkdir(parents=True, exist_ok=True)
        shutil.copyfile(STAGE / 'busybox', tree / 'bin/busybox')
        shutil.copyfile(OUT / 'fbterm', tree / 'fbterm')
        for source, target in (('minimal-init-v1382.sh', 'init'), ('boot-success.sh', 'etc/boot-success.sh'),
                               ('touch-status-v1382.sh', 'etc/touch-status.sh'),
                               ('load-touch-v1382.sh', 'etc/load-touch.sh'),
                               ('touch-monitor-v1382.sh', 'etc/touch-monitor.sh')):
            content = (INIT / source).read_bytes().replace(b'\r\n', b'\n')
            assert content.startswith(b'#!/bin/sh\n') and b'\r' not in content
            (tree / target).write_bytes(content)
        (tree / 'lib/modules/load_order').write_text(''.join(name + '\n' for name in modules))
        for name in modules:
            shutil.copyfile(STAGE / 'modules' / name, tree / 'lib/modules' / name)
        raw, items = pack['build'](str(tree), links, executables, devices)
    prefix = pack['entry']('.', 0o040755, b'', 1, 2) + pack['entry']('TRAILER!!!', 0, b'', 0, 1)
    prefix += bytes((-len(prefix)) % 512)
    assert len(prefix) == 512
    codec = Zstd()
    compressed = codec.compress(raw)
    assert compressed[:4] == b'\x28\xb5\x2f\xfd' and codec.decompress(compressed, len(raw)) == raw
    archive = prefix + compressed
    assert len(archive) <= SLOT_SIZE, f'Initramfs needs {len(archive)} bytes, slot holds {SLOT_SIZE}'
    crc = zlib.crc32(archive) & 0xffffffff
    stamp = struct.pack('<III', len(archive), crc, 0x4F495043) + bytes(244)
    payload = bytearray(baseline)
    payload[STAMP:SLOT] = stamp
    payload[SLOT:SLOT + SLOT_SIZE] = archive + bytes(SLOT_SIZE - len(archive))
    assert payload[:STAMP] == baseline[:STAMP] and payload[SLOT + SLOT_SIZE:] == baseline[SLOT + SLOT_SIZE:]
    boot = bytearray(old_boot)
    boot[4096:4096 + len(payload)] = payload
    assert len(boot) == len(old_boot) and boot[:4096] == old_boot[:4096]
    OUT.mkdir(exist_ok=True)
    pe = OUT / 'uefi-a54x-v1382-linux-kernel'
    image = OUT / 'boot-v1382-linux.img'
    archive_path = OUT / 'boot-v1382-linux.tar'
    pe.write_bytes(payload); image.write_bytes(boot)
    (OUT / 'rootfs.cpio').write_bytes(raw)
    (OUT / 'initramfs.bin').write_bytes(archive)
    (OUT / 'initramfs.len').write_bytes(stamp)
    (OUT / 'init.sh').write_bytes((INIT / 'minimal-init-v1382.sh').read_bytes().replace(b'\r\n', b'\n'))
    (OUT / 'modules').mkdir(exist_ok=True)
    original = Path('/home/gycioc/a54x')
    build = Path('/home/gycioc/a54x-v1372-kbuild')
    for source, target, expected in (
            (original / '.config', 'kernel.config', abi['kernel_config_sha256']),
            (original / 'vmlinux.symvers', 'vmlinux.symvers', abi['kernel_symvers_sha256']),
            (build / 'modules-only.symvers', 'modules-only.symvers', abi['modules_symvers_sha256'])):
        data = source.read_bytes(); assert digest(data) == expected
        (OUT / target).write_bytes(data)
    with tarfile.open(archive_path, 'w', format=tarfile.USTAR_FORMAT) as tf:
        info = tarfile.TarInfo('boot.img')
        info.size, info.mode, info.mtime = len(boot), 0o644, 0
        info.uid = info.gid = 0; info.uname = info.gname = 'root'
        tf.addfile(info, io.BytesIO(boot))
    renderer_checks = json.loads((OUT / 'render-host-tests.json').read_text())
    assert renderer_checks['passed'] and renderer_checks['unchanged_frame_bytes'] == 0
    assert not {'exynos-cpupm.ko', 'mcd-panel.ko'} & set(modules)
    report = {'version': 'v13.82', 'kernel_rebuilt': False, 'kernel_sha256': KERNEL_SHA256,
              'touch_driver_included': True, 'display_before_module_loading': True,
              'touch_overlay': 'fixed header: screen/raw X/Y, pressure or N/A, fingers, frames, probe status',
              'touch_log': '/run/touch.log (bounded RAM log)', 'modules': modules, 'module_count': len(modules),
              'checked_symbol_crcs': abi['checked_symbol_crcs'], 'initramfs_format': 'newc + zstd(newc)',
              'initramfs_prefix_bytes': len(prefix), 'userspace_unpacked_bytes': len(raw),
              'userspace_bytes': len(archive), 'slot_bytes': SLOT_SIZE, 'free_slot_bytes': SLOT_SIZE - len(archive),
              'archive_crc32': f'{crc:08X}', 'boot_image_bytes': len(boot), 'entries': len(items),
              'default_panel_id': '0x00800005 (captured stock ID, passed as sec_common_fn.lcd_id)',
              'full_panel_driver_excluded': True, 'controller_firmware_reflash': False,
              'vendor_cpupm_excluded': True, 'gpio_and_clock_providers_included': True,
              'clock_provider_requires_dss': True, 'post_probe_ready_attribute': 'ramroot_status',
              'probe_host_tests': json.loads((OUT / 'probe-host-tests.json').read_text()),
              'monitor_host_tests': json.loads((OUT / 'monitor-host-tests.json').read_text()),
              'rendering': 'RAM canvas and previous frame; changed scanout spans, cached terminal rows',
              'renderer_host_tests': renderer_checks, 'pty_read_budget_bytes': 65536,
              'event_loop_interval_ms': 16, 'phone_fps_measured': False,
              'previous_phone_result': 'User identifies synaptics_ts.ko as failing to load; exact runtime rejection unavailable',
              'persistent_module_rejection_on_screen': True,
              'module_errno_and_kernel_symbol_captured': True,
              'module_export_audit': json.loads((OUT / 'module-export-audit.json').read_text()),
              'display_supply_consumer': 'a54x_boot_display.ko retains fixed_regulator_vdd_ddi_1p8',
              'display_supply_dt_changed': False,
              'display_supply_voltage_changed': False,
              'display_consumer_tests': json.loads((OUT / 'display-host-tests.json').read_text()),
              'loader_tests': json.loads((OUT / 'loader-host-tests.json').read_text()),
              'module_name_presented_before_insmod': True,
              'gpio_display_consumer_before_pinctrl': True,
              'touch_modules_rebuilt': False,
              'modules_inherited_from': 'v13.80',
              'module_reuse': json.loads((OUT / 'module-reuse.json').read_text()),
              'targeted_normal_reprobe_once': True,
              'targeted_deferred_probe_diagnostics': True,
              'touch_probe_root_cause_confirmed': False,
              'touch_startup_tests': json.loads((OUT / 'touch-start-host-tests.json').read_text()),
              'controller_active_mode_verified_on_startup': True,
              'input_open_propagates_startup_errors': True,
              'automatic_factory_work_skipped': True,
              'irq_report_counters_included': True,
              'atomic_diagnostic_publication': True,
              'event_discovery_uses_validated_allowlist_without_64_limit': True,
              'arm_userspace_tests': json.loads((OUT / 'arm-userspace-tests.json').read_text()),
              'panic_root_cause_confirmed': False,
              'disable_ignore_loglevel_at_runtime': True, 'driver_build': json.loads((OUT / 'driver-build.json').read_text()),
              'baseline': 'v13.70, unchanged outside initramfs stamp and reserved slot',
              'phone_tested': False, 'flashed': False}
    (OUT / 'build-report.json').write_text(json.dumps(report, indent=2) + '\n')
    for filename in ('fbterm.c', 'fbtext.c', 'minimal-init-v1382.sh', 'load-touch-v1382.sh',
                     'boot-success.sh', 'touch-status-v1382.sh', 'touch-monitor-v1382.sh'):
        shutil.copyfile(INIT / filename, OUT / filename)
    (OUT / 'README.md').write_text((ROOT / 'scripts/release-notes1382.md').read_text())
    print(json.dumps(report, indent=2))
    sums = []
    for path in (image, archive_path, pe, OUT / 'initramfs.bin', OUT / 'rootfs.cpio'):
        sums.append(f'{digest(path.read_bytes())}  {path.name}\n')
    (OUT / 'SHA256SUMS').write_text(''.join(sums))
    print(''.join(sums), end='')


if __name__ == '__main__':
    main()
