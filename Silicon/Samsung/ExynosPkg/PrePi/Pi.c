// Pi.c: Entry point for SEC(Security).

#include <PiPei.h>
#include <Pi/PiBootMode.h>

#include <Library/PrePiLib.h>
#include <Library/PrintLib.h>
#include <Library/PrePiHobListPointerLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/PlatformPrePiLib.h>
#include <Library/ExtractGuidedSectionLib.h>

#include <Ppi/GuidedSectionExtraction.h>

#include "Pi.h"

#define IS_XIP()  (((UINT64)FixedPcdGet64 (PcdFdBaseAddress) > mSystemMemoryEnd) ||\
                  ((FixedPcdGet64 (PcdFdBaseAddress) + FixedPcdGet32 (PcdFdSize)) <= FixedPcdGet64 (PcdSystemMemoryBase)))

UINT64  mSystemMemoryEnd = FixedPcdGet64 (PcdSystemMemoryBase) +
                           FixedPcdGet64 (PcdSystemMemorySize) - 1;

//
// Galaxy A54 bring-up: paint PrePi's handoff progress on the panel. The DECON
// only transmits when re-armed (COMMAND MODE + hardware TE trigger), so every
// paint is followed by a kick. v13.14 paints the whole panel per stage (see
// PrePiFill below for the colour -> stage table); PrePiStage/PrePiStatus still
// exist for the EFI_STATUS bands drawn on top of the final cyan screen.
//
STATIC
VOID
PrePiStage (
  IN UINT32  Row,
  IN UINT32  Colour
  )
{
  volatile UINT32 *Fb = (volatile UINT32 *)(UINTN)0xFA200000;
  UINT32          Index;
  UINT32          Trig;

  // 1080 px per line (PcdMipiFrameBufferWidth); Row is a line number, so a
  // band covers 36 lines. v13.5 strided by 2340, which drew every band 78
  // lines tall at y = Row * 2.17 - on screen, but unreadable against the row
  // numbers in the legend.
  for (Index = Row * 1080; Index < (Row + 36) * 1080; Index++) {
    Fb[Index] = Colour;
  }

  // The DECON reads the frame out of DRAM and the stores above may still be
  // dirty in the CPU cache, so clean the band before re-arming the trigger.
  WriteBackInvalidateDataCacheRange (
    (VOID *)(UINTN)(0xFA200000 + (Row * 1080 * 4)), 36 * 1080 * 4);

  *(volatile UINT32 *)(UINTN)0x14940050 = 1U << 31;
  Trig                                  = *(volatile UINT32 *)(UINTN)0x14940030;
  Trig                                 &= ~(1U << 4);
  Trig                                 |= 1U << 0;
  *(volatile UINT32 *)(UINTN)0x14940030 = Trig;
}

//
// v13.14: paint the WHOLE panel one colour. The 36-line bands v13.6 used are
// 1.5% of the 2340-line panel and a photo of the panel at an angle can hide
// them completely - which is exactly why three flashes in a row reported "the
// same screen" with no stage information. One full-screen colour per stage
// cannot be missed, and each colour names the function that did NOT return:
//
//   white    PlatformInitialize() returned, PrePiMain() never reached 340
//            (so: ArmEnableVFP / the QEMU-style DEBUG line / HobConstructor /
//             InvalidateDataCacheRange of the FD)
//   magenta  PrePiMain entered - next is MemoryPeim(), i.e. the memory map
//   green    MemoryPeim() returned (MMU up, no ASSERT in MemoryInitPeiLib)
//   blue     PlatformPeim() returned
//   yellow   ProcessLibraryConstructorList() returned - next DecompressFirstFv
//   cyan     DecompressFirstFv() returned; the black DCV:/V1414 text is drawn
//            on it, so cyan+text = died in LoadDxeCoreFromFv()
//   black    SimpleFbDxe ran = DXE is executing
//   black+text  the UEFI console (and the shell) is drawing
//
STATIC
VOID
PrePiFill (
  IN UINT32  Colour
  )
{
  volatile UINT32 *Fb = (volatile UINT32 *)(UINTN)0xFA200000;
  UINT32          Index;
  UINT32          Trig;

  for (Index = 0; Index < 1080 * 2340; Index++) {
    Fb[Index] = Colour;
  }

  WriteBackInvalidateDataCacheRange (
    (VOID *)(UINTN)0xFA200000, 1080 * 2340 * 4);

  *(volatile UINT32 *)(UINTN)0x14940050 = 1U << 31;
  Trig                                  = *(volatile UINT32 *)(UINTN)0x14940030;
  Trig                                 &= ~(1U << 4);
  Trig                                 |= 1U << 0;
  *(volatile UINT32 *)(UINTN)0x14940030 = Trig;
}

