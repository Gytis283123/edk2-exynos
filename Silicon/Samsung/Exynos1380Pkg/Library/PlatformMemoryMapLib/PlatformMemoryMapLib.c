/** @file

  Copyright (c) 2024, Galaxy A54 5G (SM-A546B) port contributors.

  SPDX-License-Identifier: BSD-2-Clause-Patent

  Memory map for Samsung Exynos 1380 (S5E8835).
  Derived from the Samsung s5e8835 kernel device tree
  (arch/arm64/boot/dts/exynos/s5e8835.dts) reserved-memory nodes
  and the DRAM layout left by S-Boot.

  DRAM starts at 0x80000000. The UEFI FD runs IN PLACE at 0x80051000
  (S-Boot loads our boot image at 0x80040000 and the FD is at +0x11000,
  reported by the v13.4 shell as FS0: MemoryMapped (0x0,0x80051000,
  0x80750FFF)) - the one DRAM span demonstrably
  AP-writable at handoff. History: the v7.0/7.1 FD at 0x90000000
  trampled the ECT/modem-shared state and hung; the v7.2-v7.5 copy to
  0xA4000000 clean-reset the phone on the copy itself (unproven DRAM -
  likely inside a monitor-managed TZMP2 carveout whose address the FDT
  does not record). The BootShim no longer copies anything.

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

    // v7.6: the FD runs IN PLACE inside the payload load region
    // (0x800B0000 + FD RVA 0x11000 = 0x800C1000). S-Boot loaded our boot
    // image there itself, so every byte of the span is proven AP-writable
    // at handoff - the FD copy to 0xA4000000 clean-reset the phone on
    // every v7.2+ build (unproven DRAM; v7.1 with FD @0x90000000 hung
    // instead). The BootShim verifies the FV magic at FD_BASE and jumps;
    // there is no copy step at all.

    // v13.6: addresses are the real ones. S-Boot loads the payload at
    // 0x80040000, so the FD sits at 0x80040000 + 0x11000 = 0x80051000 and the
    // FD row must start exactly at PcdFdBaseAddress - MemoryInitPeiLib.c
    // chooses the row to split by matching that address, and ASSERTs if no
    // SYSTEM_MEMORY row contains [PcdFdBaseAddress, +PcdFdSize).
    {"HLOS 0a",           0x80000000, 0x00051000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv, WRITE_BACK_XN},
    {"UEFI FD (in-place)",0x80051000, 0x00700000, AddMem, SYS_MEM, SYS_MEM_CAP, BsCode, WRITE_BACK},
    // The embedded A54x ESP: the zero padding inside SizeOfImage between the
    // end of the FD (0x80751000) and the early PrePi stack (0x80C00000).
    // Reserved so the DXE allocator can never hand it out; A54xEspDxe
    // publishes it as a BlockIo disk.
    {"A54x ESP",          0x80751000, 0x004AF000, AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_BACK},
    {"UEFI Stack",        0x80C00000, 0x00040000, AddMem, SYS_MEM, SYS_MEM_CAP,  BsData, WRITE_BACK},
    {"CPU Vectors",       0x80C40000, 0x00010000, AddMem, SYS_MEM, SYS_MEM_CAP,  BsCode, WRITE_BACK},
    // v13.21 (branch linux-payload): v13.20 proved the pool itself can move -
    // it booted to the shell with 0x821D0000 + 0x09E30000 - so the 17-row
    // carve of v13.15..v13.17, and nothing else, is what broke those builds.
    // This is the smallest possible version of it: ONE reserved hole for the
    // kernel payload, with the heap starting above it instead of being split
    // in five places.
    //
    //   heap A   0x80C50000..0x810D0000   4.5 MiB of DXE pages (as v13.14)
    //   payload  0x810D0000..0x821D0000   kernel 0x1057968 B at the row start,
    //                                     DTB at 0x82150000 (0x6C13C B)
    //   heap B   0x821D0000..0x90000000   222.2 MiB of DXE pages
    //   PrePi    0x82300000..0x90000000   PcdUefiMemPoolBase/Size, above the
    //                                     payload, so the FVMAIN PrePi unpacks
    //                                     from the pool base cannot land on
    //                                     the kernel. Heap B still ends
    //                                     exactly at 0x90000000 (HLOS 1).
    //
    // The 17-row map also carved a Conventional "Linux RAM" 0x88000000.. and
    // put a Reserved "Unpack Buffer" on top of the PrePi stack; neither is
    // here. A54xLinuxDxe is back in the FV but still inert in shell mode, so
    // this build ends in the shell whatever happens after the map is built.
    {"HLOS 0 Split A",    0x80C50000, 0x00480000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    {"Linux Payload",     0x810D0000, 0x01100000, AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_BACK},
    {"HLOS 0 Split B",    0x821D0000, 0x0DE30000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    {"HLOS 1",            0x90000000, 0x30000000, AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_BACK},
    // v13.14: Reserved again, exactly as in v13.6. v13.7 made this 784 MiB
    // span Conventional (= free for the DXE allocator) and that is where the
    // stock DTS puts seclog@0xC3000000 and s2mpu_table@0xC1800000 - a pool
    // allocation landing there is an S2MPU/TZ write from the AP. With the
    // v13.8+ heap cut to 4.5 MiB the console and FAT drivers had to grow into
    // this span, which is the one difference that appeared in the same build
    // as the "white lines" screen and stayed in every build since.
    {"HLOS 2",            0xC0000000, 0x31000000, AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_BACK},
    {"HLOS 2b",           0xF1000000, 0x09200000, AddMem, SYS_MEM, SYS_MEM_CAP,  Conv,   WRITE_BACK},
    {"Display Reserved",  0xFA200000, 0x02000000, AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_THROUGH_XN},
    {"HLOS 3",            0xFC200000, 0x03E00000, AddMem, SYS_MEM, SYS_MEM_CAP,  Conv,   WRITE_BACK},

//------------------- Terminator for MMU ---------------------
{"Terminator", 0, 0, 0, 0, 0, 0, 0}};

ARM_MEMORY_REGION_DESCRIPTOR_EX *GetPlatformMemoryMap()
{
  return gDeviceMemoryDescriptorEx;
}
