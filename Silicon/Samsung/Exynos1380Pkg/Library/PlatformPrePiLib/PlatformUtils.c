/** @file

  Copyright (c) 2024, Galaxy A54 5G (SM-A546B) port contributors.
  Copyright (c) 2022, Renegade Project. All rights reserved.

  SPDX-License-Identifier: BSD-2-Clause-Patent

  Exynos 1380 (S5E8835) early platform initialisation.

  Bring-up sequencing rules for this port (learned from the boot loop
  observed after the first protected fb write):

  1.  The early exception handler is armed BEFORE any device access.
      Every later fault is reported on the UART and halts the phone
      instead of escalating to the monitor and rebooting it.
  2.  All framebuffer access is bracketed with UART prints and preceded
      by the fb-unlock SFR write. The splash buffer is owned by the
      DPU/S2MPU until released; writing it without unlocking reset the
      phone (this exact mechanism produced the first boot loops).
  3.  No debug library writes to the framebuffer in this build: PrePi
      and CpuDxe use the UART SerialPortLib (see ExynosCommonDsc.inc),
      so a wrong framebuffer PCD can never garble memory behind our
      back through a debug console.

**/

#include <Library/PcdLib.h>
#include <Library/ArmLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/HobLib.h>
#include <Library/SerialPortLib.h>
#include <Library/PrintLib.h>
#include <Library/BaseLib.h>
#include <Library/MemoryMapHelperLib.h>
#include <Library/PlatformPrePiLib.h>

#include "PlatformUtils.h"

//
// S-Boot handoff scratch area, filled by the payload entry stubs:
//   +0x00 : FDT pointer passed in x0 by ABL ("oh my fdt",
//           PcdDeviceTreeStore - same slot SimpleInit/KernelFdtDxe read)
//   +0x08 : payload copy source (address of BootShim's _Payload inside
//           the loaded boot image = S-Boot's kernel load address plus
//           the stub size) - recorded by tools/BootShim/BootShim.S
//
#define FDT_SLOT(DeviceTreeStore)   ((UINT64 *)(UINTN)(DeviceTreeStore))
#define BOOTSHIM_SLOT(DeviceTreeStore) ((UINT64 *)(UINTN)((DeviceTreeStore) + 8))

#define FDT_MAGIC_BETREE  0xD00DFEEDu

// Early exception handler: armed by EarlyExceptionsInstall() before
// anything else in this file can fault. Prints the fault context on the
// debug UART and halts (never returns).
VOID
EarlyExceptionHandler (
  IN UINT64  Elr,
  IN UINT64  Esr,
  IN UINT64  Far,
  IN UINT64  Spsr
  )
{
  CHAR8  Line[192];
  UINTN  Spin;

  AsciiSPrint (
    Line, sizeof (Line),
    "\n\n!!! EARLY EXCEPTION (PrePi, MMU off) !!!\r\n"
    "  ELR=0x%016lx  ESR=0x%016lx\r\n"
    "  FAR=0x%016lx  SPSR=0x%016lx\r\n",
    Elr, Esr, Far, Spsr);
  SerialPortWrite ((UINT8 *)Line, AsciiStrLen (Line));

  AsciiSPrint (
    Line, sizeof (Line),
    "Halting here instead of resetting. ESR EC/ISS identifies the "
    "faulting access (0x96000000-family = data abort from a lower EL).\r\n");
  SerialPortWrite ((UINT8 *)Line, AsciiStrLen (Line));

  // Keep the console warm with a periodic marker so a capture session
  // shows the phone reached the handler even if it attached late.
  for (Spin = 0; ; Spin++) {
    if ((Spin & 0x3FFFFFF) == 0) {
      SerialPortWrite ((UINT8 *)"!\r\n", 3);
    }
  }
}

VOID UartInit(VOID)
{
  SerialPortInitialize();

  DEBUG((EFI_D_INFO, "\nRenegade Project edk2-exynos (AArch64) - a54x\n"));
  DEBUG(
      (EFI_D_INFO, "Firmware version %s built %a %a\n\n",
       (CHAR16 *)PcdGetPtr(PcdFirmwareVersionString), __TIME__, __DATE__));
}

