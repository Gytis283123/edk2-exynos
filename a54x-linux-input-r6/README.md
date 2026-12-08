# Samsung Galaxy A54 LinuxInput-r6

The user reported **"NO WAY!!! IT WORKS!"** on the physical SM-A546B after testing
the R6 image. This release preserves that exact image. A detailed per-button and
multitouch test matrix and independent event capture have not been supplied.

Download `boot-a54x-linux-input-r6.tar` from the
[GitHub release](https://github.com/Gytis283123/edk2-exynos/releases/tag/a54x-linux-input-r6)
and select it in **Odin AP**, using the existing A54 flashing workflow. The TAR
contains only `boot.img`. This build targets **SM-A546B / A54X / Exynos 1380**.
Confirm **MINIMAL LINUX / INPUT-R6** after boot.

R6 loads Synaptics before the four independent PMIC key modules, records the real
module syscall errno, bounds display gates at 60 seconds, and distinguishes
not-yet-attempted loading, insertion failure, registration, binding and readiness.
It retains the previous touch-axis/key-edge fixes and real input-event recorder.
The kernel, DTB and boot route are unchanged; all 110 recorded R5 output files
remain byte-for-byte preserved.

## Source and validation

- `source/` preserves the original workspace layout, scripts, driver adaptations,
  provenance, kernel configuration and third-party license notices.
- The actual userspace sources are also under the repository's `tools/linux-init/`.
- `evidence/` contains the original host/ARM test, module ABI, packaging and
  independent package-review reports. All 43 modules and 1,816 symbol CRC checks
  passed; nine recorded test suites passed, including 78 monitor checks.
- `hardware-status.json` records the later user report. The original build-time
  reports deliberately retain their historical **NOT TESTED** physical status.
- [Technical report](../docs/A54X_LINUX_INPUT_R6.md) gives implementation details,
  checksums, the cached-workspace build procedure and physical test instructions.

The source snapshot documents its exact baseline prerequisites. A fresh clone
alone does not recreate the existing configured kernel/cache trees or pinned
R5/v13.82 artifacts. The release includes the original Samsung kernel source
archive and BusyBox 1.36.1 source archive; modified driver files and exact build
configuration/provenance are in `source/`. Preserve their individual GPL notices.
The original EDK2 license and history remain in this fork.

## Release integrity

`SHA256SUMS` in the release covers every uploaded asset. The flashable TAR is
37,242,880 bytes, SHA-256:

```text
1a10b86af5eb347ecd6775753d4cd797c7c119c55712088ab4ffcbdd7e05f447
```

The initramfs occupies 1,328,875 of its 2,097,152 reserved bytes. No image bytes
were changed for this publication.
