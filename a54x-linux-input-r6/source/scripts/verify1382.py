#!/usr/bin/env python3
"""Read back and verify the delivered boot image and its actual module bytes."""
from pathlib import Path
import hashlib
import json
import stat
import struct
import subprocess
import tarfile
import zlib

from package1382 import BASE, OUT, SLOT, SLOT_SIZE, STAMP, KERNEL_SHA256, Zstd


def newc(blob):
    result = {}; position = 0
    while position + 110 <= len(blob):
        assert blob[position:position + 6] == b'070701'
        fields = [int(blob[position + 6 + i * 8:position + 14 + i * 8], 16) for i in range(13)]
        size, name_size = fields[6], fields[11]
        assert 1 <= name_size <= 4096
        name_end = position + 110 + name_size
        assert name_end <= len(blob) and blob[name_end - 1] == 0
        name = blob[position + 110:name_end - 1].decode()
        start = (name_end + 3) & ~3; end = start + size
        assert end <= len(blob)
        position = (end + 3) & ~3
        if name == 'TRAILER!!!':
            assert size == 0 and not any(blob[position:])
            return result
        assert name not in result and not name.startswith('/') and '..' not in Path(name).parts
        result[name] = (fields, blob[start:end])
    raise AssertionError('Missing CPIO trailer')


