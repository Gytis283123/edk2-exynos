#!/usr/bin/env python3
"""Build a compact static BusyBox for the separate v13.72 touch-test image."""
from __future__ import annotations

import os
from pathlib import Path
import re
import shutil
import subprocess

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "out-v1372-linux"
SOURCE = Path(os.environ.get("BUSYBOX_SRC", "/home/gycioc/busybox-v1372"))
FRAGMENT = OUT / "busybox.config"


def main() -> None:
    if not (SOURCE / "Makefile").is_file():
        raise SystemExit(f"BusyBox source not found at {SOURCE}")
    requested = {
        line.split("=", 1)[0]: line.split("=", 1)[1]
        for line in FRAGMENT.read_text().splitlines()
        if line.startswith("CONFIG_") and "=" in line
    }
    config_path = SOURCE / ".config"
    lines = config_path.read_text().splitlines()
    found: set[str] = set()
    result: list[str] = []
    for line in lines:
        match = re.match(r"(?:# )?(CONFIG_[A-Z0-9_]+)(?:=.*| is not set)$", line)
        if match and match.group(1) in requested:
            key = match.group(1)
            result.append(f"{key}={requested[key]}")
            found.add(key)
        else:
            result.append(line)
    result.extend(f"{key}={value}" for key, value in requested.items() if key not in found)
    config_path.write_text("\n".join(result) + "\n")

    subprocess.run(["make", "oldconfig"], cwd=SOURCE, input=b"\n" * 8192, check=True)
    subprocess.run(["make", "-j2", "ARCH=arm64", "CROSS_COMPILE=aarch64-linux-gnu-"],
                   cwd=SOURCE, check=True)
    binary = SOURCE / "busybox"
    subprocess.run(["aarch64-linux-gnu-readelf", "-h", str(binary)],
                   check=True, stdout=subprocess.DEVNULL)
    program_headers = subprocess.check_output(["aarch64-linux-gnu-readelf", "-l", str(binary)], text=True)
    if "INTERP" in program_headers:
        raise SystemExit("BusyBox unexpectedly depends on a dynamic loader")
    installed = OUT / "busybox"
    shutil.copyfile(binary, installed)
    applet_table = (SOURCE / "include/applets.h").read_text()
    required = {"SH_IS_ASH", "MDEV", "INSMOD", "MOUNT", "MKNOD", "MKDIR", "UNAME", "TTY", "LS"}
    enabled = {name for name in required if re.search(rf"IF_{name}\s*\(", applet_table)}
    missing = required - enabled
    if missing:
        raise SystemExit(f"BusyBox is missing required applets: {', '.join(sorted(missing))}")
    print(f"Built static AArch64 BusyBox: {installed.stat().st_size} bytes")
    print("Verified required applets: " + ", ".join(sorted(enabled)))


if __name__ == "__main__":
    main()
