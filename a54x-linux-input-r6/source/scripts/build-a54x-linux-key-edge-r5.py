#!/usr/bin/env python3
"""Build an opt-in PMIC key edge-order fix without modifying stock sources."""
import argparse
import difflib
import hashlib
import json
import os
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / 'out-a54x-linux-input-r5'
SRC = ROOT / 'kernel-a54x/Kernel.tar/Kernel'
RELATIVE = 'drivers/input/keyboard/samsung/pmic/s2mpu15_key_8835.c'


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def prepare():
    source = SRC / RELATIVE
    original = source.read_text()
    text = original.replace(
        'static void s2mpu15_keys_power_report_event(struct pmic_button_data *bdata)',
        'static void s2mpu15_keys_power_report_event(struct pmic_button_data *bdata, bool state)')
    assert text != original
    text = text.replace('\tint state = bdata->key_pressed;\n', '')
    text = text.replace('s2mpu15_keys_power_report_event(bdata);',
                        's2mpu15_keys_power_report_event(bdata, bdata->key_pressed);')
    # These callbacks are nested threaded IRQ handlers, executed in sequence by
    # the parent PMIC IRQ thread. An explicit edge value cannot be overwritten
    # while waiting on the shared delayed-work item.
    start = text.index('static irqreturn_t s2mpu15_keys_press_irq_handler(')
    end = text.index('static void s2mpu15_keys_report_state(', start)
    callbacks = text[start:end]
    assert callbacks.count('queue_delayed_work(bdata->irq_wqueue, &bdata->key_work, 0);') == 2
    for name, pressed in (('press', 'true'), ('release', 'false')):
        a = callbacks.index(f'static irqreturn_t s2mpu15_keys_{name}_irq_handler(')
        b = callbacks.find('\nstatic ', a + 1)
        if b < 0:
            b = len(callbacks)
        part = callbacks[a:b]
        old = '\t\t\tqueue_delayed_work(bdata->irq_wqueue, &bdata->key_work, 0);'
        replacement = f'''#ifdef A54X_RAMROOT_INPUT
\t\t\t/* Preserve this physical edge before the next nested IRQ. */
\t\t\ts2mpu15_keys_power_report_event(bdata, {pressed});
\t\t\tif (bdata->button->wakeup)
\t\t\t\tpm_relax(bdata->input->dev.parent);
#else
{old}
#endif'''
        assert part.count(old) == 1
        callbacks = callbacks[:a] + part.replace(old, replacement) + callbacks[b:]
    # In this active RAM environment report each received physical IRQ once;
    # omit the stock suspend heuristic's additional assumed press.
    old = '\t\t\t\tif (bdata->suspended  &&'
    assert callbacks.count(old) == 1
    callbacks = callbacks.replace(old, '#ifndef A54X_RAMROOT_INPUT\n' + old)
    old = '\t\t\t\t\tinput_report_key(bdata->input, button->code, 1);\n\t\t\t\t}'
    assert callbacks.count(old) == 1
    callbacks = callbacks.replace(old, old + '\n#endif')
    # The button local is needed only by that stock suspend heuristic.
    callbacks = callbacks.replace('\t\t\t\tconst struct pmic_keys_button *button = bdata->button;',
                                  '#ifndef A54X_RAMROOT_INPUT\n\t\t\t\tconst struct pmic_keys_button *button = bdata->button;\n#endif')
    text = text[:start] + callbacks + text[end:]
    staged = OUT / 'key-driver-source'
    staged.mkdir(parents=True, exist_ok=True)
    (staged / 's2mpu15_key_8835.stock.c').write_bytes(source.read_bytes())
    target = staged / source.name
    target.write_text(text, newline='\n')
    (staged / 'key-edge-fix.patch').write_text(''.join(difflib.unified_diff(
        original.splitlines(True), text.splitlines(True), fromfile='a/' + RELATIVE, tofile='b/' + RELATIVE)))
    provenance = {'source': RELATIVE, 'original_sha256': sha(source),
                  'modified_sha256': sha(target), 'compile_flag': 'A54X_RAMROOT_INPUT',
                  'scope': 'PMIC threaded key IRQ edge publication; no PMIC registers or shutdown behavior changed',
                  'original_kernel_source_modified': False, 'physical_key_tested': False}
    (OUT / 'key-edge-provenance.json').write_text(json.dumps(provenance, indent=2) + '\n')
    return provenance


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--prepare-only', action='store_true')
    args = parser.parse_args()
    provenance = prepare()
    if args.prepare_only:
        print('Prepared opt-in PMIC key edge variant; stock kernel source preserved')
        return
    if os.name != 'posix' or os.geteuid() != 0:
        raise SystemExit('Build with WSL root; --prepare-only is available on Windows')
    subprocess.run(['python3', str(ROOT / 'scripts/test-a54x-linux-key-edge-r5.py')], check=True)
    import fcntl
    with open('/tmp/a54x-linux-input-r5-kbuild.lock', 'w') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        original = SRC / RELATIVE
        modified = OUT / 'key-driver-source' / original.name
        assert not original.is_mount() and sha(original) == provenance['original_sha256']
        try:
            subprocess.run(['mount', '--bind', str(modified), str(original)], check=True)
            subprocess.run(['runuser', '-u', 'gycioc', '--', 'env', 'A54X_KEYS_EDGE=1',
                            'A54X_KEYS_PREPARE=0', '/bin/bash',
                            str(ROOT / 'scripts/build-a54x-linux-keys-r5.sh')], check=True)
        finally:
            subprocess.run(['umount', str(original)], check=True)
            assert sha(original) == provenance['original_sha256']
        subprocess.run(['python3', str(ROOT / 'scripts/prepare-a54x-linux-keys-r5.py')], check=True)


if __name__ == '__main__':
    main()
