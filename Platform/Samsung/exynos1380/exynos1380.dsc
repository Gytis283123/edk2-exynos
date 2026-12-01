## @file
#
#  Copyright (c) 2011-2015, ARM Limited. All rights reserved.
#  Copyright (c) 2014, Linaro Limited. All rights reserved.
#  Copyright (c) 2015 - 2016, Intel Corporation. All rights reserved.
#  Copyright (c) 2018 - 2019, Bingxing Wang. All rights reserved.
#  Copyright (c) 2022, Xilin Wu. All rights reserved.
#  Copyright (c) 2024, Galaxy A54 5G port contributors.
#
#  SPDX-License-Identifier: BSD-2-Clause-Patent
#
##

################################################################################
#
# Defines Section - statements that will be processed to create a Makefile.
#
################################################################################

[Defines]
  SOC_PLATFORM            = exynos1380
  USE_PHYSICAL_TIMER      = FALSE

!include Silicon/Samsung/ExynosPkg/ExynosCommonDsc.inc

[PcdsFixedAtBuild.common]
  #
  # Exynos 1380 (S5E8835) values, from the Samsung s5e8835 kernel DTS:
  #   - GIC-400 at 0x12b00000 (GICD 0x12b01000, GICC 0x12b02000,
  #     GICH 0x12b04000, GICV 0x12b06000)
  #   - armv8 generic timer at 26 MHz (0x18CBA80)
  #   - DRAM at 0x80000000, S-Boot loads ramdisk at 0x84000000
  #
  gArmTokenSpaceGuid.PcdSystemMemoryBase|0x80000000         # Starting address
  gArmTokenSpaceGuid.PcdSystemMemorySize|0x40000000         # Limit to 1GB Size here

  # THE bug that kept DXE from ever starting: ArmPkg declares these four as 0
  # and this port never overrode them, so PlatformPeim() built an FV HOB that
  # described a firmware volume at physical address 0 with length 0. Every
  # consumer after that - DecompressFirstFv(), LoadDxeCoreFromFv() - walked a
  # firmvware volume that does not exist, which is why the boot stopped dead
  # right after the PrePi constructor marker: not a crash, not an ASSERT, just
  # an endless walk of garbage.
  #
  # S-Boot loads the payload at 0x80040000 (confirmed on hardware; the v13.4
  # shell reported FS0: MemoryMapped (0x0,0x80051000,0x80750FFF)) and the FD
  # (one FV, FvLength 0x700000) sits at +0x11000, so the FD base is 0x80051000.
  #
  # v13.6: these four were 0x800C1000 (0x71000 too high) since v7.6, which was
  # harmless only as long as nothing compared them against the memory map.
  # PrePi's MemoryPeim() does exactly that: MemoryInitPeiLib.c carves the FD out
  # of the SYSTEM_MEMORY resource HOB that contains [PcdFdBaseAddress,
  # +PcdFdSize) and ASSERTs if none does. v13.5 finally described the FD at its
  # real address in PlatformMemoryMapLib, so the stale 0x800C1000 fell into the
  # gap between the (now correct) FD row and the ESP row, the ASSERT fired, and
  # the boot dead-looped with the last frame still on the panel - a pure white
  # screen. Both numbers now describe the same, real, verified location.
  #
  # v13.26: the FD PCDs stay where they are on purpose (build.sh passes
  # -D FD_BASE=0x800C1000, so the AutoGen.h value is that one; the DSC value
  # below is only the fallback). PrePi does not use them to find its FV -
  # PlatformGetFvBase() walks DOWN
  # from its own PC for _FVH - and MemoryInitPeiLib's FD carve only needs the
  # [PcdFdBaseAddress, +PcdFdSize) span to sit inside one SYSTEM_MEMORY
  # resource HOB, which the merged DRAM rows satisfy. What DID have to move
  # are the PCDs the C code dereferences directly, and even those only matter
  # for the expected placement (v13.25 readout: image at 0x80158000, FD ends
  # 0x80869000, volume ends 0x80CA8000, stack slot 0x80CA8000, vectors
  # 0x80CE8000). The pool is the one that must not follow the base, so it
  # starts above the fixed payload window instead: 0x82600000.
  #
  # v13.27: the load address is not deterministic (v13.26 measured
  # 0x801B8000, 0x60000 higher, with the same arithmetic), so the kernel and
  # DTB are protected by the "Linux Payload" row 0x81000000..0x82600000,
  # which the C code checks every boot, and the pool starts at its end.
  gArmTokenSpaceGuid.PcdFdBaseAddress|0x80051000
  gArmTokenSpaceGuid.PcdFdSize|0x00700000
  gArmTokenSpaceGuid.PcdFvBaseAddress|0x80051000
  gArmTokenSpaceGuid.PcdFvSize|0x00700000

  gArmTokenSpaceGuid.PcdCpuVectorBaseAddress|0x80CE8000     # CPU Vectors (v13.26)
  gArmTokenSpaceGuid.PcdArmArchTimerFreqInHz|26000000
  gArmTokenSpaceGuid.PcdArmArchTimerSecIntrNum|13
  gArmTokenSpaceGuid.PcdArmArchTimerIntrNum|14
  gArmTokenSpaceGuid.PcdArmArchTimerVirtIntrNum|11
  gArmTokenSpaceGuid.PcdArmArchTimerHypIntrNum|10
  gArmTokenSpaceGuid.PcdGicDistributorBase|0x12B01000

  gArmTokenSpaceGuid.PcdGicInterruptInterfaceBase|0x12B02000

  gEfiMdeModulePkgTokenSpaceGuid.PcdAcpiDefaultOemRevision|0x00001380
  gEmbeddedTokenSpaceGuid.PcdPrePiStackBase|0x80CA8000      # UEFI Stack (v13.26)
  gEmbeddedTokenSpaceGuid.PcdPrePiStackSize|0x00040000      # 256K stack

  gSamsungTokenSpaceGuid.PcdUefiMemPoolBase|0x82600000         # DXE Heap base (v13.27)
  gSamsungTokenSpaceGuid.PcdUefiMemPoolSize|0x0DA00000         # UefiMemorySize, DXE heap size (v13.27)
                                                              # v13.14: back to the v13.6 size.
                                                              # v13.8 had cut this to 0x00480000 so
                                                              # the embedded kernel payload could sit
                                                              # at 0x810D0000; with the heap at
                                                              # 0x0F3B0000 it ends exactly at
                                                              # 0x90000000 (HLOS 1 / ECT). It MUST
                                                              # match the "HLOS 0 Split" row in
                                                              # PlatformMemoryMapLib.c - PrePi's
                                                              # stack is carved from its top.
                                                              # The Linux payload is out of this
                                                              # build (see exynos1380.fdf) until the
                                                              # panel renders the shell again.

  # Frame buffer: A54 5G panel is 1080x2340. S-Boot scans out the splash
  # from a buffer the DPU fetches without IOMMU translation, so the fb
  # must live inside one of the DPU identity-mapped windows of the
  # s5e8835 DTS decon node: 0xFA200000 (20 MB) or 0xFB600000 (40 MB).
  # 0xFA200000 is the primary candidate (the 20 MB window fits a
  # 1080x2340 ARGB buffer with S-Boot double buffering). The 9820/990
  # ports' 0xF1000000 is NOT backed by any s5e8835 reservation and
  # writing there reset the phone. Still unverified on hardware: the
  # PrePi DTB capture/bracket prints will pin the real address.
  gSamsungTokenSpaceGuid.PcdMipiFrameBufferAddress|0xfa200000
  # Galaxy A54 5G: S6E3FC5 panel, 1080x2340 (kernel: 'decon-0: 2340 x 1080')
  # Buffer geometry is PANEL NATIVE: 2340 wide x 1080 tall. The panel is a
  # landscape panel (kernel: "decon-0: 2340 x 1080"); the A54's portrait
  # MEASURED, not guessed: the splash buffer is 1080 wide x 2340 tall.
  # With 1080 the diagnostics render and are readable (the display stack
  # rotates the panel, so they appear sideways on the phone - annoying but
  # legible). With 2340 every glyph row spilled into the next two buffer rows
  # and the text collapsed into the dense vertical striping seen on screen.
  # Until the renderer learns to pre-rotate, keep the buffer geometry honest.
  gSamsungTokenSpaceGuid.PcdMipiFrameBufferWidth|1080
  gSamsungTokenSpaceGuid.PcdMipiFrameBufferHeight|2340

  # SFR write that must precede any CPU write to the splash fb. DISABLED
  # (0 = skipped) for the writability probe: the DECON+0x70 <- 0x1281
  # guess from the 990/7885 pattern is itself a fault suspect, and a
  # frozen splash must tell the two hypotheses apart. First flash result:
  # frozen splash, no red at all. This build paints without any unlock;
  # if the splash buffer is CPU-write-protected, the real unlock (likely
  # a monitor HVC on this S2MPU generation, not a raw SFR) must come
  # from S-Boot's own code.
  gexynos1380PkgTokenSpaceGuid.PcdFbUnlockAddress|0x0
  gexynos1380PkgTokenSpaceGuid.PcdFbUnlockValue|0x1281

  # Bring-up beacons and captures (see exynos1380.dec).
  # v9.1: the display probe moved into the LOADER (tools/BootShim, built
  # with SHIM_DISPLAY=1): the stub paints the splash buffer ungranted,
  # reads it back, does the S2MPU grants itself, paints again, and records
  # each stage in sec_debug_next. PrePi therefore goes back to the plain
  # "no HVCs, paint white + digits" path - a second, later beacon that
  # tells a loader-side paint apart from an EDK2-side one on the screen.
  gexynos1380PkgTokenSpaceGuid.PcdEnableFbPaint|TRUE
  # FALSE: the S2MPU HVCs are issued by the shim in v9.1, not by PrePi.
  gexynos1380PkgTokenSpaceGuid.PcdEnableFbProbe|FALSE
  # FALSE: same reason - no monitor HVCs from EDK2 in this build.
  gexynos1380PkgTokenSpaceGuid.PcdEnableS2mpuGrant|FALSE
  gexynos1380PkgTokenSpaceGuid.PcdDumpFdtOnUart|FALSE

  gArmPlatformTokenSpaceGuid.PcdCoreCount|8
  gArmPlatformTokenSpaceGuid.PcdClusterCount|2

  #
  # SimpleInit
  #
  gSimpleInitTokenSpaceGuid.PcdDeviceTreeStore|0x80000000
  gSimpleInitTokenSpaceGuid.PcdLoggerdUseConsole|FALSE

