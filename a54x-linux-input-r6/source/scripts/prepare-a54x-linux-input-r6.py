#!/usr/bin/env python3
"""Stage the verified R5 input baseline without changing prior releases."""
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
    assert sha(BASE / 'boot-a54x-linux-input-r5.tar') == '74b2c0b87f5e242fec3029255be90ef4a7330c616bb6a315dc4bb0f4723180f9'
    assert sha(BASE / 'boot-a54x-linux-input-r5.img') == '6f205a9bef0c5e810eb8832d7f9d3eb1da72105e03e63223ff4ed87011c1a183'
    OUT.mkdir(exist_ok=True)
    preserve = OUT / 'previous-release-sha256.json'
    hashes = {p.relative_to(BASE).as_posix(): sha(p) for p in sorted(BASE.rglob('*')) if p.is_file()}
    if preserve.exists():
        assert json.loads(preserve.read_text()) == hashes, 'R5 changed since R6 preparation'
    else:
        preserve.write_text(json.dumps(hashes, indent=2) + '\n')
    names = ['module-verification.json', 'module-load-order.txt', 'kernel-abi-verification.json',
             'kernel.config', 'key-build-modules-only.symvers', 'vmlinux.symvers', 'modules-only.symvers',
             'key-edge-host-tests.json', 'key-edge-provenance.json', 'key-module-verification.json',
             'input-inspect-tests.json', 'input-inspect-tests.log', 'input-inspect',
             'touch-legacy-axis-tests.json', 'touch-driver-build.json',
             'a54x-running-tree-reference.dtb', 'a54x-running-tree-reference.dts']
    names += [p.relative_to(BASE).as_posix() for folder in ('modules', 'key-driver-source')
              for p in (BASE / folder).rglob('*') if p.is_file()]
    manifest = json.loads((BASE / 'module-verification.json').read_text())
    assert len(manifest) == 43
    for item in manifest:
        assert sha(BASE / 'modules' / item['name']) == item['sha256']
    for name in names:
        target = OUT / name
        target.parent.mkdir(parents=True, exist_ok=True)
        if not target.exists():
            shutil.copyfile(BASE / name, target)
    print('Staged verified R5 baseline for R6; prior release hashes recorded; no prior outputs changed')


if __name__ == '__main__':
    main()