// Report the handoff state S-Boot left for us: the live FDT pointer and
// the payload copy source. Both come from the entry stubs (see the
// scratch area layout above).
STATIC
VOID ReportHandoffState(VOID)
{
  UINTN  Store = (UINTN)FixedPcdGet64 (PcdDeviceTreeStore);
  UINT64 FdtPointer;
  UINT64 CopySource;
  UINT32 FdtMagic;
  UINT32 FdtTotalSize;

  if (Store == 0) {
    DEBUG((EFI_D_ERROR, "PrePi: PcdDeviceTreeStore is 0 - entry stub "
        "scratch area unknown, cannot report handoff state\n"));
    return;
  }

  FdtPointer = *FDT_SLOT(Store);
  CopySource = *BOOTSHIM_SLOT(Store);

  DEBUG((EFI_D_INFO,
      "PrePi: payload copy source 0x%016lx (S-Boot kernel load address "
      "+ BootShim size) - UEFI FD goes to 0x%016lx\r\n",
      CopySource, (UINT64)FixedPcdGet32 (PcdFdBaseAddress)));

  if (FdtPointer == 0) {
    DEBUG((EFI_D_ERROR, "PrePi: ABL did not pass an FDT pointer "
        "(scratch slot empty)\n"));
    return;
  }

  // AArch64 FDT header: magic and totalsize are big-endian fields.
  FdtMagic     = SwapBytes32 (*(volatile UINT32 *)(UINTN)FdtPointer);
  FdtTotalSize = SwapBytes32 (*(volatile UINT32 *)((UINTN)FdtPointer + 4));

  if (FdtMagic != FDT_MAGIC_BETREE) {
    DEBUG((EFI_D_ERROR,
        "PrePi: value at FDT slot 0x%016lx is not an FDT (magic 0x%08x) "
        "- S-Boot passed the device tree elsewhere\n",
        FdtPointer, FdtMagic));
    return;
  }

  DEBUG((EFI_D_INFO,
      "PrePi: S-Boot FDT at 0x%016lx, totalsize 0x%08x\r\n",
      FdtPointer, FdtTotalSize));

  if (FixedPcdGetBool (PcdDumpFdtOnUart)) {
    DEBUG((EFI_D_INFO,
        "PrePi: dumping the S-Boot FDT as hex - capture with a terminal, "
        "strip the log lines, and feed every \"xxxx: yyyy..\" line to a "
        "hex-to-bin converter, then dtc -I dtb -O dts\r\n"));

    UartHexDump ((UINT8 *)(UINTN)FdtPointer, FdtTotalSize);

    DEBUG((EFI_D_INFO, "PrePi: FDT dump complete (%d bytes)\r\n",
        FdtTotalSize));
  }
}

// Hex dump helper used by the FDT capture. One line per 16 bytes:
// "00fa2000: 00 01 02 .. ascii" - bounded, plain SerialPortWrite so it
// works with the MMU off and no console stack.
VOID
UartHexDump (
  IN UINT8  *Buffer,
  IN UINTN   Length
  )
{
  CHAR8   Line[80];
  UINTN   Offset;
  UINTN   Column;

  for (Offset = 0; Offset < Length; Offset += 16) {
    UINTN Count = MIN (Length - Offset, 16);

    AsciiSPrint (Line, sizeof (Line), "%08x:", (UINT32)Offset);

    for (Column = 0; Column < Count; Column++) {
      AsciiSPrint (
        Line + AsciiStrLen (Line),
        sizeof (Line) - AsciiStrLen (Line),
        " %02x", Buffer[Offset + Column]);
    }

    AsciiStrCpyS (Line + AsciiStrLen (Line),
        sizeof (Line) - AsciiStrLen (Line), "\r\n");

    SerialPortWrite ((UINT8 *)Line, AsciiStrLen (Line));
  }
}

