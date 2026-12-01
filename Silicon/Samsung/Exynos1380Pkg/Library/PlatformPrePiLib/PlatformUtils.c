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

  Proven on hardware (2026-11-14, bisection builds v7.4/v7.5/v8a):

  4.  A CPU write to the monitor-owned debug RAM (0xFD000000+) resets
      the phone. v7.4 - no framebuffer access, no HVC, no probe
      (PcdEnableFbPaint was FALSE) - still reset instantly, and its only
      device writes were UART SFRs and the "persistent RAM console"
      mirror at 0xFD010000; the v8a shim-only build carried the same
      store as its first instruction-level write (its splash paint never
      executed). Both mirrors are removed since v7.5.
  5.  The v7.2+ FD copy to 0xA4000000 reset the phone on the copy itself:
      v7.5 (no mirror anywhere, FD copy as first store, grants gated off
      reached nothing else) still reset, while v7.1 - the last build whose
      FD went to 0x90000000 - hung instead, proving the whole PrePi flow
      is safe. 0xA4000000 is unproven DRAM (the monitor's TZMP2 carveouts
      have no FDT-recorded addresses); the load region S-Boot wrote
      itself is proven. Since v7.6 the FD runs in place at 0x800C1000 and
      nothing is copied. The fb-write kill hypothesis (ungranted write to
      0xFA200000) remains UNPROVEN either way - v7.1 hung past a paint.
  6.  The monitor grant HVCs are the remaining reset suspects: v7.6
      (FD in place, no copy, grants armed, ZERO framebuffer writes,
      park at the end) still reset instantly, while v7.1 - whose flow
      contained full-screen fb paints AND the DPU/TZMP2_DPU grants -
      hung. CHECK_S2MPU_ENABLE (0xC6000121) and/or the SYSTEM(14)
      grant are first-use FIDs/indices; v7.7 gates all monitor HVCs
      behind PcdEnableS2mpuGrant (FALSE).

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
#include "DebugScreen.h"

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
// anything else in this file can fault. PAINTS the whole framebuffer
// solid black first (a fault becomes visible on the phone without a
// UART), then prints the fault context on the debug UART, then halts
// (never returns).
//
// Boot-stage bars painted by PlatformInitialize (see the comment there).
// Each bar is 36 px tall, 14 px apart, starting at the top of the panel.
//
#define STAGE_BAR_H  36
#define STAGE0_Y     0
#define STAGE1_Y     (1 * (STAGE_BAR_H + 14))
#define STAGE2_Y     (2 * (STAGE_BAR_H + 14))
#define STAGE3_Y     (3 * (STAGE_BAR_H + 14))
#define STAGE4_Y     (4 * (STAGE_BAR_H + 14))
#define STAGE5_Y     (5 * (STAGE_BAR_H + 14))

STATIC volatile BOOLEAN mInExceptionHandler = FALSE;

