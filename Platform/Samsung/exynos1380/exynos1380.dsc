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
  gArmTokenSpaceGuid.PcdFdBaseAddress|0x80051000
  gArmTokenSpaceGuid.PcdFdSize|0x00700000
  gArmTokenSpaceGuid.PcdFvBaseAddress|0x80051000
  gArmTokenSpaceGuid.PcdFvSize|0x00700000

  gArmTokenSpaceGuid.PcdCpuVectorBaseAddress|0x80C40000     # CPU Vectors
  gArmTokenSpaceGuid.PcdArmArchTimerFreqInHz|26000000
  gArmTokenSpaceGuid.PcdArmArchTimerSecIntrNum|13
  gArmTokenSpaceGuid.PcdArmArchTimerIntrNum|14
  gArmTokenSpaceGuid.PcdArmArchTimerVirtIntrNum|11
  gArmTokenSpaceGuid.PcdArmArchTimerHypIntrNum|10
  gArmTokenSpaceGuid.PcdGicDistributorBase|0x12B01000

  gArmTokenSpaceGuid.PcdGicInterruptInterfaceBase|0x12B02000

  gEfiMdeModulePkgTokenSpaceGuid.PcdAcpiDefaultOemRevision|0x00001380
  gEmbeddedTokenSpaceGuid.PcdPrePiStackBase|0x80C00000      # UEFI Stack
  gEmbeddedTokenSpaceGuid.PcdPrePiStackSize|0x00040000      # 256K stack

  gSamsungTokenSpaceGuid.PcdUefiMemPoolBase|0x821D0000         # DXE Heap base address
  gSamsungTokenSpaceGuid.PcdUefiMemPoolSize|0x09E30000         # UefiMemorySize, DXE heap size
                                                               # v13.16 (branch linux-payload): the pool moved ABOVE the
                                                               # embedded payload, because v13.15 put it at 0x80C50000
                                                               # and that cannot work. PrePi's heap IS this span: it
                                                               # builds the HOB list at the base and takes its 256 KB
                                                               # stack from the TOP
                                                               # (StackBase = UefiMemoryBase + Size - StackSize), so
                                                               # v13.15 left only ~4.3 MiB free when DecompressFirstFv
                                                               # ran, while the decompressed FVMAIN is 5,457,408 bytes
                                                               # (0x534600, 99% full). AllocateAlignedPages fails,
                                                               # FfsProcessFvFile returns EFI_OUT_OF_RESOURCES and PrePi
                                                               # stops there: no DXE, no console, no shell.
                                                               # 0x821D0000..0x8C000000 is Split B + Linux RAM, one
                                                               # contiguous Conventional run of 0x9E30000 (158.2 MiB);
                                                               # the same 256 KB stack now lands at 0x8BFC0000 and stops
                                                               # exactly at the Reserved unpack buffer at 0x8C000000.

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

[LibraryClasses.common.DXE_DRIVER, LibraryClasses.common.UEFI_DRIVER, LibraryClasses.common.UEFI_APPLICATION, LibraryClasses.common.DXE_CORE]
  # Override the framebuffer console with the serial console for these
  # module classes so DEBUG output goes to the UART as well.
  SerialPortLib|Silicon/Samsung/Exynos1380Pkg/Library/SerialPortLib/SerialPortLib.inf