//
// Monitor-side S2MPU grant. On this S2MPU generation (v1.2) region
// permissions are owned by the secure monitor; the kernel grants access
// through exynos_s2mpu_set_stage2_ap(), which wraps
//
//   exynos_hvc(HVC_FID_SET_S2MPU, subsys_idx, base, size, ap)
//
// with HVC_FID_SET_S2MPU = 0xC6000100 and ap = 0 (none) / 1 (RO) /
// 2 (WO) / 3 (RW). subsys_idx indexes the s5e8835 DTS s2mpu
// subsystem-names list: "DPU" = 11, "TZMP2_DPU" = 17. Samsung routes
// HVC to the monitor (the kernel issues these from EL1), so the same
// call works from our EL2 handoff. Returns x0: 0 = HVC_OK.
//
STATIC
UINT64
S2mpuHvcGrant (
  IN UINT64  SubsysIdx,
  IN UINT64  Base,
  IN UINT64  Size,
  IN UINT64  Ap
  )
{
  register UINT64 x0 __asm__ ("x0") = 0xC6000100ULL;
  register UINT64 x1 __asm__ ("x1") = SubsysIdx;
  register UINT64 x2 __asm__ ("x2") = Base;
  register UINT64 x3 __asm__ ("x3") = Size;
  register UINT64 x4 __asm__ ("x4") = Ap;

  __asm__ volatile (
    "hvc #0"
    : "+r" (x0)
    : "r" (x1), "r" (x2), "r" (x3), "r" (x4)
    : "memory", "cc");

  return x0;
}

//
// Grant the CPU RW on the splash framebuffer region through the monitor
// for both DPU-related subsystems, and report the return codes. A
// rejected grant returns an error code (no fault), so this is safe to
// attempt before the writability probe.
//
STATIC
VOID
FbHvcUnlock (
  VOID
  )
{
  UINT64 RetDpu;
  UINT64 RetTzDpu;
  UINT64 Base = (UINT64)FixedPcdGet32 (PcdMipiFrameBufferAddress);
  UINT64 Size = 0x02000000;   // Display Reserved region (32 MB)
  CHAR8  Line[128];

  RetDpu   = S2mpuHvcGrant (11, Base, Size, 3);   // "DPU"
  RetTzDpu = S2mpuHvcGrant (17, Base, Size, 3);   // "TZMP2_DPU"

  AsciiSPrint (
    Line, sizeof (Line),
    "PrePi: HVC SET_S2MPU DPU=%lx TZMP2_DPU=%lx (0=OK)\r\n",
    RetDpu, RetTzDpu);
  SerialPortWrite ((UINT8 *)Line, AsciiStrLen (Line));
}