[LibraryClasses.common]
  # v13.7: A54xLinuxDxe unpacks the Tiano-compressed stock kernel Image
  # (38.3 MiB -> 16.3 MiB) so the payload stays under the 64 MiB boot
  # partition the stock boot.img is padded to.
  UefiDecompressLib|MdePkg/Library/BaseUefiDecompressLib/BaseUefiDecompressLib.inf

  KeypadDeviceImplLib|Silicon/Samsung/Exynos1380Pkg/Library/KeypadDeviceImplLib/KeypadDeviceImplLib.inf
  PlatformMemoryMapLib|Silicon/Samsung/Exynos1380Pkg/Library/PlatformMemoryMapLib/PlatformMemoryMapLib.inf
  PlatformPeiLib|Silicon/Samsung/Exynos1380Pkg/Library/PlatformPeiLib/PlatformPeiLib.inf
  PlatformPrePiLib|Silicon/Samsung/Exynos1380Pkg/Library/PlatformPrePiLib/PlatformPrePiLib.inf

  MsPlatformDevicesLib|Silicon/Samsung/Exynos1380Pkg/Library/MsPlatformDevicesLib/MsPlatformDevicesLib.inf
  SOCSmbiosInfoLib|Silicon/Samsung/Exynos1380Pkg/Library/SOCSmbiosInfoLib/SOCSmbiosInfoLib.inf

  # Real UART debug console on USI uart0 (gpq0 pads)
  SerialPortLib|Silicon/Samsung/Exynos1380Pkg/Library/SerialPortLib/SerialPortLib.inf

[Components.common]
  Platform/RenegadePkg/Drivers/A54xLogoDxe/A54xLogoDxe.inf

[LibraryClasses.common.DXE_DRIVER, LibraryClasses.common.UEFI_DRIVER, LibraryClasses.common.UEFI_APPLICATION, LibraryClasses.common.DXE_CORE]
  # Override the framebuffer console with the serial console for these
  # module classes so DEBUG output goes to the UART as well.
  SerialPortLib|Silicon/Samsung/Exynos1380Pkg/Library/SerialPortLib/SerialPortLib.inf
