#!/usr/bin/env python3
"""Test the real decoder on host and ARM. Synthetic fixtures are never phone evidence."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent.parent
SOURCE = ROOT / "edk2-exynos/tools/linux-init/linux-input-inspect.c"
TEST = ROOT / "scripts/test-linux-input-inspect.c"

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, default=ROOT / "out-a54x-linux-input-r5")
    args = parser.parse_args()
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    flags = ["-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror"]
    gcc, cross, qemu = (shutil.which(n) for n in ("gcc", "aarch64-linux-gnu-gcc", "qemu-aarch64"))
    assert gcc and cross and qemu, "Run in configured WSL with gcc, ARM gcc and qemu-user"
    checks = []
    with tempfile.TemporaryDirectory(prefix="a54x-input-inspect-") as temporary:
        base = Path(temporary)
        tree = base / "sys"
        def node(path, compatible=None, driver=None):
            path.mkdir(parents=True, exist_ok=True)
            if compatible:
                (path / "of_node").mkdir(exist_ok=True)
                (path / "of_node/compatible").write_bytes(compatible.encode() + b"\0")
            if driver:
                target = tree / "drivers" / driver
                target.mkdir(parents=True, exist_ok=True)
                (path / "driver").symlink_to(target)
        node(tree / "touch/5-004b", "synaptics,synaptics_ts", "synaptics_ts")
        node(tree / "wrongtouch/5-004b", "synaptics,synaptics_ts-wrong", "synaptics_ts")
        node(tree / "gpio", "gpio-keys", "gpio-keys")
        node(tree / "pmic", "samsung,s2mpu15mfd")
        node(tree / "pmic/keys", driver="s2mpu15-power-keys")
        node(tree / "fake", "samsung,s2mpu15mfd-extra")
        node(tree / "fake/keys", driver="s2mpu15-power-keys")
        for compiler, mode, extra, prefix in (
            (gcc, "native_asan_ubsan", ["-fsanitize=address,undefined", "-fno-omit-frame-pointer"], []),
            (cross, "aarch64_qemu", ["-static"], [qemu]),
        ):
            binary = base / f"decoder-{mode}"
            subprocess.run([compiler, *flags, *extra, str(TEST), "-o", str(binary)], check=True)
            run = base / mode
            run.mkdir()
            result = subprocess.run([*prefix, str(binary), str(run), str(tree)], check=True, capture_output=True, text=True, timeout=30)
            print(result.stdout, end="")
            report = json.loads((run / "input-report.json").read_text())
            assert report["physical_verified"] is False
            assert report["components"][0]["event_evidence"] == "EVENT_SEQUENCE_OBSERVED"
            assert report["components"][0]["maximum_contacts"] == 2
            assert report["components"][0]["presses"] == 2 and report["components"][0]["releases"] == 2
            assert report["components"][0]["cycles"] == 2 and report["components"][0]["losses"] == 1
            lines = (run / "input-summary").read_text().splitlines()
            assert len(lines) == 4 and all(len(line) <= 53 for line in lines)
            for name in ("input-events.jsonl", "input-events.previous.jsonl"):
                path = run / name
                assert path.stat().st_size <= 256 * 1024 + 8192
                for line in path.read_text().splitlines():
                    row = json.loads(line)
                    assert row["record"] == "event" and row["event"] == "unit-test"
            checks.append(mode)
        binary = out / "input-inspect"
        subprocess.run([cross, "-std=c11", "-Os", "-static", "-s", "-Wall", "-Wextra", "-Werror",
                        "-Wl,--build-id=none,-z,max-page-size=4096", str(SOURCE), "-o", str(binary)], check=True)
        empty = base / "inventory"
        empty.mkdir()
        result = subprocess.run([qemu, str(binary), "--sys", str(tree), "--dev", str(base),
                                 "--run", str(empty), "--once"], check=True, capture_output=True, text=True, timeout=10)
        inventory = json.loads((empty / "input-report.json").read_text())
        assert inventory["physical_verified"] is False and inventory["devices"] == []
        assert all(c["event_evidence"] == "NOT_TESTED" and not c["detected"] for c in inventory["components"])
        assert len((empty / "input-summary").read_text().splitlines()) == 4
        for arguments in (["--seconds", "0"], ["--seconds", "-1"], ["--seconds", "1evil"], ["--bad"]):
            result = subprocess.run([qemu, str(binary), *arguments], capture_output=True, timeout=10)
            assert result.returncode == 2
        checks.append("actual_static_arm_cli_inventory_and_rejection")
    report = {
        "passed": True, "checks": checks, "phone_hardware_tested": False, "synthetic_decoder_tests_only": True,
        "source_sha256": hashlib.sha256(SOURCE.read_bytes()).hexdigest(),
        "binary_sha256": hashlib.sha256(binary.read_bytes()).hexdigest(), "binary_bytes": binary.stat().st_size,
        "read_only_evdev": True, "no_grab_no_injection_no_power_action": True,
        "idle_and_reopen_never_invent_release": True,
        "same_position_retouch_retains_only_session_observed_coordinates": True,
    }
    (out / "input-inspect-tests.json").write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report, indent=2))

if __name__ == "__main__":
    main()