def main():
    report = json.loads((OUT / 'build-report.json').read_text())
    abi = json.loads((OUT / 'kernel-abi-verification.json').read_text())
    verification = json.loads((OUT / 'module-verification.json').read_text())
    boot = (OUT / 'boot-v1382-linux.img').read_bytes()
    original_boot = (BASE / 'boot-v1370-linux.img').read_bytes()
    payload = (OUT / 'uefi-a54x-v1382-linux-kernel').read_bytes()
    original = (BASE / 'uefi-a54x-v1370-linux-kernel').read_bytes()
    assert len(boot) == len(original_boot) == report['boot_image_bytes']
    assert boot[:4096] == original_boot[:4096] and boot[:8] == b'ANDROID!'
    assert boot[4096:4096 + len(payload)] == payload
    assert boot[4096 + len(payload):] == original_boot[4096 + len(payload):]
    assert payload[:STAMP] == original[:STAMP] and payload[SLOT + SLOT_SIZE:] == original[SLOT + SLOT_SIZE:]
    assert report['kernel_sha256'] == abi['kernel_sha256'] == KERNEL_SHA256
    assert report['kernel_rebuilt'] is False and report['touch_driver_included'] is True
    length, crc, tag = struct.unpack_from('<III', payload, STAMP)
    assert 256 < length <= SLOT_SIZE and tag == 0x4F495043
    archive = payload[SLOT:SLOT + length]
    assert archive[:6] == b'070701' and zlib.crc32(archive) & 0xffffffff == crc
    assert archive == (OUT / 'initramfs.bin').read_bytes()
    assert payload[STAMP:SLOT] == (OUT / 'initramfs.len').read_bytes()
    assert not any(payload[SLOT + length:SLOT + SLOT_SIZE])
    assert length == report['userspace_bytes'] and crc == int(report['archive_crc32'], 16)
    assert set(newc(archive[:512])) == {'.'}
    assert archive[512:516] == b'\x28\xb5\x2f\xfd'
    raw = Zstd().decompress(archive[512:], report['userspace_unpacked_bytes'])
    assert raw == (OUT / 'rootfs.cpio').read_bytes()
    entries = newc(raw)
    assert len(entries) - 1 == report['entries']
    config = (OUT / 'kernel.config').read_bytes()
    assert b'CONFIG_RD_ZSTD=y' in config and b'CONFIG_DECOMPRESS_ZSTD=y' in config
    assert hashlib.sha256(config).hexdigest() == abi['kernel_config_sha256']
    for name in ('init', 'bin/busybox', 'fbterm', 'etc/boot-success.sh', 'etc/touch-status.sh', 'etc/load-touch.sh', 'etc/touch-monitor.sh'):
        fields, content = entries[name]
        assert stat.S_ISREG(fields[1]) and fields[1] & 0o111 and content
    assert entries['bin/sh'][1] == b'busybox' and stat.S_ISLNK(entries['bin/sh'][0][1])
    for name, device in {'dev/console': (5, 1), 'dev/null': (1, 3), 'dev/zero': (1, 5),
                         'dev/tty': (5, 0), 'dev/kmsg': (1, 11), 'dev/ptmx': (5, 2), 'dev/mem': (1, 1), 'dev/fb0': (29, 0)}.items():
        fields = entries[name][0]
        assert stat.S_ISCHR(fields[1]) and tuple(fields[9:11]) == device
    for name in ('bin/busybox', 'fbterm'):
        data = entries[name][1]
        assert data[:6] == b'\x7fELF\x02\x01' and struct.unpack_from('<H', data, 18)[0] == 183
        offset = struct.unpack_from('<Q', data, 32)[0]
        size, count = struct.unpack_from('<HH', data, 54)
        assert all(struct.unpack_from('<I', data, offset + i * size)[0] != 3 for i in range(count))
    assert b'\r' not in entries['init'][1] and entries['init'][1] == (OUT / 'init.sh').read_bytes()
    subprocess.run(['/bin/sh', '-n', str(OUT / 'init.sh')], check=True)
    assert entries['fbterm'][1] == (OUT / 'fbterm').read_bytes()
    assert entries['etc/load-touch.sh'][1] == (OUT / 'load-touch-v1382.sh').read_bytes()
    init = entries['init'][1]
    assert b'/bin/sh /etc/load-touch.sh >> /run/modules.log 2>&1 &' in init
    assert b'/sbin/insmod' not in init and b'exec /fbterm' in init
    loader = entries['etc/load-touch.sh'][1]
    assert loader.index(b'while [ ! -e "$RUN/display-ready" ]') < loader.index(b'"$INSMOD" "$MODULES/$module"')
    assert b'$RUN/module-status' in loader and b'$RUN/module-errors' in loader
    assert b'$RUN/module-visible' in loader and b'LOADING $module' in loader
    assert b'display-hold-ready' in loader
    loader_checks = report['loader_tests']
    assert loader_checks['passed'] and loader_checks['packaged_busybox_shell_and_applets_emulated']
    assert hashlib.sha256(loader).hexdigest() == loader_checks['final_loader_sha256']
    assert b'mount -t pstore pstore' in init
    for name in ('init', 'etc/load-touch.sh', 'etc/touch-status.sh', 'etc/boot-success.sh'):
        subprocess.run(['/bin/sh', '-n'], input=entries[name][1], check=True)
    assert report['display_before_module_loading']
    assert b'echo N > /sys/module/printk/parameters/ignore_loglevel' in init
    assert b'/bin/sh /etc/touch-monitor.sh' in init
    assert b'lcd_id=${PANEL_ID#0x}' in loader
    monitor = entries['etc/touch-monitor.sh'][1]
    assert b'ramroot_status' in monitor and b'touch-scan-ready' in monitor and b'touch-ready-events' in monitor
    assert b'4-004b' not in monitor
    assert b'drivers_probe' in loader and b'retry_touch_probe_once' in loader
    assert b'touch-probe-attempted' in loader and b'touch-probe-attempt' in loader
    assert b'retain_module_failure' in loader and b'FIRST FAIL $FIRST_FAILED' in loader
    assert b'module-current-output' in loader and b'module-failure' in monitor
    export_audit = json.loads((OUT / 'module-export-audit.json').read_text())
    assert export_audit == report['module_export_audit'] and export_audit['passed']
    assert export_audit['module_count'] == len(verification)
    assert {m['name']: m['sha256'] for m in export_audit['module_imports']} == {
        m['name']: m['sha256'] for m in verification}
    assert b'driver_override' not in loader and b'fw_devlink' not in loader
    assert b'touch-deferred-reason' in monitor and b'waiting_for_supplier' in monitor
    assert b'touch-supplier-details' in monitor and b'touch-bind-details' in monitor
    assert b'11850000' in monitor and b'11430000' in monitor and b'10040000' in monitor
    assert report['full_panel_driver_excluded'] and not report['controller_firmware_reflash']
    assert abi['build_variant'] == 'A54X_RAMROOT_TOUCH'
    assert 'mcd-panel.ko' not in report['modules']
    assert not {'exynos-cpupm.ko'} & set(report['modules'])
    assert report['vendor_cpupm_excluded']
    i2c_imports = subprocess.check_output(['llvm-nm', '-u', str(OUT / 'modules/i2c-exynos5.ko')])
    assert b'exynos_get_idle_ip_index' not in i2c_imports and b'exynos_update_ip_idle_status' not in i2c_imports
    assert b'i2c_add_numbered_adapter' in i2c_imports and b'devm_request_threaded_irq' in i2c_imports
    renderer_checks = json.loads((OUT / 'render-host-tests.json').read_text())
    assert renderer_checks == report['renderer_host_tests']
    assert renderer_checks['passed'] and renderer_checks['unchanged_frame_bytes'] == 0
    assert renderer_checks['one_character_frame_bytes'] < renderer_checks['screen_bytes'] // 100
    for filename in ('fbterm.c', 'fbtext.c'):
        assert (OUT / filename).read_bytes() == (OUT.parent / 'edk2-exynos/tools/linux-init' / filename).read_bytes()
    for relative, hashes in abi['driver_source_provenance']['sources'].items():
        assert hashlib.sha256((OUT.parent / 'kernel-a54x/Kernel.tar/Kernel' / relative).read_bytes()).hexdigest() == hashes['original_sha256']
        assert hashlib.sha256((OUT / 'driver-source' / Path(relative).name).read_bytes()).hexdigest() == hashes['modified_sha256']
    assert b'get_lcd_info' not in subprocess.check_output(['llvm-nm', '-u', str(OUT / 'modules/sec_common_fn.ko')])
    assert entries['etc/touch-monitor.sh'][1] == (OUT / 'touch-monitor-v1382.sh').read_bytes()
    assert entries['etc/touch-status.sh'][1] == (OUT / 'touch-status-v1382.sh').read_bytes()
    assert b'v13.82' in entries['fbterm'][1] and b'--publish' in entries['fbterm'][1]
    for script_name in ('etc/touch-monitor.sh', 'etc/touch-status.sh'):
        script = entries[script_name][1]
        assert b'tail -1' not in script and b'head -12' not in script and b'tail -40' not in script
    assert b'touch-monitor-heartbeat' in entries['etc/touch-monitor.sh'][1]
    assert b'touch-irq-details' in entries['etc/touch-monitor.sh'][1]
    monitor_checks = report['monitor_host_tests']
    assert monitor_checks['packaged_busybox_shell_and_applets_emulated']
    assert hashlib.sha256(entries['etc/touch-monitor.sh'][1]).hexdigest() == monitor_checks['final_monitor_sha256']
    assert b'irq_entries=%u' in entries['lib/modules/synaptics_ts.ko'][1]
    assert b'irq_last_code=%02x' in entries['lib/modules/synaptics_ts.ko'][1]
    assert b'A54X_TOUCH stage=%s ret=%d' in entries['lib/modules/synaptics_ts.ko'][1]
    assert b'fixed_regulator_vdd_ddi_1p8' in entries['lib/modules/a54x_boot_display.ko'][1]
    assert b'regulator_get_optional' in subprocess.check_output(['llvm-nm', '-u', str(OUT / 'modules/a54x_boot_display.ko')])
    assert b'regulator_enable' in subprocess.check_output(['llvm-nm', '-u', str(OUT / 'modules/a54x_boot_display.ko')])
    assert hashlib.sha256((OUT / 'display-source/a54x_boot_display.c').read_bytes()).hexdigest() == abi['display_consumer_sha256']
    assert json.loads((OUT / 'display-host-tests.json').read_text())['passed']
    dt_checks = json.loads((OUT / 'display-dt-audit.json').read_text())
    assert dt_checks['passed']
    assert json.loads((OUT / 'loader-host-tests.json').read_text())['passed']
    arm_checks = json.loads((OUT / 'arm-userspace-tests.json').read_text())
    assert arm_checks['passed'] and arm_checks['arm_entry_and_renameat_confirmed']
    assert report['arm_userspace_tests'] == arm_checks
    assert report['automatic_factory_work_skipped'] and report['irq_report_counters_included']
    assert json.loads((OUT / 'host-tests.json').read_text())['passed']
    order = (OUT / 'module-load-order.txt').read_text().splitlines()
    assert order == [m['name'] for m in verification] == report['modules']
    assert len(order) == len(set(order)) == abi['module_count'] == report['module_count']
    assert entries['lib/modules/load_order'][1].decode().splitlines() == order
    assert {n for n in entries if n.endswith('.ko')} == {'lib/modules/' + n for n in order}
    positions = {Path(n).stem.replace('-', '_'): i for i, n in enumerate(order)}
    versions = {}
    for filename, expected in (('vmlinux.symvers', abi['kernel_symvers_sha256']),
                               ('modules-only.symvers', abi['modules_symvers_sha256'])):
        data = (OUT / filename).read_bytes()
        assert hashlib.sha256(data).hexdigest() == expected
        for line in data.decode().splitlines():
            fields = line.split()
            if fields: versions[fields[1]] = int(fields[0], 16)
    checked = 0
    for module in verification:
        name = module['name']; path = OUT / 'modules' / name
        content = path.read_bytes()
        assert content == entries['lib/modules/' + name][1]
        assert hashlib.sha256(content).hexdigest() == module['sha256']
        magic = subprocess.check_output(['modinfo', '-F', 'vermagic', str(path)], text=True).strip()
        assert magic == module['vermagic'] and magic.startswith('5.15.180 ')
        for row in subprocess.check_output(['modprobe', '--show-modversions', str(path)], text=True).splitlines():
            value, symbol = row.split(); assert versions.get(symbol) == int(value, 16)
            checked += 1
        for dependency in filter(None, module['depends'].split(',')):
            assert positions[dependency.replace('-', '_')] < positions[Path(name).stem.replace('-', '_')]
        for dependency in module['softdep'].split():
            if dependency in ('pre:', 'post:') or dependency in abi['skipped_optional_softdeps']: continue
            assert positions[dependency.replace('-', '_')] < positions[Path(name).stem.replace('-', '_')]
    assert checked == report['checked_symbol_crcs'] == abi['checked_symbol_crcs']
    for provider in ('pinctrl-samsung-core.ko', 'clk_exynos.ko'):
        assert order.index(provider) < order.index('i2c-exynos5.ko') < order.index('synaptics_ts.ko')
    assert 'dss.ko' in order and 'cmupmucal.ko' in order
    assert order[0:2] == ['a54x_boot_display.ko', 'pinctrl-samsung-core.ko']
    old_modules = OUT.parent / 'out-v1380-linux/modules'
    for name in order:
        assert (OUT / 'modules' / name).read_bytes() == (old_modules / name).read_bytes(), name
    reuse = json.loads((OUT / 'module-reuse.json').read_text())
    assert reuse == report['module_reuse'] and reuse['source_release'] == 'v13.80'
    assert reuse['modules_rebuilt_for_v1382'] is False
    assert reuse['module_sha256'] == {m['name']: m['sha256'] for m in verification}
    startup_tests = json.loads((OUT / 'touch-start-host-tests.json').read_text())
    assert startup_tests['passed'] and report['touch_modules_rebuilt'] is False
    assert report['modules_inherited_from'] == 'v13.80'
    assert startup_tests['source_sha256'] == abi['driver_source_provenance']['sources'][
        'drivers/input/sec_input/synaptics/synaptics_core.c']['modified_sha256']
    for check in ('probe-host-tests.json', 'monitor-host-tests.json'):
        assert json.loads((OUT / check).read_text())['passed']
    with tarfile.open(OUT / 'boot-v1382-linux.tar', 'r') as tf:
        assert tf.getnames() == ['boot.img'] and tf.extractfile('boot.img').read() == boot
    for row in (OUT / 'SHA256SUMS').read_text().splitlines():
        expected, name = row.split(); assert hashlib.sha256((OUT / name).read_bytes()).hexdigest() == expected
    result = {'verified': True, 'module_count': len(order), 'checked_symbol_crcs': checked,
              'initramfs_bytes': length, 'slot_free_bytes': SLOT_SIZE - length,
              'firmware_and_kernel_unchanged': True, 'odin_tar_verified': True,
              'compressed_initramfs_roundtrip': True, 'module_order_verified': True,
              'early_display_and_background_loader_verified': True,
              'touch_telemetry_and_pty_host_tests': json.loads((OUT / 'host-tests.json').read_text()),
              'full_panel_driver_excluded': True, 'ignore_loglevel_disabled_by_init': True,
              'controller_firmware_reflash': False,
              'vendor_cpupm_excluded': True,
              'renderer_host_tests': renderer_checks,
              'panic_root_cause_confirmed': False,
              'explicit_gpio_clock_providers_verified': True,
              'post_probe_readiness_and_dynamic_discovery_verified': True,
              'probe_error_handling_host_tests': json.loads((OUT / 'probe-host-tests.json').read_text()),
              'monitor_host_tests': json.loads((OUT / 'monitor-host-tests.json').read_text()),
              'arm_userspace_tests': arm_checks,
              'irq_instrumentation_and_startup_logs_verified_in_module': True,
              'portable_monitor_scripts_verified_in_image': True,
              'real_display_supply_consumer_verified': True,
              'touch_startup_error_handling_verified': True,
              'touch_startup_host_tests': startup_tests,
              'all_module_bytes_unchanged_from_v1380': True,
              'targeted_normal_reprobe_once': True,
              'targeted_deferred_probe_diagnostics': True,
              'touch_probe_root_cause_confirmed': False,
              'display_and_loader_host_tests': [json.loads((OUT / n).read_text()) for n in ('display-host-tests.json', 'loader-host-tests.json')],
              'phone_tested': False, 'flashed': False}
    (OUT / 'verification.json').write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
