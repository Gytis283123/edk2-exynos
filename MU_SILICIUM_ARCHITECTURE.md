# Project Mu-Silicium: A54 architecture and boot-flow notes

Scope: Samsung Galaxy A54 5G SM-A546B (`a54x`), Exynos 1380 / S5E8835. These notes describe the `linux-payload` branch, including v13.31 source and package-build evidence. They do not claim that Linux has been tested on hardware.

Evidence labels:
- **VERIFIED** — directly established by source, a repository artifact, build output, or reported device observation.
- **INFERRED** — a technically supported interpretation that still needs device/runtime evidence.
- **UNKNOWN** — not established yet.

## Executive summary

**VERIFIED:** The device has previously reached an interactive UEFI Shell with v13.4; that is the hardware-proven baseline. The current user-facing identity is **Mu-Silicium UEFI**, set in the firmware vendor, early PrePi banner, BDS version banner, SMBIOS BIOS vendor/version, and v13.31 Shell startup banner. Internal `RenegadePkg` names and upstream attribution remain as implementation provenance and are not shown as the product label. The `linux-payload` branch is experimental, not the Shell baseline. v13.31 builds a header-v4 Android boot image containing a PE32+ AArch64 BootShim/EDK2 image, embedded FAT ESP, Tiano-compressed stock kernel Image, and recovery-derived FDT. The structural/package verifier passes 128 checks; 19 additional handoff/BDS/branding integration checks pass.

**VERIFIED:** The intended kernel path is the Linux arm64 EFI stub, not a direct jump to the arm64 Image entry. A54xLinuxDxe decompresses the Image, installs an FDT configuration table, calls UEFI `LoadImage()`/`StartImage()`, and supplies a command line through `EFI_LOADED_IMAGE_PROTOCOL.LoadOptions` as UTF-16.

**VERIFIED in source/build:** v13.31 replaces the EndOfDxe callback handoff with a protocol published by A54xLinuxDxe and called from `PlatformBootManagerAfterConsole()`. The driver checks `EfiGetCurrentTpl()` and refuses to begin unless it is `TPL_APPLICATION`; it logs CurrentEL and each major return status. The audit validates FDT headers/initrd ranges, inspects a bounded pre-allocation memory-map snapshot for overlap with advertised initrd ranges, validates PE32+ AArch64 metadata, checks `HandleProtocol()` errors, adds `efi=debug`, observes the EDK II ExitBootServices-failed event when available, and restores the previous FDT configuration table/unloads the loaded image if `StartImage()` returns. These are implementation/build facts, not evidence of runtime execution. **User-reported hardware observation:** v13.31 displayed text resembling SEC-log/boot diagnostics, reached an actual `Shell>` prompt, and did not reach Linux. The latest audit build has not been device-tested; exact failure stage remains unknown.

**INFERRED, high priority:** The packaged recovery DTB advertises an initrd at `0x85100000..0x87e7bde4`, inside the platform's Conventional-memory region `0x82600000..0x90000000`. DXE may reuse that range. The live FDT and active ramdisk ownership must be established before any change to the map or DTB.

**VERIFIED:** Exynos 1380 UFS support is not ported in this UEFI tree. Kernel entry, root filesystem and userspace are distinct milestones; no working physical storage/root path is established.

## Boot flow

1. **Android boot packaging / S-Boot / ABL — VERIFIED from project notes and payload tooling.** The target is an Android 13 GKI 2.0 device with a v4 kernel-only `boot` image and separate `init_boot`. `tools/make-pe-wrap.py` uses the stock kernel PE header shape; `tools/mkbootimg.py` wraps the PE image as the v4 `boot.img` kernel. The build scripts emit tar files containing `boot.img`.
2. **PE loader to BootShim — VERIFIED in source.** `tools/BootShim/BootShim.S` is placed at entry RVA `0x02100000`. Its `SHAPE_MODE` path computes the FD relative to itself, validates the FV signature, stores the verified FD address at `0x80000008`, restores the original x0 FDT pointer, and branches into the in-place EDK II FV.
3. **PrePi / DXE — VERIFIED in source; runtime placement may vary.** `PlatformPeiLib.c:PlatformGetFvBase()` searches down from its PC for a plausible FV rather than relying solely on a fixed PCD. `PlatformMemoryMapLib.c` describes DRAM, in-place firmware, ESP, stack/vectors, a reserved payload window, and DXE conventional-memory pool. These static assumptions must remain aligned with actual handoff.
4. **BDS launch — VERIFIED in source/build, UNKNOWN at runtime.** `PlatformBootManagerAfterConsole()` in `Platform/RenegadePkg/Library/PlatformBootManagerLib/PlatformBm.c` locates `gRenegadeA54xLinuxBootProtocolGuid` and invokes its `Start` method. A54xLinuxDxe installs that protocol during its DXE entry point. The previous EndOfDxe/TPL_CALLBACK launch was removed. If the handoff returns, BDS continues its normal splash, boot-option registration and Shell path. Runtime invocation and TPL have not been measured on device. The user reports that the Shell was reached and Linux did not take over; the exact handoff stage remains unknown.
5. **Embedded blob discovery — VERIFIED as implemented; runtime address still needs hardware confirmation.** The driver first reads BootShim's FD word at `0x80000008` and validates `_FVH`; otherwise it searches for the `A54XESP!` header. It derives ESP/kernel/DTB addresses from FD-relative offsets. It copies the packed kernel and DTB into `0x81000000..0x82600000`, marked Reserved in the map, before decompression.
6. **Linux EFI stub — VERIFIED in kernel source/config.** The embedded stock kernel has `CONFIG_EFI_STUB=y`, `CONFIG_EFI=y`. The stub obtains a DTB from the UEFI configuration table GUID, converts UTF-16 LoadOptions to an ASCII/Linux command line, relocates the kernel if needed, optionally loads an initrd via Linux LoadFile2 or an enabled command-line loader, creates a new FDT, exits boot services, and enters `efi_enter_kernel()` which branches to `primary_entry` with FDT in x0.
7. **Linux beyond entry — UNKNOWN.** No proof yet that v13.31 reaches `primary_entry`, runs early kernel initialization, brings up a console, mounts root or reaches userspace.

