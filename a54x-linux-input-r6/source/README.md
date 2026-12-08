# Galaxy A54 LinuxInput-r6 source snapshot

This snapshot contains the sources, patches and build scripts for LinuxInput-r6
for the Samsung Galaxy A54 SM-A546B / Exynos 1380 (A54X / S5E8835). Original
workspace-relative paths are preserved below this directory. The prebuilt Odin
AP TAR and raw IMG are separate release assets.

## Physical status

After receiving the R6 image, the device owner reported: **"NO WAY!!! IT WORKS!"**
This is user-reported physical success. The exact per-key and gesture matrix,
IRQ traces and evdev recordings have not been supplied. Touch dragging/release,
screen edges, two contacts, Volume Up, Volume Down and Power still need individual
recorded results. Original build-time reports and copied R6 documentation retain
their pre-test `NOT TESTED` status; they are historical build evidence.

## Source inventory

- `edk2-exynos/tools/linux-init/`: actual framebuffer frontend, event inspector,
  module insertion helper, R6 init/loader/monitor/snapshot and inherited runtime
  dependencies. `fbterm.c` includes `fbtext.c`.
- `scripts/`: R6 build/tests/integration/audit/package/report scripts, inherited
  R5 build/test scripts and direct helpers. These include the C decoder/renderer
  tests, `package1382.py` Zstd implementation, `verify1382.py` CPIO reader and R5
  ABI-policy helpers. Earlier kernel/module/BusyBox build scripts are included
  for reference.
- `out-a54x-linux-input-r6/driver-source/` and `key-driver-source/`: complete staged
  vendor driver sources, original-to-modified patches and provenance. Source
  copyright/SPDX notices are retained. The source tree is restored after builds.
  No DTS or kernel configuration change is part of R6.
- `out-v1382-linux/display-source/`: inherited display-hold module source and
  Makefile. Generated compiler products and command files are excluded.
- `busybox-source-metadata/`: actual config, license, README, Makefile and
  provenance from the build tree whose BusyBox matches the packed image
  byte-for-byte. Its config is named `config` here; restore it as `.config` when
  rebuilding BusyBox. The upstream comparison found all 2,788 files from the
  BusyBox 1.36.1 source archive unchanged. The config fragment and builder are
  also preserved at `out-v1372-linux/busybox.config` and
  `scripts/buildbusybox1372.py`.
- `licenses/`: original Linux and edk2-exynos license notices. The original
  Samsung vendor kernel archive and upstream BusyBox archive are separate
  source release assets. `kernel-a54x/README_Kernel.txt` contains the vendor's
  S5E8835 build instructions.

## Build prerequisites and reproduction limits

These scripts reproduce the existing development build from pinned baselines.
A standalone source checkout is insufficient. They require the original
`out-a54x-linux-input-r5/` outputs, `out-v1382-linux/` boot wrapper/rootfs/modules,
`out-v1378-linux/busybox`, `kernel-ref/` Image/DTB and the unpacked Samsung
`kernel-a54x/Kernel.tar/Kernel` source. Full final preservation checks also expect
the previous NativeInput-r4 artifacts. This source snapshot does not replace
these existing binary inputs or the configured kernel build cache.

Kernel module builds and the full ABI audit additionally require the configured
trees currently named `/home/gycioc/a54x` and `/home/gycioc/a54x-v1372-kbuild`,
including vmlinux, generated headers, symbol versions and matching Image/config.
Paths must be adapted to another host. The module builder uses Linux bind mounts,
serializes shared-cache access and needs root for its temporary source overlay.
It restores original source files and checks their hashes afterward.

Run the documented sequence from the reconstructed workspace root in Linux/WSL
with Python 3, GCC, static AArch64 GCC, Clang/LLVM, kmod tools, QEMU user emulation
and libzstd. See `edk2-exynos/docs/A54X_LINUX_INPUT_R6.md` for commands and the
phone test procedure. `source-manifest.json` hashes every snapshot file;
`original-file-map.json` identifies copied workspace files. Original source
bytes, build artifacts and test reports have not been modified.

The exact delivered TAR SHA-256 is
`1a10b86af5eb347ecd6775753d4cd797c7c119c55712088ab4ffcbdd7e05f447`.
The raw IMG SHA-256 is
`08a7793e2e4ec338db95a7aaa8a9e06ffc5859d72040507b2db66e29faf05e7c`.
The release preserves the kernel, DT and boot route; changes are confined to the
reserved initramfs and its length/CRC stamp.
