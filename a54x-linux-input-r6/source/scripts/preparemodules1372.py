#!/usr/bin/env python3
"""Collect the Synaptics driver and its loadable-module dependencies."""
from __future__ import annotations

import os
import hashlib
import json
from pathlib import Path
import shutil
import subprocess

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "out-v1372-linux"
BUILD = Path(os.environ.get("KBUILD_OUTPUT", "/home/gycioc/a54x-v1372-kbuild"))
RELEASE = "5.15.180"


def info(path: Path, field: str) -> str:
    return subprocess.check_output(["modinfo", "-F", field, str(path)], text=True).strip()


def main() -> None:
    original = Path('/home/gycioc/a54x')
    original_image = (original / 'arch/arm64/boot/Image').read_bytes()
    if original_image != (ROOT / 'kernel-ref/a54x-kernel-v1369.Image').read_bytes():
        raise SystemExit('The original build does not match the packaged kernel.')
    if (original / '.config').read_bytes() != (BUILD / '.config').read_bytes():
        raise SystemExit('Module and original kernel configurations differ.')
    scan = json.loads((ROOT / 'out-v1373-linux/touch-dependency-scan.json').read_text())
    skipped = scan.get('skipped_optional_softdeps', {})
    candidates = list(BUILD.rglob("synaptics_ts.ko"))
    if len(candidates) != 1:
        raise SystemExit(f"Expected one synaptics_ts.ko, found {len(candidates)}")
    all_modules = {path.stem.replace("-", "_"): path for path in BUILD.rglob("*.ko")}
    root = candidates[0]
    ordered: list[Path] = []
    visiting: set[str] = set()
    included: set[str] = set()

    def visit(path: Path) -> None:
        name = path.stem.replace("-", "_")
        if name in included:
            return
        if name in visiting:
            raise SystemExit(f"Circular module dependency at {name}")
        visiting.add(name)
        softdeps = [n for n in info(path, "softdep").split() if n not in ("pre:", "post:")]
        for dependency in list(filter(None, info(path, "depends").split(","))) + softdeps:
            key = dependency.replace("-", "_")
            if key not in all_modules:
                if dependency in softdeps and dependency in skipped:
                    continue
                raise SystemExit(f"Missing module dependency {dependency} required by {name}")
            visit(all_modules[key])
        visiting.remove(name)
        included.add(name)
        ordered.append(path)

    visit(root)
    release = info(root, "vermagic").split()[0]
    if release != RELEASE:
        raise SystemExit(f"Driver vermagic {release} does not match expected {RELEASE}")
    module_dir = OUT / "modules"
    module_dir.mkdir(parents=True, exist_ok=True)
    versions = {}
    for source in (Path('/home/gycioc/a54x/vmlinux.symvers'), BUILD / 'modules-only.symvers'):
        for line in source.read_text().splitlines():
            fields = line.split()
            if fields:
                crc, symbol = int(fields[0], 16), fields[1]
                if symbol in versions and versions[symbol] != crc:
                    raise SystemExit(f'Conflicting symbol versions: {symbol}')
                versions[symbol] = crc
    names = []
    report = []
    for path in ordered:
        magic = info(path, 'vermagic')
        if magic != info(root, 'vermagic'):
            raise SystemExit(f'Inconsistent vermagic: {path}')
        checked = []
        for line in subprocess.check_output(['modprobe', '--show-modversions', str(path)], text=True).splitlines():
            crc, symbol = line.split()
            if versions.get(symbol) != int(crc, 16):
                raise SystemExit(f'Symbol CRC mismatch: {path.name}: {symbol}')
            checked.append(symbol)
        if 'module_layout' not in checked:
            raise SystemExit(f'Missing module_layout version: {path}')
        destination = module_dir / path.name
        if info(path, 'signer'):
            raise SystemExit(f'Refusing to strip a signed module: {path}')
        subprocess.run(['llvm-strip', '--strip-debug', '-o', str(destination), str(path)], check=True)
        names.append(path.name)
        report.append({'name': path.name, 'source': str(path), 'bytes': destination.stat().st_size,
                       'sha256': hashlib.sha256(destination.read_bytes()).hexdigest(),
                       'vermagic': magic, 'checked_symbol_crcs': len(checked),
                       'depends': info(path, 'depends'), 'softdep': info(path, 'softdep')})
        print(f"{path.name}: {destination.stat().st_size} bytes; depends={info(path, 'depends') or '(built-in only)'}")
    (OUT / "module-load-order.txt").write_text("\n".join(names) + "\n")
    (OUT / 'module-verification.json').write_text(json.dumps(report, indent=2) + '\n')
    (OUT / 'kernel-abi-verification.json').write_text(json.dumps({
        'kernel_sha256': hashlib.sha256(original_image).hexdigest(),
        'kernel_config_sha256': hashlib.sha256((original / '.config').read_bytes()).hexdigest(),
        'kernel_symvers_sha256': hashlib.sha256((original / 'vmlinux.symvers').read_bytes()).hexdigest(),
        'modules_symvers_sha256': hashlib.sha256((BUILD / 'modules-only.symvers').read_bytes()).hexdigest(),
        'module_count': len(report), 'all_symbol_crcs_checked': True,
        'checked_symbol_crcs': sum(m['checked_symbol_crcs'] for m in report),
        'skipped_optional_softdeps': skipped, 'phone_tested': False,
    }, indent=2) + '\n')
    print(f"Prepared {len(names)} module(s), vermagic {release}")


if __name__ == "__main__":
    main()
