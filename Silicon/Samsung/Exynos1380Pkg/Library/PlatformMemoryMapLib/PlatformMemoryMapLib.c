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

  Display Reserved (0xFA200000): S-Boot scans out the splash from
  a buffer the DPU fetches without IOMMU translation, so the framebuffer
  has to sit inside one of the DPU identity-mapped windows the s5e8835
  DTS declares on the decon node: 0xFA200000 (20 MB) or 0xFB600000
  (40 MB). The region starts at the window base and is 32 MB so the
  1080x2340x4 = 9.65 MB framebuffer plus S-Boot double buffering fits
  either way (the first 12 MB of the second window are covered too).
  The old 0xF1000000 guess matched the Exynos 9820/990 ports but is NOT
  backed by any s5e8835 reservation, and CPU writes there reset the
  phone (observed on hardware as a boot loop).
  v13.56: that 32 MB window now has a 1 MB hole in it - the device tree
  puts log_bcm (the wifi log buffer) at 0xFBC00000, and the kernel
  writes there through the direct map, so it cannot stay reserved. The
  window is therefore two Reserved rows, 0xFA200000..0xFBC00000 (26 MB)
  and 0xFBD00000..0xFC200000 (5 MB); a double-buffered 9.65 MB splash
  still fits inside the first row.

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

    // v7.6: the FD runs IN PLACE inside the payload load region. S-Boot loads
    // our boot image itself, so every byte of the span is proven AP-writable
    // at handoff - the FD copy to 0xA4000000 clean-reset the phone on every
    // v7.2+ build (unproven DRAM; v7.1 with FD @0x90000000 hung instead).
    // BootShim verifies the FV magic at FD_BASE and jumps; no copy step.

    // v13.26: the base is MEASURED now. The v13.25 readout painted
    //   scan found "A54XESP!" at        0x80869000
    //   BootShim's FD word 0x80000008 = 0x80169000
    //   0x807C1000 = FF.., 0x81140000 = 00.., 0x821C0000 = packed kernel
    // and all three region reads match the built image byte for byte once it
    // is shifted up by 0xA8000, while 0x80869000 - 0x80169000 = 0x700000 is
    // exactly the FD size. So S-Boot loads this boot image at 0x80158000 and
    // every row below is that base plus the payload's own RVA. v13.6..v13.25
    // had them 0xA8000 lower, which sent both drivers to the wrong DRAM.
    //
    //   FD    0x80158000 + 0x00711000 = 0x80869000  (shim, PE headers, FD)
    //   ESP   0x80869000 + 0x0043F000 = 0x80CA8000  (end of the volume)
    //   stack 0x80CA8000 + 0x00040000 = 0x80CE8000
    //   vecs  0x80CE8000 + 0x00010000 = 0x80CF8000
    {"HLOS 0a",           0x80000000, 0x00158000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv, WRITE_BACK_XN},
    {"UEFI FD (in-place)",0x80158000, 0x00711000, AddMem, SYS_MEM, SYS_MEM_CAP, BsCode, WRITE_BACK},
    // The embedded A54x ESP: the zero padding inside SizeOfImage between the
    // end of the FD (0x80869000) and the end of the volume. Reserved so the
    // DXE allocator can never hand it out; A54xEspDxe publishes it as a
    // BlockIo disk.
    {"A54x ESP",          0x80869000, 0x0043F000, AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_BACK},
    {"UEFI Stack",        0x80CA8000, 0x00040000, AddMem, SYS_MEM, SYS_MEM_CAP,  BsData, WRITE_BACK},
    {"CPU Vectors",       0x80CE8000, 0x00010000, AddMem, SYS_MEM, SYS_MEM_CAP,  BsCode, WRITE_BACK},
    // v13.21 (branch linux-payload): v13.20 proved the pool itself can move -
    // it booted to the shell with 0x821D0000 + 0x09E30000 - so the 17-row
    // carve of v13.15..v13.17, and nothing else, is what broke those builds.
    // This is the smallest possible version of it: ONE reserved hole for the
    // kernel payload, with the heap starting above it instead of being split
    // in five places.
    //
    //   heap A   0x80CF8000..0x81000000   3.0 MiB of DXE pages
    //   payload  0x81000000..0x82600000   kernel 0x1057968 B at 0x811E8000
    //                                     (base + 0x1090000), DTB at
    //                                     0x82268000 ending 0x822D413C; both
    //                                     Reserved, and the row also covers
    //                                     the image's own tail to 0x82318000
    //   heap B   0x82600000..0x90000000   218.0 MiB of DXE pages
    //   PrePi    0x82600000..0x90000000   PcdUefiMemPoolBase/Size, i.e. heap B
    //                                     from its first byte, so the FVMAIN
    //                                     PrePi unpacks cannot land on the
    //                                     kernel. Ends exactly at 0x90000000
    //                                     (HLOS 1 / ECT).
    //
    // The 17-row map also carved a Conventional "Linux RAM" 0x88000000.. and
    // put a Reserved "Unpack Buffer" on top of the PrePi stack; neither is
    // here.
    //
    // v13.27: the FD / ESP / stack / vector rows above are the *expected*
    // placement - the FD carve in MemoryInitPeiLib and the shell want them -
    // but the kernel and the DTB must not depend on where S-Boot puts the
    // image, because its choice moved 0x60000 between two flashed builds
    // (0x80158000 -> 0x801B8000). So the row that protects them is a fixed
    // window instead: 22 MiB from 0x81000000, wide enough for the kernel at
    // base + 0x1090000 and the DTB at base + 0x2110000 for any base in
    // 0x7FF70000..0x8048BEC4, and the pool starts above it. A54xLinuxDxe
    // re-checks the window every boot and refuses to unpack outside it.
    {"HLOS 0 Split A",    0x80CF8000, 0x00308000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    {"Linux Payload",     0x81000000, 0x01600000, AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_BACK},
    {"HLOS 0 Split B",    0x82600000, 0x0DA00000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    // ------------------------------------------------------------------
    // v13.56: publish the DRAM the way the kernel's device tree describes
    // it. What the v13.50..v13.55 boots proved:
    //
    //  * The kernel takes its RAM from the UEFI memory map, not from the
    //    device tree: drivers/firmware/efi/efi-init.c reserve_regions()
    //    calls memblock_remove(0, PHYS_ADDR_MAX) and then re-adds every
    //    EFI descriptor that carries EFI_MEMORY_WB|WT|WC. The four DT
    //    banks are thrown away, and the kernel printed
    //    "Memory: 42852K/2097152K available" - 2048 MiB is exactly this
    //    platform's DRAM span 0x80000000..0x100000000, not the DT's
    //    1895 MiB.
    //
    //  * A descriptor that is EfiReservedMemoryType but still carries
    //    EFI_MEMORY_WB is "memory" to is_memory(), so the kernel keeps it
    //    in memblock - and then calls memblock_mark_nomap() on it, because
    //    is_usable_memory() rejects the type. nomap means the span is NOT
    //    in the direct map. Every kernel access into it is therefore a
    //    level-1 translation fault - which is exactly what the v13.50..
    //    v13.55 boot did: "Unable to handle kernel paging request at
    //    virtual address ffffffff897ec00298", i.e. physical 0x97EC00298,
    //    inside the DT's secure_camera reserved window
    //    (0x96000000 + 64 MiB), which sits in the row v13.55 called
    //    "HLOS 1" and made Reserved.
    //
    //  * The stock boot does not fault there because the DT describes that
    //    address as ordinary RAM (memory@80000000 + 896 MiB) and reserves
    //    it with a reserved-memory node: reserved means "not allocatable",
    //    not "not mapped". The kernel reserves it itself through
    //    fdt_init_reserved_mem(), so the firmware must NOT mark it
    //    reserved, or it disappears from the direct map.
    //
    // So the rows below replace the two coarse "HLOS 1"/"HLOS 2" spans
    // (and split HLOS 2b/HLOS 3) with the four banks the DT describes:
    //
    //   0x80000000 + 896 MiB   bank A   ends 0xB8000000
    //   0xC1400000 +  20 MiB   bank B   ends 0xC2800000
    //   0xC2A00000 + 470 MiB   bank C   ends 0xE0000000
    //   0xE0300000 + 509 MiB   bank D   ends 0x100000000
    //
    // The three gaps between them (0xB8000000-0xC1400000, 0xC2800000-
    // 0xC2A00000, 0xE0000000-0xE0300000) are not RAM in the DT and are
    // kept Reserved (nomap). The DT's own reserved windows inside the
    // banks (sec_debug_next, secure_camera, el2_code, s2mpu_table,
    // seclog_mem, teegris_rmem, gnss_rmem, log_bcm, the debug_snapshot
    // area, log_itmon) are mapped Conventionally here - the kernel
    // reserves them from the device tree, and drivers (S2MPU, SECLOG,
    // sec_debug) write into them through the direct map.
    //
    // The one exception is the ECT/modem window at 0x90000000: the v7.0
    // build put the FD there and hung, so that 256 KiB stays Reserved.
    // It is also the first Conventional address DXE could ever hand out
    // below the new banks, and the DXE heap ends exactly at 0x90000000
    // (PcdUefiMemPoolBase 0x82600000 + PcdUefiMemPoolSize 0x0DA00000),
    // so no pool allocation can reach it.
    // ------------------------------------------------------------------
    {"ECT modem window",0x90000000, 0x00040000, AddMem, MEM_RES, SYS_MEM_CAP_NON_TESTED, Reserv, WRITE_BACK},
    {"HLOS 1a",         0x90040000, 0x011C0000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    {"sec_debug_next",  0x91200000, 0x00200000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    {"HLOS 1b",         0x91400000, 0x04C00000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    {"secure_camera",   0x96000000, 0x04000000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    {"HLOS 1c",         0x9A000000, 0x1E000000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    {"DRAM gap AB",     0xB8000000, 0x09400000, AddMem, MEM_RES, SYS_MEM_CAP_NON_TESTED, Reserv, WRITE_BACK},
    {"el2_code",        0xC1400000, 0x00200000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    {"HLOS 2a",         0xC1600000, 0x00200000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    {"s2mpu_table",     0xC1800000, 0x00800000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    {"HLOS 2b",         0xC2000000, 0x00800000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    {"DRAM gap BC",     0xC2800000, 0x00200000, AddMem, MEM_RES, SYS_MEM_CAP_NON_TESTED, Reserv, WRITE_BACK},
    {"HLOS 2c",         0xC2A00000, 0x00600000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    {"seclog_mem",      0xC3000000, 0x00080000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    {"HLOS 2d",         0xC3080000, 0x1CF80000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    {"DRAM gap CD",     0xE0000000, 0x00300000, AddMem, MEM_RES, SYS_MEM_CAP_NON_TESTED, Reserv, WRITE_BACK},
    {"HLOS 2e",         0xE0300000, 0x0D010000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    {"teegris_rmem",    0xED310000, 0x00002000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    {"HLOS 2f",         0xED312000, 0x00CEE000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    {"gnss_rmem",       0xEE000000, 0x00600000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    {"HLOS 2g",         0xEE600000, 0x02A00000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    {"HLOS 2h",         0xF1000000, 0x09200000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    {"Display Reserved",0xFA200000, 0x01A00000, AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_THROUGH_XN},
    {"log_bcm",         0xFBC00000, 0x00100000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    {"Display Rsv b",     0xFBD00000, 0x00500000, AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_THROUGH_XN},
    {"HLOS 3a",         0xFC200000, 0x00DFF000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    {"debug_kinfo",     0xFCFFF000, 0x00001000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    {"debug_snapshot",  0xFD000000, 0x00211000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    {"HLOS 3b",         0xFD211000, 0x019FF000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    {"log_arrdum",      0xFEC10000, 0x00370000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    {"HLOS 3c",         0xFEF80000, 0x01060000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    {"log_itmon",       0xFFFE0000, 0x00020000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},

//------------------- High DRAM: 34..40 GiB --------------------- */
//
// v13.60: the phone has two banks, not one. /proc/iomem from a stock boot
// says "880000000-9ffffffff : System RAM" - one contiguous 6 GiB bank from
// 34 to 40 GiB - and S-Boot's own device tree describes it as three /memory
// nodes at 34, 36 and 38 GiB. Every map before this one published the low
// 2 GiB only, so the kernel ran on 1.9 GiB of an 8 GiB phone and the six
// reserved windows that live up there (el2_earlymem at 39.98 GiB, cp_rmem,
// cp_rmem1, mfc_fw_rmem, log_itmon_history, sec_rdx_bootdev at 34..35.5
// GiB) named memory the platform could not reach.
//
// What that produced is on the last four screens: v13.45..v13.59 all faulted
// at __va(0x9FEC00298) - 39.98 GiB, inside this bank - a page the kernel had
// been handed whose direct-map alias did not exist. Publishing the bank is
// what removes that class of fault, because map_mem() maps every descriptor
// that arrives as memory, so every page memblock can hand out, the top of
// the bank included, has a linear alias when the kernel touches it.
//
// Conv, deliberately, and not Reserv: a descriptor that is reserved but
// still carries EFI_MEMORY_WB is memory to the kernel (is_memory() true) and
// not usable memory (is_usable_memory() false), so it is reserved and marked
// MEMBLOCK_NOMAP - kept out of the direct map while the region is still
// described as RAM. That is the exact shape of this fault, and v13.56
// already had to turn this map's reserved windows into Conventional for it.
// The windows that must not be touched are reserved by the device tree that
// ships in the payload, which the kernel honours on its own.
    {"HLOS 4a",         0x880000000, 0x80000000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    {"HLOS 4b",         0x900000000, 0x80000000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    {"HLOS 4c",         0x980000000, 0x80000000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},

//------------------- Terminator for MMU ---------------------
{"Terminator", 0, 0, 0, 0, 0, 0, 0}};

ARM_MEMORY_REGION_DESCRIPTOR_EX *GetPlatformMemoryMap()
{
  return gDeviceMemoryDescriptorEx;
}
