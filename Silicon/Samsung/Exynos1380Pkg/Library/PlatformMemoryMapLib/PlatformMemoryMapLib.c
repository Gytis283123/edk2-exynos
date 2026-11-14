/** @file

  Copyright (c) 2024, Galaxy A54 5G (SM-A546B) port contributors.

  SPDX-License-Identifier: BSD-2-Clause-Patent

  Memory map for Samsung Exynos 1380 (S5E8835).
  Derived from the Samsung s5e8835 kernel device tree
  (arch/arm64/boot/dts/exynos/s5e8835.dts) reserved-memory nodes
  and the DRAM layout left by S-Boot.

  DRAM starts at 0x80000000. The UEFI FD is placed at 0x90000000,
  mirroring the region S-Boot already uses for the ECT binary,
  so the address stays outside of anything Android's kernel uses
  for its own reserved regions before the ramdisk is loaded.

  Display Reserved (0xF1000000, 32 MB): the reference ports carve an
  8 MB region there, but the A54 panel needs 1080x2340x4 = 9.65 MB
  for a single framebuffer, so SimpleFbDxe's screen clear would run
  past the end of the region into memory the DXE core allocates from.
  The region is therefore 32 MB (0x02000000), covering the fb with
  headroom for S-Boot double-buffering, and is split out of the top
  of the old HLOS 2 span (HLOS 2 now ends at 0xF1000000).

  NOTE: unlike Exynos 9820/990, the s5e8835 kernel DTS does NOT
  reserve 0xF1000000 for display (its fixed reservations are
  ect@0x90000000, seclog@0xC3000000, s2mpu_table@0xC1800000,
  log_bcm@0xFBC00000, gnss@0xEE000000, teegris@0xED310000 and the
  0xFD000000+ debug log area). The S-Boot framebuffer address used
  by this port is an assumption that must be confirmed on hardware
  before trusting graphical output.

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
    {"UEFI FD",           0x90000000, 0x00700000, AddMem, SYS_MEM, SYS_MEM_CAP, BsCode, WRITE_BACK},
    {"HLOS 1",            0x90700000, 0x2F900000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK},
    {"HLOS 2",            0xC0000000, 0x31000000, AddMem, SYS_MEM, SYS_MEM_CAP,  Conv,   WRITE_BACK},
    {"Display Reserved",  0xF1000000, 0x02000000, AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_THROUGH_XN},
    {"HLOS 3",            0xF3000000, 0x0D000000, AddMem, SYS_MEM, SYS_MEM_CAP,  Conv,   WRITE_BACK},

//------------------- Terminator for MMU ---------------------
{"Terminator", 0, 0, 0, 0, 0, 0, 0}};

ARM_MEMORY_REGION_DESCRIPTOR_EX *GetPlatformMemoryMap()
{
  return gDeviceMemoryDescriptorEx;
}