## Payload and layout (v13.31 package)

- **VERIFIED:** BootShim entry RVA `0x02100000`; PE `SizeOfImage` / arm64 `image_size` `0x021c0000`.
- **VERIFIED:** FD RVA `0x11000`; FD-relative payload offsets: ESP `0x700000`, packed kernel `0x107f000`, DTB `0x20ff000`.
- **VERIFIED:** Packed kernel bytes `0x01057968`; decompressed stock Image file `0x0248aa00`; arm64 header `image_size` `0x02700000`.
- **VERIFIED:** FDT total size `0x6c13c`, valid FDT magic.
- **VERIFIED:** Relocation window `0x81000000..0x82600000`; kernel copy begins `0x81000000`; DTB copy begins `0x82100000`; both fit with room remaining.
- **VERIFIED:** DXE pool `0x82600000..0x90000000`, Conventional according to this platform map. This is allocator-visible memory.
- **UNKNOWN:** Actual runtime map after DXE allocations and whether allocator reused ABL/S-Boot initrd pages.

## DTB and initrd handling

**VERIFIED:** The packaged DTB is `sboot-fdt-recovery.dtb`; it is not dynamically obtained from BootShim's x0 handoff slot by A54xLinuxDxe. Parsing found `/chosen/linux,initrd-start = 0x85100000` and `/chosen/linux,initrd-end = 0x87e7bde4` in that blob. The new source also reads the original FDT pointer from `PcdDeviceTreeStore` (the slot populated at handoff), parses its advertised initrd properties when valid, and reports map descriptor overlaps for both candidate ranges before the large kernel allocation.

**VERIFIED:** In this defconfig, `CONFIG_BLK_DEV_INITRD=y`, but `CONFIG_EFI_GENERIC_STUB_INITRD_CMDLINE_LOADER` is disabled. Linux's EFI stub attempts the Linux-specific LoadFile2 path first; the A54x ESP driver deliberately publishes no BlockIo device in Linux mode, and no Linux `LoadFile2` provider was found in the included platform drivers. Current command line has no `initrd=` argument.

**INFERRED:** With no EFI-loaded initrd, the stub's FDT update code may leave existing `linux,initrd-*` properties unchanged. Linux then reads addresses from the recovery DTB. If these do not identify the ramdisk loaded for this ABL boot, Linux may fail to find or unpack its initrd. The firmware Conventional-memory pool includes these addresses, so DXE allocations may also reuse them. The new report is only a snapshot: it cannot prove prior ownership, contents, or whether an advertised initrd is still intact, and it does not reserve that range.

**UNKNOWN:** Whether ABL loads the stock init_boot/vendor_boot ramdisk at these exact addresses on the intended path; whether the recovery DTB matches that boot; whether those bytes survive DXE allocations. Do not edit the DTB speculatively: capture/inspect the live x0 FDT and actual memory ranges, or redesign the handoff to use the live FDT and a UEFI-owned initrd.

## Drivers and platform support

- **VERIFIED:** FDF includes A54xLinuxDxe, A54xEspDxe, FAT, DiskIo and PartitionDxe. The ESP is an embedded FAT16 image in PE padding, not a physical partition.
- **VERIFIED:** In Linux mode A54xEspDxe intentionally does not publish the embedded ESP as BlockIo, so the kernel EFI stub cannot use that ESP through ordinary filesystem protocols unless a dedicated LoadFile2/initrd provider is added.
- **VERIFIED:** FDF has USB bus, mouse and mass-storage protocol drivers but no A54x host-controller driver and no USB keyboard driver. They do not establish working USB storage/input.
- **VERIFIED:** UFS DXE support is commented out as unported; no A54x UFS block device is present.
- **VERIFIED:** FDF includes platform GIC, timer, console, shell, framebuffer and other inherited DXE components. This does not prove each hardware block is functional under Linux or UEFI.
- **UNKNOWN:** UFS controller initialization, PMIC/ACPM, touchscreen, Wi-Fi, USB host and the complete Linux board-driver path remain unproven for a standalone Linux userspace boot.