VOID
EarlyExceptionHandler (
  IN UINT64  Elr,
  IN UINT64  Esr,
  IN UINT64  Far,
  IN UINT64  Spsr,
  IN UINT64  Lr,
  IN UINT64  Sp
  )
{
  CHAR8  Line[192];
  UINTN  Spin;

  // Make the fault visible: black out the whole splash framebuffer, then
  // print the fault context ON SCREEN as hex digits (no UART needed to
  // read it). If THIS write faults too (fb write-protected), the
  // re-entrancy guard parks the second entry in a silent loop instead of
  // recursing.
  if (!mInExceptionHandler) {
    mInExceptionHandler = TRUE;
    // Do NOT clear the screen any more: whatever PrePi/SXE painted before the
    // fault is evidence (white = PrePi finished, green band = DXE dispatched
    // a driver). Just stamp a red banner and print the fault context below it.
    // Blue banner on top (0x000000FF is blue in the panel's BGR order) and a
    // BLACK backing panel for the text: the previous build printed white text
    // straight onto the white PrePi screen, which is why the report was
    // invisible and only the banner showed up.
    DebugScreenBar (0, 56, 0x000000FFu);
    DebugScreenBar (76, 372, 0x00000000u);         // black backing panel
    // ELR says WHERE it faulted, LR says WHO called it. LR is what turns a
    // wild function pointer into a traceable call site, so it is printed
    // right under ELR. The sec_debug "mailbox" lines are gone: writes into
    // that region are dropped by the S2MPU, so those words were pure DRAM
    // garbage and told us nothing.
    DebugScreenText (24, 96,  "ELR:", DEBUG_SCREEN_COLOR_WHITE);
    DebugScreenHex64 (200, 96,  Elr, DEBUG_SCREEN_COLOR_WHITE);
    DebugScreenText (24, 152, "LR:", DEBUG_SCREEN_COLOR_WHITE);
    DebugScreenHex64 (200, 152, Lr, DEBUG_SCREEN_COLOR_WHITE);
    DebugScreenText (24, 208, "SP:", DEBUG_SCREEN_COLOR_WHITE);
    DebugScreenHex64 (200, 208, Sp, DEBUG_SCREEN_COLOR_WHITE);
    DebugScreenText (24, 264, "ESR:", DEBUG_SCREEN_COLOR_WHITE);
    DebugScreenHex64 (200, 264, Esr, DEBUG_SCREEN_COLOR_WHITE);
    DebugScreenText (24, 320, "FAR:", DEBUG_SCREEN_COLOR_WHITE);
    DebugScreenHex64 (200, 320, Far, DEBUG_SCREEN_COLOR_WHITE);
    DebugScreenText (24, 376, "SPSR", DEBUG_SCREEN_COLOR_WHITE);
    DebugScreenHex64 (200, 376, Spsr, DEBUG_SCREEN_COLOR_WHITE);
    //
    // v13.3: the four words at the faulting SP are the callee-saved prologue
    // of the frame that took the abort (stp x29, x30, [sp, #-N]!). The pair at
    // [sp] is the CALLER's frame pointer + return address, which is what names
    // the print/DXE call site behind a formatter fault. Reads stay inside the
    // stack, so they cannot fault again.
    //
    DebugScreenBar (416, 232, 0x00000000u);
    DebugScreenText (24, 432, "S0:", DEBUG_SCREEN_COLOR_WHITE);
    DebugScreenHex64 (200, 432, ((UINT64 *)(UINTN)Sp)[0], DEBUG_SCREEN_COLOR_WHITE);
    DebugScreenText (24, 488, "S8:", DEBUG_SCREEN_COLOR_WHITE);
    DebugScreenHex64 (200, 488, ((UINT64 *)(UINTN)Sp)[1], DEBUG_SCREEN_COLOR_WHITE);
    DebugScreenText (24, 544, "S16:", DEBUG_SCREEN_COLOR_WHITE);
    DebugScreenHex64 (200, 544, ((UINT64 *)(UINTN)Sp)[2], DEBUG_SCREEN_COLOR_WHITE);
    DebugScreenText (24, 600, "S24:", DEBUG_SCREEN_COLOR_WHITE);
    DebugScreenHex64 (200, 600, ((UINT64 *)(UINTN)Sp)[3], DEBUG_SCREEN_COLOR_WHITE);
    DebugScreenKick ();
    mInExceptionHandler = FALSE;
  }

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

  DEBUG((EFI_D_INFO, "\nMu-Silicium UEFI for Exynos 1380 (AArch64, a54x)\n"));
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
// Raw HVC to the Samsung H-Arx monitor. x0 = FID, x1..x4 = args,
// x0 = result. HVC_OK is 0, HVC_UNK is -1; a monitor that does not know
// the FID returns an error rather than faulting, so this is safe to call
// before any framebuffer access.
//
// There is no monitor FID that "unlocks" the framebuffer on this
// generation: region permissions live in S2MPU and the monitor rewrites
// them through HVC_FID_SET_S2MPU (0xC6000100), which the kernel wraps as
// exynos_s2mpu_set_stage2_ap(subsystem, base, size, ap). args are
// (subsys_idx, base, size, ap) with ap = 0 (none) / 1 (RO) / 2 (WO) /
// 3 (RW). subsys_idx indexes the s5e8835 DTS s2mpu subsystem-names list.
// The kernel issues this from EL1; the same call works from our EL2
// handoff. Returns x0: 0 = OK.
//
STATIC
UINT64
ExynosHvc (
  IN UINT64  Fid,
  IN UINT64  Arg1,
  IN UINT64  Arg2,
  IN UINT64  Arg3,
  IN UINT64  Arg4
  )
{
  register UINT64 x0 __asm__ ("x0") = Fid;
  register UINT64 x1 __asm__ ("x1") = Arg1;
  register UINT64 x2 __asm__ ("x2") = Arg2;
  register UINT64 x3 __asm__ ("x3") = Arg3;
  register UINT64 x4 __asm__ ("x4") = Arg4;

  __asm__ volatile (
    "hvc #0"
    : "+r" (x0)
    : "r" (x1), "r" (x2), "r" (x3), "r" (x4)
    : "memory", "cc");

  return x0;
}

#define HVC_FID_SET_S2MPU              0xC6000100ULL
#define HVC_FID_CHECK_S2MPU_ENABLE     0xC6000121ULL
// v8.5: the kernel's own per-domain S2MPU backup/restore (exynos-s2mpu.c:
// exynos_pd_backup/restore_s2mpu). arg1 0=backup, 1=restore; arg2 = the
// subsystem index. RESTORE re-applies the monitor's SAVED permission
// state for the domain - if the last saved DPU state is the kernel's own
// (fb granted), this alone makes the splash buffer CPU-writable.
#define HVC_FID_BACKUP_RESTORE_S2MPU   0xC6000108ULL
#define PD_S2MPU_RESTORE               1ULL

// s5e8835 s2mpu subsystem-names indices (kernel-ref/s5e8835.dts):
// 11 = "DPU", 14 = "SYSTEM", 17 = "TZMP2_DPU".
#define S2MPU_SUBSYS_DPU        11
#define S2MPU_SUBSYS_SYSTEM     14
#define S2MPU_SUBSYS_TZMP2_DPU  17

STATIC UINT64  mS2mpuEnable;
STATIC UINT64  mRestoreDpu;
STATIC UINT64  mRestoreTzmp2Dpu;
STATIC UINT64  mGrantDpu;
STATIC UINT64  mGrantSystem;
STATIC UINT64  mGrantTzmp2Dpu;
STATIC INT32   mProbeResult = -1;   // -1 not attempted, 1 passed, 0 failed
STATIC INT32   mPaintDone = 0;

STATIC CONST CHAR8  mNoGrantMessage[] =
  "PrePi: no S2MPU grant for the fb - skipping all framebuffer "
  "access (no paint, no on-screen digits)\r\n";

STATIC CONST CHAR8  mProbeFailedMessage[] =
  "PrePi: fb probe read back wrong value - framebuffer not writable, "
  "leaving it untouched\r\n";

STATIC CONST CHAR8  mProbeOkMessage[] =
  "PrePi: fb probe OK - framebuffer is CPU-writable\r\n";

STATIC CONST CHAR8  mS2mpuOffMessage[] =
  "PrePi: S2MPU reports no enabled instances - fb is already "
  "CPU-writable\r\n";

STATIC CONST CHAR8  mFbDisabledMessage[] =
  "PrePi: fb support disabled by PcdEnableFbPaint - headless boot, "
  "no S2MPU HVC and no framebuffer access\r\n";

STATIC CONST CHAR8  mProbeDisabledMessage[] =
  "PrePi: fb probe/paint disabled by PcdEnableFbProbe - grants ran, "
  "no framebuffer write in this build\r\n";

STATIC CONST CHAR8  mNoHvcMessage[] =
  "PrePi: S2MPU grants disabled by PcdEnableS2mpuGrant - painting "
  "directly (v7.1 proved the splash buffer CPU-writable at handoff)\r\n";

STATIC
VOID
S2mpuPrintResults (
  VOID
  )
{
  CHAR8  Line[192];

  AsciiSPrint (
    Line, sizeof (Line),
    "PrePi: S2MPU bitmap=%lx restore DPU=%lx TZMP2=%lx grants DPU=%lx "
    "SYSTEM=%lx TZMP2=%lx (0=OK, -1=unknown FID)\r\n",
    mS2mpuEnable, mRestoreDpu, mRestoreTzmp2Dpu,
    mGrantDpu, mGrantSystem, mGrantTzmp2Dpu);
  SerialPortWrite ((UINT8 *)Line, AsciiStrLen (Line));
}

//
// Ask the monitor for CPU (AP) read/write on the Display Reserved region
// for every DPU-related subsystem. On this S2MPU generation the region
// permissions are owned by H-Arx, and the kernel gets them through the
// same HVC (see exynos_s2mpu_set_stage2_ap). This MUST run before the
// first framebuffer write: an ungranted write is not a CPU fault that
// our vectors could catch, it is a monitor-generated clean reset.
//
// Returns TRUE when the S2MPU is inactive (nothing to grant) or when at
// least one grant was accepted, AND a single word written to the buffer
// read back unchanged.
//
STATIC
BOOLEAN
FbHvcUnlock (
  VOID
  )
{
  UINT64          Base = (UINT64)FixedPcdGet32 (PcdMipiFrameBufferAddress);
  UINT64          Size = 0x02000000;   // Display Reserved region (32 MB)
  volatile UINT32 *Fb  = (volatile UINT32 *)(UINTN)Base;
  UINT32          Probe;

  //
  // CHECK_S2MPU_ENABLE arg1=0 returns a bitmap of the instances whose
  // S2MPU is currently enabled (arg1=1 returns the "not initialised yet"
  // set, see exynos_s2mpu_enable_test). 0 therefore means no S2MPU is
  // filtering CPU accesses at all; -1 means the monitor does not know the
  // FID, in which case the grants below are still worth trying.
  //
  mS2mpuEnable = ExynosHvc (HVC_FID_CHECK_S2MPU_ENABLE, 0, 0, 0, 0);

  if (mS2mpuEnable == 0) {
    SerialPortWrite ((UINT8 *)mS2mpuOffMessage, AsciiStrLen (mS2mpuOffMessage));
  }

  // v8.5: re-apply the monitor's SAVED permission state for the display
  // domains before granting. The kernel uses this exact call across
  // power transitions; the saved state is whatever was last backed up.
  mRestoreDpu      = ExynosHvc (HVC_FID_BACKUP_RESTORE_S2MPU,
                                PD_S2MPU_RESTORE, S2MPU_SUBSYS_DPU, 0, 0);
  mRestoreTzmp2Dpu = ExynosHvc (HVC_FID_BACKUP_RESTORE_S2MPU,
                                PD_S2MPU_RESTORE, S2MPU_SUBSYS_TZMP2_DPU,
                                0, 0);

  // v8.8: the monitor's SET_S2MPU validates the grant SIZE against
  // {4KB, 64KB, 2MB} (harx 0x14008878: cmp x23, #0x10<<12 / #0x200<<12 /
  // #1<<12, else -> error 0x140089a0). Our old 32 MB single grant was
  // rejected by that check every time. The fb (9.65 MB) is granted as
  // five consecutive 2 MB chunks, per subsystem.
  // v9.0: SYSTEM(14) gets the same chunked treatment - it was the last
  // 32 MB caller and therefore the last guaranteed rejection (besides
  // being the v7.6 reset suspect, it never once returned OK).
  mGrantDpu      = 0;
  mGrantTzmp2Dpu = 0;
  mGrantSystem   = 0;
  for (UINTN Chunk = 0; Chunk < 5; Chunk++) {
    UINT64 ChunkBase = Base + (UINT64)Chunk * 0x200000ULL;
    UINT64 RetD = ExynosHvc (HVC_FID_SET_S2MPU, S2MPU_SUBSYS_DPU,
                             ChunkBase, 0x200000ULL, 3);
    UINT64 RetT = ExynosHvc (HVC_FID_SET_S2MPU, S2MPU_SUBSYS_TZMP2_DPU,
                             ChunkBase, 0x200000ULL, 3);
    UINT64 RetS = ExynosHvc (HVC_FID_SET_S2MPU, S2MPU_SUBSYS_SYSTEM,
                             ChunkBase, 0x200000ULL, 3);
    if (RetD != 0) {
      mGrantDpu = RetD;
    }
    if (RetT != 0) {
      mGrantTzmp2Dpu = RetT;
    }
    if (RetS != 0) {
      mGrantSystem = RetS;
    }
  }

  S2mpuPrintResults ();

  // v7.6: the grants above are the experiment. The probe and the paint
  // stay behind PcdEnableFbProbe (FALSE in this build) so a reset here
  // can only come from the HVCs themselves - never from a fb write.
  if (!FixedPcdGetBool (PcdEnableFbProbe)) {
    SerialPortWrite ((UINT8 *)mProbeDisabledMessage,
                     AsciiStrLen (mProbeDisabledMessage));
    return FALSE;
  }

  // v8.9: the probe is UNCONDITIONAL. The monitor's SET_S2MPU writes the
  // granule table BEFORE its size-class check rejects non-{4K,64K,2M}
  // sizes, so a rejected call may still have taken effect - and the
  // v8.7 direct paint showed this boot class drops fb writes SILENTLY
  // (no reset), so a probe here is safe: worst case it reads back the
  // old pixel and we park headless.
  //
  // v9.0: this is the first build that actually RUNS the corrected grant
  // set on the phone - v8.8/v8.9 carried the 2 MB chunks in source but
  // the PCD gates stayed off (PcdEnableS2mpuGrant/PcdEnableFbProbe were
  // both FALSE in the .dsc), so the flashed images took the "no HVCs,
  // paint directly" path and never issued a single monitor call.

  // One-word writability probe before the full paint. A single pixel is
  // the smallest possible exposure; if the grant was insufficient this
  // is the only write that can reset the phone instead of 10 MB of them.
  Probe = Fb[0];
  Fb[0] = 0x00FFFFFF;
  if (Fb[0] != 0x00FFFFFF) {
    Fb[0] = Probe;
    SerialPortWrite ((UINT8 *)mProbeFailedMessage,
                     AsciiStrLen (mProbeFailedMessage));
    mProbeResult = 0;
    return FALSE;
  }

  SerialPortWrite ((UINT8 *)mProbeOkMessage, AsciiStrLen (mProbeOkMessage));
  mProbeResult = 1;
  return TRUE;
}

//
// v8.6/v9.0 observability: report decisions into the sec_debug_next buffer
// (0x91200000, 2 MB - S-Boot writes its own console there and the next
// kernel serves it as /proc/last_kmsg). Each call takes the next 4 KiB
// slot from +0x180000, so several stages can be recorded and read back in
// one capture. Safe write class: DRAM S-Boot itself wrote this boot
// (0xFD000000+ is the range that resets the phone - see file header).
//
STATIC
VOID
ReportRecord (
  IN CONST CHAR8  *Stage
  )
{
  STATIC UINTN    Slot = 0;
  CHAR8           Rep[320];
  INTN            RepLen;
  volatile UINT8  *Sdn =
    (volatile UINT8 *)(UINTN)(0x91200000ULL + 0x180000ULL + Slot * 0x1000ULL);

  if (Slot < 15) {
    Slot++;
  }

  RepLen = AsciiSPrint (
    Rep, sizeof (Rep),
    "\r\nA54XRPT %a bitmap=%lx rstDPU=%lx rstTZ=%lx gDPU=%lx gSYS=%lx "
    "gTZ=%lx probe=%d paint=%d\r\n",
    Stage,
    mS2mpuEnable, mRestoreDpu, mRestoreTzmp2Dpu,
    mGrantDpu, mGrantSystem, mGrantTzmp2Dpu, mProbeResult, mPaintDone);
  if (RepLen > 0) {
    for (INTN i = 0; i < RepLen; i++) {
      Sdn[i] = (UINT8)Rep[i];
    }
  }
}

VOID PlatformInitialize(VOID)
{
  ARM_MEMORY_REGION_DESCRIPTOR_EX DisplayDesc;
  EFI_STATUS Status;
  BOOLEAN    FbUsable;

  // 0a. Take the screen over before anything else. Since v10.3 the panel is
  //     genuinely ours: the DECON is re-armed after every paint
  //     (DebugScreenKick), so what we draw is what the panel shows. Each
  //     stage reached adds one white bar, so a photo reports how far boot
  //     got:
  //       0 bars      pre-PrePi (shim), or the framebuffer write faulted
  //       1..5 bars   that stage inside PlatformInitialize
  //       all white   PlatformInitialize returned - handoff to DXE happened
  //       all black   SimpleFbDxe ran in DXE (it clears the screen)
  //       black+text  the UEFI console is drawing
  DebugScreenSetAvailable (TRUE);
  DebugScreenFill (DEBUG_SCREEN_COLOR_BLACK);
  DebugScreenBar (STAGE0_Y, STAGE_BAR_H, DEBUG_SCREEN_COLOR_WHITE);

  // 0. First breath, UART only. (The v7.3/v7.4 "persistent RAM console"
  //    mirror at 0xFD010000 is gone - see the file header: v7.4 proved a
  //    write to the monitor-owned debug RAM resets the phone.) This line
  //    proves the PE entry, the shim's FV check and the jump all worked
  //    - before any vectors or framebuffer access. The FD ran in place
  //    since v7.6; there is no copy step any more.
  SerialPortWrite ((UINT8 *)"A54X PREPI ENTER, FD in place + jump ok\r\n", 41);

  // 1. Arm the early exception handler FIRST. From here on, a real CPU
  //    fault is reported on the UART and halts instead of resetting.
  //    (Monitor-generated resets are outside the CPU model and cannot
  //    be caught here - that is what the S2MPU grant below is for.)
  EarlyExceptionsInstall();

  // 2. UART + RAM console before anything that can reset the phone, so
  //    every later step leaves a trace.
  UartInit();

  DEBUG((EFI_D_INFO, "PrePi: exceptions armed, UART alive\n"));

  DebugScreenBar (STAGE1_Y, STAGE_BAR_H, DEBUG_SCREEN_COLOR_WHITE);

  // 3. Report the handoff state (S-Boot FDT pointer + payload copy
  //    source). Read-only, so it is safe before the S2MPU work. With
  //    PcdDumpFdtOnUart the whole FDT follows as hex.
  ReportHandoffState();
  ReportRecord ("entry");

  DebugScreenBar (STAGE2_Y, STAGE_BAR_H, DEBUG_SCREEN_COLOR_WHITE);

  // 4. Monitor grant + writability probe for the S-Boot splash buffer.
  //    This MUST run before the first framebuffer write: at handoff the
  //    monitor owns the buffer, and an ungranted CPU write is turned
  //    into a clean PMU reset (BORE: SOFT, INFORM3(abc0ead0)) that the
  //    exception vectors can never see. On this S2MPU generation the
  //    kernel obtains the same permission through the same HVC.
  //
  //    PcdEnableFbPaint also gates this step. FALSE = fully headless:
  //    no S2MPU HVC at all, so a monitor reset caused by the HVC itself
  //    can be told apart from a reset caused by a framebuffer write.
  if (FixedPcdGetBool (PcdEnableFbPaint)) {
    if (FixedPcdGetBool (PcdEnableS2mpuGrant)) {
      // Monitor-grant path (the v7.6 experiment). v7.6 reset with these
      // HVCs armed and zero framebuffer writes, while every other write
      // in that build was v7.1-proven - CHECK_S2MPU_ENABLE and/or the
      // SYSTEM(14) grant are the remaining suspects. Keep this path off
      // until the grant semantics are pinned down on a UART.
      FbUsable = FbHvcUnlock ();
    } else {
      // v7.7: no HVCs at all. The splash buffer is proven CPU-writable
      // at handoff - v7.1 hung well past a full-screen paint at the same
      // address (BOOT-HISTORY [105]/[106]). Paint directly.
      SerialPortWrite ((UINT8 *)mNoHvcMessage, AsciiStrLen (mNoHvcMessage));
      FbUsable = TRUE;
    }
  } else {
    SerialPortWrite ((UINT8 *)mFbDisabledMessage,
                     AsciiStrLen (mFbDisabledMessage));
    FbUsable = FALSE;
  }
  DebugScreenSetAvailable (FbUsable);

  // 5. Stage 3: the framebuffer decision is done. (The old white "beacon" and
  //    the 1/2/3/4 digit markers are gone: they were drawn without a DECON
  //    re-arm, so they could never appear on the panel.)
  DebugScreenBar (STAGE3_Y, STAGE_BAR_H, DEBUG_SCREEN_COLOR_WHITE);
  mPaintDone = 1;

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

  DebugScreenBar (STAGE4_Y, STAGE_BAR_H, DEBUG_SCREEN_COLOR_WHITE);

  // NOTE: The Exynos 1380 boots with S-Boot still owning the clock and
  // power controllers. The frame buffer address comes from the DPU
  // identity-mapped windows of the s5e8835 DTS and must be confirmed on
  // hardware before trusting what is drawn.

  // 7. v8.6/v9.0 observability: report every decision into the
  //    sec_debug_next buffer (0x91200000, 2 MB - S-Boot writes its own
  //    console there and the next kernel serves it as /proc/last_kmsg).
  //    Records start at +0x180000, past any console content, one 4 KiB
  //    slot per call, so one TWRP/Android boot after this exposes the
  //    full HVC/decision state over adb - no UART needed. The write
  //    targets DRAM S-Boot itself wrote this boot: safe class.
  //
  //    v9.0 adds the "entry" record (written before the first monitor
  //    HVC), so a reset inside the grant block is still attributable:
  //    entry present + park absent = the HVCs killed the boot.
  ReportRecord ("park");
  DebugScreenBar (STAGE5_Y, STAGE_BAR_H, DEBUG_SCREEN_COLOR_WHITE);

  // 8. v10.1: no park any more. PrePi returns and DXE starts - the first
  //    build since v7.7 that lets the firmware run past PrePi.
  //
  //    Fill the screen white as the last act: white means "PrePi finished
  //    and handed off". If SimpleFbDxe then clears it to black, the screen
  //    going black is the proof that DXE is executing.
  if (DebugScreenIsAvailable ()) {
    DebugScreenFill (DEBUG_SCREEN_COLOR_WHITE);
    DebugScreenKick ();
  }
}