//
// Paint an EFI_STATUS as N bands (low nibble), 36 px tall, 40 px apart.
// 0 bands = EFI_SUCCESS. So the screen answers "what did this step return?":
//   0 ok | 1 LOAD_ERROR | 2 INVALID_PARAMETER | 3 UNSUPPORTED |
//   4 BAD_BUFFER_SIZE | 5 BUFFER_TOO_SMALL | 6 NOT_READY | 7 DEVICE_ERROR |
//   8 WRITE_PROTECTED | 9 OUT_OF_RESOURCES | 10 VOLUME_CORRUPTED |
//   11 VOLUME_FULL | 12 NO_MEDIA | 13 MEDIA_CHANGED | 14 NOT_FOUND |
//   15 ACCESS_DENIED
//
STATIC
VOID
PrePiStatus (
  IN UINT32  Row,
  IN UINTN   Status
  )
{
  UINTN  Bands;
  UINTN  Band;

  if (EFI_ERROR (Status)) {
    Bands = (Status & 0xF);
    for (Band = 0; Band < Bands; Band++) {
      PrePiStage (Row + (UINT32)Band * 40, 0x00FF00FF);
    }
  }
}

VOID EFIAPI ProcessLibraryConstructorList(VOID);

// from PlatformPrePiLib (DebugScreen.c)
VOID DebugScreenBar (UINT32 Y, UINT32 Height, UINT32 Color);
VOID DebugScreenHex64 (UINT32 Px, UINT32 Py, UINT64 Value, UINT32 Color);
VOID DebugScreenText (UINT32 Px, UINT32 Py, CONST CHAR8 *Text, UINT32 Color);
VOID DebugScreenKick (VOID);

