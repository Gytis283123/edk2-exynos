/** @file

  Copyright (c) 2024, Galaxy A54 5G (SM-A546B) port contributors.

  SPDX-License-Identifier: BSD-2-Clause-Patent

  Memory map for Samsung Exynos 1380 (S5E8835).
  Derived from the Samsung s5e8835 kernel device tree
  (arch/arm64/boot/dts/exynos/s5e8835.dts) reserved-memory nodes
  and the DRAM layout left by S-Boot.

  DRAM starts at 0x80000000. The UEFI FD is placed at 0xA4000000:
  above cp_rmem1 (0x90000000..0xA2100000, the modem shared-memory
  reservation holding the S-Boot ECT binary at its start) and below
  the log reservations at 0xAD000000+. The earlier 0x90000000 placement
  made the payload's FD copy trample the ECT/modem-shared/sec_debug
  state live at handoff - observed on hardware as an instant reset the
  moment the PE entry fix first let the payload execute.

  Display Reserved (0xFA200000, 32 MB): S-Boot scans out the splash from
  a buffer the DPU fetches without IOMMU translation, so the framebuffer
  has to sit inside one of the DPU identity-mapped windows the s5e8835
  DTS declares on the decon node: 0xFA200000 (20 MB) or 0xFB600000
  (40 MB). The region starts at the window base and is 32 MB so the
  1080x2340x4 = 9.65 MB framebuffer plus S-Boot double buffering fits
  either way (the first 12 MB of the second window are covered too).
  The old 0xF1000000 guess matched the Exynos 9820/990 ports but is NOT
  backed by any s5e8835 reservation, and CPU writes there reset the
  phone (observed on hardware as a boot loop).

  NOTE: unlike Exynos 9820/990, the s5e8835 kernel DTS does NOT reserve
  a cont-splash area at a fixed address (its fixed reservations are
  ect@0x90000000, seclog@0xC3000000, s2mpu_table@0xC1800000,
  log_bcm@0xFBC00000, gnss@0xEE000000, teegris@0xED310000 and the
  0xFD000000+ debug log area). The S-Boot framebuffer address must be
  confirmed on hardware (PrePi DTB capture / UART) before trusting
  graphical output.

**/

#include <Library/BaseLib.h>
#include <Library/PlatformMemoryMapLib.h>

static ARM_MEMORY_REGION_DESCRIPTOR_EX gDeviceMemoryDescriptorEx[] = {
/*                                                    EFI_RESOURCE_ EFI_RESOURCE_ATTRIBUTE_ EFI_MEMORY_TYPE ARM_REGION_ATTRIBUTE_
     MemLabel(32 Char.),  MemBase,    MemSize, BuildHob, ResourceType, ResourceAttribute, MemoryType, CacheAttributes
--------------------- Register ---------------------*/
    {"Periphs",           0x00000000, 0x20000000,  AddMem, MEM_RES, UNCACHEABLE,  RtCode,   NS_DEVICE},

//--------------------- DDR --------------------- */

    {"HLOS 0",            0x80000000, 0x00C00000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv, WRITE_BACK_XN},
    {"UEFI Stack",        0x80C00000, 0x00040000, AddMem, SYS_MEM, SYS_MEM_CAP,  BsData, WRITE_BACK},
    {"CPU Vectors",       0x80C40000, 0x00010000, AddMem, SYS_MEM, SYS_MEM_CAP,  BsCode, WRITE_BACK},
    {"HLOS 0 Split",      0x80C50000, 0x0F3B0000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv, WRITE_BACK_XN},
    {"HLOS 1a",           0x90000000, 0x14000000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK},
    {"UEFI FD",           0xA4000000, 0x00700000, AddMem, SYS_MEM, SYS_MEM_CAP, BsCode, WRITE_BACK},
    {"HLOS 1b",           0xA4700000, 0x1B900000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK},
    {"HLOS 2",            0xC0000000, 0x31000000, AddMem, SYS_MEM, SYS_MEM_CAP,  Conv,   WRITE_BACK},
    {"HLOS 2b",           0xF1000000, 0x09200000, AddMem, SYS_MEM, SYS_MEM_CAP,  Conv,   WRITE_BACK},
    {"Display Reserved",  0xFA200000, 0x02000000, AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_THROUGH_XN},
    {"HLOS 3",            0xFC200000, 0x03E00000, AddMem, SYS_MEM, SYS_MEM_CAP,  Conv,   WRITE_BACK},

//------------------- Terminator for MMU ---------------------
{"Terminator", 0, 0, 0, 0, 0, 0, 0}};

ARM_MEMORY_REGION_DESCRIPTOR_EX *GetPlatformMemoryMap()
{
  return gDeviceMemoryDescriptorEx;
}
