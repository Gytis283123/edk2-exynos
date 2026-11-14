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

  gSamsungTokenSpaceGuid.PcdUefiMemPoolBase|0x80C50000         # DXE Heap base address
  gSamsungTokenSpaceGuid.PcdUefiMemPoolSize|0x0F3B0000         # UefiMemorySize, DXE heap size

  # Frame buffer: A54 5G panel is 1080x2340. The address is the S-Boot
  # cont-splash assumption (0xF1000000, matching the Display Reserved
  # region in PlatformMemoryMapLib) and MUST be confirmed on hardware;
  # the kernel DTS does not reserve this area for display.
  gSamsungTokenSpaceGuid.PcdMipiFrameBufferAddress|0xf1000000

  gArmPlatformTokenSpaceGuid.PcdCoreCount|8
  gArmPlatformTokenSpaceGuid.PcdClusterCount|2

  #
  # SimpleInit
  #
  gSimpleInitTokenSpaceGuid.PcdDeviceTreeStore|0x80000000
  gSimpleInitTokenSpaceGuid.PcdLoggerdUseConsole|FALSE

[LibraryClasses.common]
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