VOID
PrePiMain(
  IN VOID *StackBase,
  IN UINTN StackSize
  )
{

  EFI_HOB_HANDOFF_INFO_TABLE *HobList;
  EFI_STATUS                  Status;

  UINTN MemoryBase     = 0;
  UINTN MemorySize     = 0;
  UINTN UefiMemoryBase = 0;
  UINTN UefiMemorySize = 0;

  // Architecture-specific initialization
  // Enable Floating Point
  ArmEnableVFP();

  if (ArmReadCurrentEL() == AARCH64_EL2) {
    // Trap General Exceptions. All exceptions that would be routed to EL1 are routed to EL2
    ArmWriteHcr(ARM_HCR_TGE);

    /* Enable Timer access for non-secure EL1 and EL0
       The cnthctl_el2 register bits are architecturally
       UNKNOWN on reset.
       Disable event stream as it is not in use at this stage
    */
    ArmWriteCntHctl(CNTHCTL_EL2_EL1PCTEN | CNTHCTL_EL2_EL1PCEN);
  }

  /* Enable program flow prediction, if supported */
  ArmEnableBranchPrediction();

  // Declare UEFI region
  MemoryBase     = FixedPcdGet32(PcdSystemMemoryBase);
  MemorySize     = FixedPcdGet32(PcdSystemMemorySize);
  UefiMemoryBase = FixedPcdGet32(PcdUefiMemPoolBase);
  UefiMemorySize = FixedPcdGet32(PcdUefiMemPoolSize);
  StackBase      = (VOID *)(UefiMemoryBase + UefiMemorySize - StackSize);

  DEBUG(
      (EFI_D_INFO | EFI_D_LOAD,
       "UEFI Memory Base = 0x%llx, Size = 0x%llx \n"
       "Stack Base = 0x%llx, Stack Size = 0x%llx \n",
       UefiMemoryBase, UefiMemorySize, StackBase, StackSize));

  // Set up HOB
  HobList = HobConstructor(
      (VOID *)UefiMemoryBase, UefiMemorySize, (VOID *)UefiMemoryBase,
      StackBase);

  PrePeiSetHobList (HobList);

  // Invalidate cache
  InvalidateDataCacheRange(
      (VOID *)(UINTN)PcdGet64(PcdFdBaseAddress), PcdGet32(PcdFdSize));

  // v13.6: band before the MMU exists. v13.5 stopped inside MemoryPeim with
  // the panel still all white from PlatformInitialize and no band from the
  // 380/420/460 stages, so this is the marker that separates "died in the
  // memory map" from "never got here".
  PrePiFill (0x00FF00FF);
  // (v13.14: was PrePiStage (340, 0x00FF00FF) - a 36-line band.)

  // Initialize MMU
  Status = MemoryPeim(UefiMemoryBase, UefiMemorySize);
  ASSERT_EFI_ERROR (Status);

  PrePiFill (0x0000FF00);

  // Add HOBs
  BuildStackHob ((UINTN)StackBase, StackSize);

  // TODO: Call CpuPei as a library
  BuildCpuHob (ArmGetPhysicalAddressBits (), PcdGet8 (PcdPrePiCpuIoSize));

  // Set the Boot Mode
  SetBootMode (BOOT_WITH_DEFAULT_SETTINGS);

  // Initialize Platform HOBs (CpuHob and FvHob)
  DEBUG((EFI_D_INFO, "PlatformPeim In \n"));
  Status = PlatformPeim();
  ASSERT_EFI_ERROR (Status);

  PrePiFill (0x000000FF);

  // Now, the HOB List has been initialized, we can register performance information
  // PERF_START (NULL, "PEI", NULL, StartTimeStamp);

  // SEC phase needs to run library constructors by hand.
  ProcessLibraryConstructorList();

  PrePiFill (0x00FFFF00);

  //
  // v12.8: FvMain is LZMA-wrapped inside FVMAIN_COMPACT again (the layout every
  // working port in this tree uses), so decompress it first and paint the
  // result before touching the loader.
  //
  Status = DecompressFirstFv ();
  // v13.14: cyan = "DecompressFirstFv() returned". The probes are BLACK on
  // it: readable, and impossible to confuse with the black screen
  // SimpleFbDxe paints the moment DXE starts executing.
  PrePiFill (0x0000FFFF);
  DebugScreenText (24, 748, "DCV:", 0x00000000);
  DebugScreenHex64 (200, 748, (UINT64)Status, 0x00000000);
  DebugScreenKick ();

  DebugScreenText (24, 1000, "V1414", 0x00000000);
  DebugScreenKick ();


  Status = LoadDxeCoreFromFv(NULL, 0);
  DebugScreenText (24, 820, "LDR:", 0x00000000);
  DebugScreenHex64 (200, 820, (UINT64)Status, 0x00000000);
  DebugScreenKick ();
  PrePiStatus (900, (UINTN)Status);
  ASSERT_EFI_ERROR (Status);

}
VOID
CEntryPoint(
  IN VOID *StackBase,
  IN UINTN StackSize
  )
{
  // Do platform specific initialization here
  PlatformInitialize();

  // Goto primary Main.
  PrePiMain(StackBase, StackSize);

  // DXE Core should always load and never return
  ASSERT(FALSE);
}

VOID
SecondaryCEntryPoint(
  IN  UINTN  MpId
  )
{
  // We must never get into this function on UniCore system
  ASSERT(FALSE);
}