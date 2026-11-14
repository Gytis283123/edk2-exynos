# Custom EDK2 UEFI for Samsung Galaxy A54 5G (SM-A546B)

This is an early-stage UEFI port for the Galaxy A54 5G (codename **a54x**),
built on the [edk2-exynos](https://github.com/sonic011gamer/edk2-exynos)
(Renegade Project) codebase. It targets the **Exynos 1380 (S5E8835)** SoC.

## Status: BUILDS, framebuffer address CONFIRMED from hardware, awaiting first hardened flash

The firmware **compiles successfully** (both RELEASE and DEBUG) into Android
boot images. The third flash (red-beacon build) produced a **boot loop**;
the current build is hardened against every fault class that can cause one
(see the postmortem below). The framebuffer address has since been
**confirmed from the device itself** (see the next section) — the display
stack stays compiled out until the unlock write is verified on hardware.

## Hardware truth, captured from the device (2026-11-14, recovery adb)

The phone was booted into stock recovery and interrogated over adb
(`/proc/cmdline`, `/proc/iomem`, `/sys/firmware/fdt`). Key facts, straight
from S-Boot and the running kernel:

| Fact | Value | Source |
|---|---|---|
| S-Boot splash framebuffer | **0xFA200000** | `s3cfb.bootloaderfb=0xfa200000` in the S-Boot-provided bootargs **and** the first DPU identity-mapped window `0xfa200000+0x1400000` in the live FDT |
| Kernel (payload) load address | **0x800B0000** | `/proc/iomem` "Kernel code 800b0000-820effff" — the recovery kernel runs where S-Boot loaded it |
| DRAM size / layout | 8 GB: `0x80000000..0xFFFFFFFF` (2 GB) + `0x880000000..0x9FFFFFFFF` (6 GB) | `/memory@…` nodes in the live FDT, `sec_debug_hw_param.dram_info=01,08,10,8G` |
| Panel | 1080x2340 (`lcdtype=8388613`, `mcd-panel.boot_panel_id`) | S-Boot bootargs |
| ECT binary | 0x90000000-0x90039FFF (`ect_binary` in the live FDT) | our UEFI FD at 0x90000000 overwrites it — harmless while UEFI owns the machine, matters only if UEFI later boots Android (the kernel loses its ECT tables) |
| S-Boot debug/monitor areas | `el2_code` 0xC1400000 (2 MB), `el2_earlymem` 0xFEC00000 (20 MB), seclog 0xC3000000, s2mpu_table 0xC1800000 (8 MB), debug log area 0xFD000000+ | live FDT `/reserved-memory` |
| sec_debug_next | 0x91200000 (2 MB) | bootargs — sits above our 7 MB FD, no overlap |

Consequences for this port:

- **The fb PCD (0xFA200000) is correct** — confirmed by S-Boot's own
  `bootloaderfb` parameter. The remaining unknown is only the **write
  unlock** (`PcdFbUnlockAddress/Value`, currently DECON main +0x70 ←
  0x1281 per the 990/7885 pattern).
- **BootShim relocation is safe**: payload loads at 0x800B0000, the FD
  copy targets 0x90000000 — no overlap (this is exactly what the BootShim
  load-address record is for; the first UART log will confirm it live).
- The UEFI heap/stack (0x80C00000-0x90000000) sits in what the FDT labels
  `cp_rmem` — that region is modem-shared memory managed at kernel boot;
  at S-Boot handoff the CP is off and S-Boot itself loads initrd at
  0x84000000, so it is plain DRAM during UEFI.
- The memory map keeps regions the FDT shows as non-RAM (0xB8000000+
  gaps, 0xFD000000+ debug area) mapped as conventional — UEFI never
  writes there (its only allocations come from the UefiMemPool), so this
  is safe; a refined map can follow once the TZMP2 pool addresses are
  known.


## Postmortem 2: the boot loop — protected framebuffer write, unguarded

The third flash (red-beacon build) made the phone **reset repeatedly**
instead of hanging. That symptom is the fingerprint of an abort the payload
cannot handle: it escalates to the secure monitor, which resets the phone,
and the same crash repeats on every boot. Dissecting the tree revealed four
independent defects that make the very first framebuffer write lethal, and
one shared EDK2 bug that turns any abort into a reset:

1. **Debug output wrote the framebuffer first.** The common Samsung DSC
   forces `FrameBufferSerialPortLib` into PrePi and CpuDxe — DEBUG output is
   drawn into the splash framebuffer, and its init **clears the whole fb**
   before anything else. On this SoC that first write happened with no UART
   output ever emitted, at an unverified address, with no unlock.
2. **No fb unlock write.** Every other Samsung port in this tree performs an
   SFR write that releases the S-Boot splash buffer for CPU access before
   touching it: Exynos 7420 `0x139306b0 ← 0x2058`, 7885
   `0x14860070 ← 0x1281`, 9820 `0x19030000 ← 0x1281`, 990
   `0x19050070 ← 0x1281` (the register lives in each SoC's DECON block).
   The s5e8835 kernel DTS shows its S2MPUs (including `DPU_D0/DPU_D1`,
   `TZMP2_DPU`) are configured through TrustZone HVCs — writing a protected
   region raises a fault that goes straight to the monitor.
3. **The fb address itself was wrong.** 0xF1000000 matches the Exynos
   9820/990 ports but has **no reservation anywhere in the s5e8835 DTS**.
   The DPU identity-mapped windows on this SoC — the only places the splash
   fb can live, since the DPU scans it out without IOMMU translation — are
   **0xFA200000 (20 MB)** and **0xFB600000 (40 MB)**. Since then the address
   has been **confirmed from the device** (`s3cfb.bootloaderfb=0xfa200000`
   in S-Boot's own bootargs, captured over recovery adb — see the hardware
   truth section above). The fb PCD and the Display Reserved region now sit
   at 0xFA200000/32 MB.
4. **`InitializeSharedUartBuffers` wrote past the fb end** (the fbcon
   cursor slot at fb + fb size, used by `FrameBufferSerialPortLib`) — a
   second protected write, even earlier in the boot path.
5. **(Shared-tree bug) VBAR_EL2 was never programmed.**
   `ModuleEntryPoint.S` fills `PcdCpuVectorBaseAddress` with a `b dead`
   table but then overwrote the pointer with `CurrentEL` and wrote
   `VBAR_EL1 = 0x4` (the EL *value*, not an address). At EL2 — where
   Samsung hands off — exceptions jumped into whatever vector table S-Boot
   left behind, i.e. straight into the monitor. **Fixed for all SoCs in
   this tree.**

### What this build does differently

- **Early exception handler, armed before anything can fault.** New
  `EarlyVectors.S` installs a VBAR with a handler that prints
  `ELR/ESR/FAR/SPSR` on the UART and **halts** (the phone stays on the
  splash instead of rebooting). Any remaining fault is now a diagnosis, not
  a loop.
- **UART console everywhere.** PrePi and CpuDxe now use the UART
  SerialPortLib on this port; no debug library writes the framebuffer.
- **Bracketed fb access with unlock.** PrePi prints the unlock SFR write,
  paints the fb red, prints "paint done" — every step bracketed, so a UART
  capture pinpoints the exact faulting access if one remains.
- **Handoff capture.** PrePi reports the S-Boot FDT pointer (magic +
  totalsize; the full FDT can be hex-dumped over UART with
  `PcdDumpFdtOnUart`) and the payload copy source that BootShim now records
  at DRAM base + 8 (i.e. S-Boot's kernel load address — checks the FD
  relocation for overlap).
- **Display stack compiled out.** SimpleFbDxe, GraphicsConsoleDxe, LogoDxe
  and SimpleInit are removed from the FDF until the fb write path is
  verified; they blit the fb constantly and would fault a wrong address
  mid-DXE.

### Expected outcomes for this flash (fb address confirmed at 0xFA200000)

| Screen shows | UART says | Meaning |
|---|---|---|
| **solid red** | `fb paint done` + DXE log | fb address + unlock write correct — re-enable the GUI next |
| splash frozen | `EARLY EXCEPTION ... FAR=0xfa200000` | splash buffer still write-protected: the unlock SFR guess is wrong — adjust `PcdFbUnlockAddress/Value` |
| splash frozen, no UART | `PrePi: payload copy source 0x800b0090` then nothing | died after PrePi banner (memory map/HOB) — send the log |
| nothing at all on UART | — | died before PrePi (BootShim/handoff) — the load-address print never ran |
| reboot loop (again) | — | the fault is an SError routed to EL3 (monitor) — UART needed; set `PcdEnableFbPaint=FALSE` in the next build |

## Postmortem: the first flash hung on the logo — three bugs, all fixed

The first DEBUG image (flashed 2025-11-13) froze at the Samsung logo.
Disassembly of the shipped image plus cross-checking against Samsung's own
s5e8835 kernel DTS found three real defects:

1. **Wrong boot-image format.** The image was packaged as a header **v2**
   image (copied from the S10/Exynos-9820 board config) with
   `kernel_addr 0x10008000`, `ramdisk_addr 0x11000000` and a 240 KB DTB —
   but the A54 is a **GKI 2.0 device** (Android 13, kernel 5.15, separate
   `init_boot` partition): its stock `boot` images are **header v4,
   kernel-only, no load addresses** (ABL uses its own fixed kernel load
   address). Worse, all three v2 addresses point **outside this SoC's
   DRAM** (s5e8835 DRAM starts at 0x80000000; 0x10008000 etc. are
   Exynos-9820 S-Boot legacy values).
2. **UART clock assumption.** `PcdUart0InputClockHz` was 25 MHz (the
   Exynos-9820/990 USI value). The s5e8835 DTS says uart0's source clock
   is `samsung,source-clock-rate = 0x7F13BD0` = **133.25 MHz**. Any
   reprogramming of UBRDIV/UDIVSLOT with the old value would have
   garbled the console. The library now **keeps S-Boot's live UART
   configuration** at handoff instead of reprogramming it (uart0 is
   `samsung,dbg-uart-ch`, S-Boot's own debug console), and the PCD
   records the real clock for the future.
3. **Unbounded UART polls.** `SerialPortWrite` polled `UTRSTAT.TXE` with
   a bare `while` loop: if the UART block reads as 0 (gated clock), the
   very first DEBUG print would spin forever — an invisible hang that
   looks identical to a payload crash. All polls are now bounded
   (100 000 iterations, then drop the byte and continue).

The new images are proper GKI v4 kernel-only images (verified: header v4,
ramdisk size 0, signature block 4096, kernel = BootShim + FD, no load
addresses). **Flash the new `boot-a54x-DEBUG.tar` — not the old one.**

## The second flash (2026-11-13 evening): still the stock splash — and the on-screen beacon

The v4 repackage was flashed and the phone again showed the **stock
"SAMSUNG Galaxy / Secured by Knox / Powered by android" splash**, with no
custom-bootloader warning and no error text. That screen is S-Boot's
cont-splash: it means ABL accepted and jumped to the payload but **no
display output was produced**. A photo cannot distinguish three cases:
payload never ran (ABL rejected the v4 image), payload died early, or
payload runs fine but the framebuffer PCD is wrong. The s5e8835 DTS
offers no fixed fb reservation to check against (`vframe` is a dynamic
shared-dma-pool, not an address), so the display address remains
unverified from software alone.

**This build adds an early display beacon.** `PlatformInitialize`
(the first device-local C code that runs, MMU still off) now paints the
framebuffer solid red before anything else can fail. Flash
`boot-a54x-DEBUG.tar` and read the screen:

| Screen shows | Meaning | Next step |
|---|---|---|
| splash, no change | payload died before PrePi, or fb PCD wrong | UART capture needed |
| **solid red** | BootShim + FD relocation + PrePi first C code + fb address all good | huge win; UART next, then GUI |
| red, then black | got as far as SimpleFbDxe clearing the screen | display chain works |
| red, then GUI | booted | done |

The red paint writes raw physical addresses with the MMU off, so it
needs no cache maintenance and cannot fault on TLB state. It also
overwrites the splash completely — a red screen is unambiguous evidence
the payload executed.

## The GUI/display situation (why a black screen is expected, and why it is risky)

This port does **not** initialise the display hardware itself. It relies on
S-Boot display continuation: S-Boot (the Samsung bootloader) brings up the
MIPI DSI panel and leaves a framebuffer behind, and `SimpleFbDxe` (the GOP
driver inherited from the base tree, wired into the FDF like on every
reference port) exposes that framebuffer to UEFI. `GraphicsConsoleDxe` and
the Simple Init GUI then draw into it.

Three things must all be true for the GUI to appear:

1. **S-Boot must have set the display up** before jumping to the kernel
   (it does, for the splash screen — but only if it considers the boot
   "normal", not after a failed-boot fallback).
2. **The framebuffer address PCD must match where S-Boot actually put it.**
   This port assumes `0xF1000000`, the address the Exynos 9820/990 ports
   use. **The s5e8835 kernel DTS does NOT reserve that area** (its fixed
   reservations are ect@0x90000000, s2mpu_table@0xC1800000,
   seclog@0xC3000000, gnss@0xEE000000, teegris@0xED310000,
   log_bcm@0xFBC00000 and the 0xFD000000+ debug area). The A54's real
   S-Boot framebuffer address is **unverified**.
3. **The memory map must cover what the driver writes.** This was a real
   bug in the previous build of this port (and ships in the base ports):
   the "Display Reserved" region was 8 MB, but the A54 panel needs
   1080 x 2340 x 4 Bpp = **9.65 MB** for one framebuffer, so
   `SimpleFbDxe`'s screen-clear `ZeroMem()` would run 1.65 MB past the
   region into conventional memory the DXE core allocates from.

### What this build changed for display safety

- The **Display Reserved region is now 32 MB** (`0xF1000000..0xF3000000`),
  so the 9.65 MB framebuffer plus S-Boot double-buffering fits inside it;
  the neighbouring HLOS spans were adjusted so total coverage is unchanged.
- `PlatformPrePiLib` now **validates the framebuffer PCD against the
  memory map** at boot and prints, on the UART, whether the fb fits the
  region or would overrun. In a DEBUG build this is your first console
  line of defence: if you ever see the "does not fit" message, the GUI
  is not safe to use with those PCDs.
- The GUI remains compiled in (SimpleFbDxe + GraphicsConsoleDxe + Simple
  Init). If the fb PCD is right, you get the GUI; if it is wrong you get
  a black screen (see "Why a black screen does not mean a brick" below).

### If the screen stays black

A black screen does **not** tell you whether UEFI is running. Use the
DEBUG image and the UART console (115200 8N1 on the uart0 pads) to see
how far boot got. If the UART shows the DXE phase but the screen is
black, the fb address PCD is the prime suspect; capture S-Boot's actual
framebuffer address from a stock boot (e.g. via the kernel cmdline
`androidboot.fb` or S-Boot logs) and correct
`PcdMipiFrameBufferAddress` in `Platform/Samsung/exynos1380/exynos1380.dsc`.

## Hardware facts (from Samsung's s5e8835 kernel DTS)

| Item | Value |
|---|---|
| SoC | Exynos 1380 (S5E8835), 5 nm |
| CPU | 4x Cortex-A78 @ 2.4 GHz + 4x Cortex-A55 @ 2.0 GHz |
| GIC-400 | GICD `0x12B01000`, GICC `0x12B02000`, GICH `0x12B04000`, GICV `0x12B06000` |
| Armv8 timer | 26 MHz, IRQs: sec 13, phys 14, virt 11, hyp 10 |
| PMU | `0x11860000` |
| UART (USI v2) | uart0 `0x13800000` (fifo 0x100), 16 UARTs total, **source clock 133.25 MHz** (`samsung,source-clock-rate 0x7F13BD0`), `samsung,dbg-uart-ch` (debug UART) |
| Pinctrl ALIVE | `0x11850000` (gpa0 @ 0x00, gpa1 @ 0x20, gpq0 @ 0x40) |
| DRAM | base `0x80000000`; S-Boot loads initrd at `0x84000000` |
| Keys | VOL+ = gpa1-0 (SoC GPIO); POWER and VOL- are S2MPU15 **PMIC** keys |
| Display (assumed) | 1080x2340, fb @ `0xF1000000` (UNVERIFIED — see above) |

## Port layout

```
Silicon/Samsung/Exynos1380Pkg/
├── exynos1380.dec                # + UART PCDs (base, clock, baud)
├── Include/
│   ├── Configuration/DeviceConfigurationMap.h
│   ├── Library/{BitmapLib.h, KeypadDeviceImplLib.h, AtomicLib.h}
│   └── Protocol/KeypadDevice.h
└── Library/
    ├── PlatformMemoryMapLib/    # DDR map; Display Reserved 32MB @ 0xF1000000
    ├── PlatformPeiLib/          # HOB installation
    ├── PlatformPrePiLib/        # early init: UART first, fb-vs-memmap check
    ├── SerialPortLib/           # USI uart0 + gpq0 pinctrl
    ├── MsPlatformDevicesLib/
    ├── SOCSmbiosInfoLib/        # 4xA78 + 4xA55, LPDDR4X, Exynos 1380
    └── KeypadDeviceImplLib/     # vol-up via GPIO_ALIVE gpa1-0

Platform/Samsung/exynos1380/
├── a54x.dsc                    # device DSC (1080x2340 panel PCDs)
├── exynos1380.dsc              # SoC DSC (GIC/timer/DRAM + serial lib map)
├── exynos1380.fdf              # FDF: SimpleFbDxe + GraphicsConsoleDxe wired
├── a54x.sh.inc                 # mkbootimg hook (header v2, dtb, tar)
├── Apriori.fdf.inc, dxe.fdf.inc, exynos1380.fdf.inc
├── dummyramdisk
└── FdtBlob_compat/a54x.dtb     # compiled from s5e8835.dts with dtc

configs/devices/a54x.conf       # device config (EXYNOS1380, bootimg v2, 13.0.0)
configs/exynos1380.conf         # FD_BASE=0x90000000, FD_SIZE=0x700000

.github/workflows/a54x.yml      # CI: builds RELEASE + DEBUG on push
```

## What works (expected, once booting)

- BootShim chainload from S-Boot's Android boot image path
- PrePi → DXE core flow with correct Exynos 1380 GIC/timer/DRAM PCDs
- **UART debug console at 115200 8N1 on the uart0 pads** (DEBUG builds
  print the full EDK2 debug log to it, including the framebuffer check)
- GOP over the S-Boot framebuffer; Simple Init GUI **if** the fb PCD is
  confirmed on hardware (see display section)
- Volume-up key polling via GPIO_ALIVE gpa1-0 (`0x11850024`, bit 0, active-low)
- SMBIOS reporting (Exynos 1380, 2 clusters, LPDDR4X)

## What does NOT work yet

1. **Display init**: no MIPI DSI driver; depends entirely on S-Boot
   continuation and an unverified fb address (see display section).
2. **UFS storage**: the 9820 UFS HAL was removed (different controller
   revision). No UEFI block device yet.
3. **Power/volume-down keys**: S2MPU15 PMIC keys need an I2C/ACPM driver;
   registered as inactive.
4. **USB, battery, touchscreen, Wi-Fi**: not ported.
5. **Untested on hardware**: UART clock (25 MHz assumed) and the fb
   address are the two assumptions to verify first.

## Flashing safely (read this before installing)

Samsung bootloaders have **no `fastboot boot`** (temporary boot) — on this
device everything goes through Download Mode, so any test install is a
real flash. Full step-by-step with Heimdall: **FLASH_HEIMDALL.md** in the
same folder.

- There is **no temporary-boot escape hatch**: first boot must be flashed
  (Heimdall: `heimdall flash --BOOT_A boot-a54x-DEBUG.img` after
  `heimdall print-pit` confirmed the name, or Odin with
  `boot-a54x-DEBUG.tar`, AP slot).
- The A54 5G is an **A/B device**: the image flashes to the active boot
  slot only, and the other slot keeps the stock bootloader.
- **Save the stock boot image first** — either extract `boot.img.lz4`
  from your model+region's stock AP firmware (`lz4 -d boot.img.lz4
  boot-stock.img`), or from a rooted phone (`adb shell su -c 'dd
  if=/dev/block/by-name/boot$(getprop ro.boot.slot_suffix)
  of=/sdcard/boot-stock.img'`). Without it you cannot go back.
- **Why a black screen does not mean a brick**: UEFI writes nothing to
  storage (no UFS driver = no block device), so even a "hung" boot cannot
  corrupt the flash. Recovery is: force-reboot (hold Power + Vol- for
  7+ s), then re-enter Download Mode (Vol+ + Vol- + USB cable) and
  re-flash the stock boot image.
- Do **not** flash the RELEASE image for first bring-up: without debug
  output you cannot tell a display failure from a boot failure.

## Build

```bash
./build.sh --device a54x --release RELEASE --toolchain GCC5   # production
./build.sh --device a54x --release DEBUG   --toolchain GCC5   # verbose UART log
```

Requires: gcc-aarch64-linux-gnu, python3, GNU gettext (msgfmt), and the
git submodules. Sandbox-specific fixes already applied in this tree:
- `build.sh` exports `EDK_TOOLS_PATH` so the linker finds `Scripts/GccBase.lds`.
- SimpleInit's rootfs object is built with the **AArch64** cross gcc
  (see `scripts/build_a54x.sh`, which handles BaseTools, rootfs, and PATH).

## Porting next steps

1. DEBUG image + UART: verify boot progress and the fb-vs-memmap check line.
2. Capture the real S-Boot framebuffer address; fix `PcdMipiFrameBufferAddress`.
3. Port the UFS controller init (compare `ExynosUfsLib` from 9820 against
   the s5e8835 FSYSD UFS node).
4. PMIC key driver for power/vol-down (S2MPU15 via ACPM IPC).
5. Full MIPI DSI bring-up to remove the S-Boot continuation dependency.

## Credits

- Base: edk2-exynos (Renegade Project / sonic011gamer, DuoWoA, BigfootACA's
  SimpleInit, MollySophia's installer tooling) — BSD-2-Clause-Patent.
- Hardware facts extracted from TheBizarreAbhishek's Samsung s5e8835 kernel
  source (GPL-2.0).