## Build, packaging, and history

- **VERIFIED:** `scripts/v1331-linux.sh` builds DEBUG/AARCH64/GCC5, Tiano-compresses the stock kernel, builds a Linux-mode ESP, emits a PE-wrapped payload and Android boot v4 tar, and invokes `scripts/verify1331.py`.
- **VERIFIED:** latest v13.31 branding + audit DEBUG build completed; 128 inherited package/layout checks and 19 handoff/BDS/branding integration checks passed with no failures. Checks cover source/static wiring, linked BDS diagnostics, package structure and Mu-Silicium labels in active firmware/PrePi/BDS/SMBIOS/Shell, but not DXE scheduling, hardware boot, `ExitBootServices()` or Linux operation.
- **VERIFIED:** latest v13.31 tar MD5 `2b6d9287cdfc88c2d7c8eed75580d6f4`; image MD5 `34d84fb147dcf794a46f9e7442764cc0`; payload MD5 `87c9f1310cc4280c5c256407c1a97c54`; FD MD5 `8bacdbe0b6417fce43158445e74d3765`. Outputs are in `out-v1331-linux/`.
- **VERIFIED:** v13.30 tar and image remain separate in `out-v1330-linux/`, with MD5s `9059147fd016c7bda13ffcc568130959` and `a9464f7b950b9a05063946c77e1c47bd` respectively.
- **VERIFIED:** Git repository is `edk2-exynos`, branch `linux-payload`, HEAD before these working-tree edits `75c2439` (`v13.29: resolve the FD from BootShim word, relocate the payload into the Reserved row`). Pre-existing submodule changes in `Common/edk2` and `GPLDrivers/Library/SimpleInit` were left untouched.
- **VERIFIED:** Git history tags `v13.14-good` / branch `a54x` at `7a5c17e` as historical Shell baseline. The separate v13.4 artifact was previously tested on hardware and reached an interactive Shell. User additionally reports v13.31 showed SEC-log/boot-diagnostic-like text and reached `Shell>` without reaching Linux. Experimental Linux outputs remain distinct; Shell reachability is not proof of Linux boot.

## Kernel-entry blockers and next evidence

1. **BDS-context launch (source/build VERIFIED; Shell reachability user-reported; invocation UNKNOWN).** The current audit build moves the handoff into `PlatformBootManagerAfterConsole()`, checks/logs TPL and logs each handoff stage, but it has not been tested on hardware. If a physical run is authorized, capture UART/photos around BDS, `LoadImage`, `StartImage`, EFI-stub debug, and ExitBootServices; the historical Shell prompt alone does not locate the failure or prove kernel entry.
2. **Initrd ownership and FDT source (INFERRED priority).** The driver now reads a candidate live FDT pointer from the configured handoff scratch slot and reports advertised initrd ranges alongside a bounded memory-map snapshot. Compare these with actual init_boot/vendor_boot ranges, determine contents and ownership, and only then protect any initrd Linux still needs. The audit is diagnostic only; it does not itself prevent reuse. A final cleanup correction captures the original FDT configuration-table pointer before installing the temporary DTB; the final build and verifier include this correction. No speculative DTB edits.
3. **EFI `LoadImage` / `StartImage` and kernel handoff (UNKNOWN).** With authorization, collect staged screen/UART evidence and determine whether LoadImage returns, StartImage reaches EFI-stub logs, ExitBootServices succeeds, and `efi_enter_kernel` reaches the arm64 entry. Keep physical device operations under explicit authorization.
4. **Kernel early console and board init (UNKNOWN).** Confirm console arguments correspond to a driver enabled for S5E8835 and capture early printk. A screen change alone is not proof of kernel entry.
5. **Initramfs/rootfs and storage (VERIFIED missing UFS; root path UNKNOWN).** Choose a UEFI-provided initrd or boot rootfs over a proven interface. Do not create or repartition storage until layout and recovery plan are established and authorized.

## Safety boundary

No device was flashed or reconfigured by the agent during this work. The user reports booting v13.31, seeing SEC-log/boot-diagnostic-like text, reaching `Shell>`, and not reaching Linux; no photo, UART log, or flash-method details were provided. Keep `out-v134-debug/boot-v134-debug.tar` as a separate, previously hardware-tested Shell artifact; preserve a stock boot backup before any future physical boot-image test. Build and verifier success is not authorization to flash or proof of hardware boot.