VOID PlatformInitialize(VOID)
{
  ARM_MEMORY_REGION_DESCRIPTOR_EX DisplayDesc;
  EFI_STATUS Status;

  // 1. Arm the early exception handler FIRST. From here on, any fault
  //    is reported on the UART and halts instead of resetting the phone.
  EarlyExceptionsInstall();

  // 2. UART debug console (S-Boot continuation: pads only, bounded
  //    polls). No framebuffer debug console is linked in this port, so
  //    the very first fb access below is ours and bracketed.
  UartInit();

  DEBUG((EFI_D_INFO, "PrePi: early exceptions armed, UART alive\n"));

  // 3. Report the handoff state (S-Boot FDT pointer + payload copy
  //    source). With PcdDumpFdtOnUart the whole FDT follows as hex.
  ReportHandoffState();

  // 4. Framebuffer beacon, fully bracketed. The S-Boot splash buffer is
  //    DPU/S2MPU-owned until released, so first unlock it (every
  //    Samsung port in this tree performs this SFR write; see
  //    Paint in two visible phases. First try the monitor-side S2MPU
  //    grant (HVC SET_S2MPU for the "DPU"/"TZMP2_DPU" subsystems - the
  //    same call the kernel's exynos_s2mpu driver uses; a rejected grant
  //    returns an error, it cannot fault), then the optional legacy SFR
  //    unlock (disabled, PcdFbUnlockAddress=0), then the paint:
  //
  //    red band, then full red  -> CPU writes to the splash buffer work
  //                                (granted or never locked)
  //    frozen splash, no red    -> the first fb write faulted even after
  //                                the HVC grant: the monitor rejected it
  //                                and the splash buffer stays protected
  if (FixedPcdGetBool (PcdEnableFbPaint)) {
    FbHvcUnlock ();

    if (FixedPcdGet32 (PcdFbUnlockAddress) != 0) {
      DEBUG((EFI_D_INFO,
          "PrePi: fb unlock SFR 0x%08x <- 0x%08x\r\n",
          FixedPcdGet32 (PcdFbUnlockAddress),
          FixedPcdGet32 (PcdFbUnlockValue)));
      MmioWrite32 (
        FixedPcdGet32 (PcdFbUnlockAddress),
        FixedPcdGet32 (PcdFbUnlockValue));
    } else {
      DEBUG((EFI_D_INFO, "PrePi: fb unlock SKIPPED (PcdFbUnlockAddress=0)"
          " - testing raw fb writability\r\n"));
    }

    DEBUG((EFI_D_INFO,
        "PrePi: painting fb 0x%08x (%dx%d, %d Bpp) red\n",
        FixedPcdGet32 (PcdMipiFrameBufferAddress),
        FixedPcdGet32 (PcdMipiFrameBufferWidth),
        FixedPcdGet32 (PcdMipiFrameBufferHeight),
        FixedPcdGet32 (PcdMipiFrameBufferPixelBpp)));

    {
      volatile UINT32 *Fb =
        (volatile UINT32 *)(UINTN)FixedPcdGet32 (PcdMipiFrameBufferAddress);
      UINT32 Width  = FixedPcdGet32 (PcdMipiFrameBufferWidth);
      UINT32 Height = FixedPcdGet32 (PcdMipiFrameBufferHeight);
      UINT32 Row;

      // Phase A: top 64 rows in red - a visible marker that CPU writes
      // to the splash buffer work at all. A red band plus a hang means
      // the fb is writable and something later faults; a plain frozen
      // splash means the very first write faulted.
      for (Row = 0; Row < 64 && Row < Height; Row++) {
        UINT32 Col;
        for (Col = 0; Col < Width; Col++) {
          Fb[Row * Width + Col] = 0x00FF0000;   // RGB888 red
        }
      }
      DEBUG((EFI_D_INFO, "PrePi: fb phase A (top band) painted\n"));

      // Phase B: the rest of the framebuffer.
      for (Row = 64; Row < Height; Row++) {
        UINT32 Col;
        for (Col = 0; Col < Width; Col++) {
          Fb[Row * Width + Col] = 0x00FF0000;   // RGB888 red
        }
      }
      DEBUG((EFI_D_INFO, "PrePi: fb paint done\n"));
    }
  } else {
    DEBUG((EFI_D_INFO,
        "PrePi: PcdEnableFbPaint=FALSE - no framebuffer access this "
        "boot\n"));
  }

  // Sanity-check the display region against the configured framebuffer.
  // The memory map carves a 32 MB "Display Reserved" region over the
  // DPU identity-mapped windows; the fb PCD must point inside it,
  // otherwise SimpleFbDxe would clear memory that belongs to someone
  // else (this exact hazard exists in the base ports, whose 8 MB region
  // is smaller than a 1080p+ framebuffer).
  Status = LocateMemoryMapAreaByAddress (
             (EFI_PHYSICAL_ADDRESS)FixedPcdGet32 (PcdMipiFrameBufferAddress),
             &DisplayDesc);
  if (EFI_ERROR (Status) ||
      (FixedPcdGet32 (PcdMipiFrameBufferAddress) +
           (UINT64)FixedPcdGet32 (PcdMipiFrameBufferWidth) *
               FixedPcdGet32 (PcdMipiFrameBufferHeight) *
               (FixedPcdGet32 (PcdMipiFrameBufferPixelBpp) / 8) >
       DisplayDesc.Address + DisplayDesc.Length)) {
    DEBUG ((
        EFI_D_ERROR,
        "PlatformPrePi: framebuffer PCD does not fit the Display Reserved "
        "memory region - SimpleFbDxe screen clear would overrun. "
        "GUI will NOT be safe to use.\n"));
  } else {
    DEBUG ((
        EFI_D_INFO,
        "PlatformPrePi: fb 0x%p %dx%d fits Display Reserved region "
        "[0x%llx+0x%llx)\n",
        (VOID *)(UINTN)FixedPcdGet32 (PcdMipiFrameBufferAddress),
        FixedPcdGet32 (PcdMipiFrameBufferWidth),
        FixedPcdGet32 (PcdMipiFrameBufferHeight),
        DisplayDesc.Address, DisplayDesc.Length));
  }

  // NOTE: The Exynos 1380 boots with S-Boot still owning the clock and
  // power controllers. The frame buffer address comes from the DPU
  // identity-mapped windows of the s5e8835 DTS and must be confirmed on
  // hardware before trusting what is drawn.

  // TODO(a54x): re-enable MIPI DSI + simple framebuffer once the
  // S-Boot display continuation has been characterised on hardware.
}
