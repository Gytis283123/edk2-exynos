/** @file

  Copyright (c) 2024, Galaxy A54 5G (SM-A546B) port contributors.
  Copyright (c) 2022, Renegade Project. All rights reserved.

  SPDX-License-Identifier: BSD-2-Clause-Patent

  Exynos 1380 (S5E8835) early platform initialisation.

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


VOID InitializeSharedUartBuffers(VOID)
{
  INTN* pFbConPosition = (INTN*)(FixedPcdGet32(PcdMipiFrameBufferAddress) + (FixedPcdGet32(PcdMipiFrameBufferWidth) *
                                                                              FixedPcdGet32(PcdMipiFrameBufferHeight) *
                                                                              FixedPcdGet32(PcdMipiFrameBufferPixelBpp) / 8));

  *(pFbConPosition + 0) = 0;
  *(pFbConPosition + 1) = 0;
}

VOID UartInit(VOID)
{
  SerialPortInitialize();

  InitializeSharedUartBuffers();

  DEBUG((EFI_D_INFO, "\nRenegade Project edk2-exynos (AArch64)\n"));
  DEBUG(
      (EFI_D_INFO, "Firmware version %s built %a %a\n\n",
       (CHAR16 *)PcdGetPtr(PcdFirmwareVersionString), __TIME__, __DATE__));
}

VOID PlatformInitialize(VOID)
{
  ARM_MEMORY_REGION_DESCRIPTOR_EX DisplayDesc;
  EFI_STATUS Status;

  // Bring up the UART debug console first so PrePi progress is visible
  // on a serial cable (or on S-Boot's own UART session if it opened one).
  UartInit();

  // Early bring-up beacon: paint the S-Boot cont-splash framebuffer a
  // solid colour before anything else can fail. This runs with the MMU
  // off, so a raw physical write is used and no cache maintenance is
  // needed. The colour is the progress marker on a phone with no
  // verified display driver yet:
  //   RED    = BootShim + FD relocation + first C code all worked
  //   GREEN  = UART init path also survived
  // If the splash stays frozen instead, the payload died earlier (or the
  // fb PCD is wrong) and only the UART can say which.
  {
    volatile UINT32 *Fb = (volatile UINT32 *)(UINTN)FixedPcdGet32(PcdMipiFrameBufferAddress);
    UINT32 Pixels = FixedPcdGet32(PcdMipiFrameBufferWidth) *
                    FixedPcdGet32(PcdMipiFrameBufferHeight);
    // 0x00FF0000 = RGB888 red
    while (Pixels--) {
      *Fb++ = 0x00FF0000;
    }
  }

  // Sanity-check the display region against the configured framebuffer.
  // The memory map carves a 32 MB "Display Reserved" region at 0xF1000000;
  // the fb PCD must point inside it, otherwise SimpleFbDxe would clear
  // memory that belongs to someone else (this exact hazard exists in the
  // base ports, whose 8 MB region is smaller than a 1080p+ framebuffer).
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
  // power controllers. The frame buffer address is an S-Boot cont-splash
  // assumption (see PlatformMemoryMapLib.c) that must be confirmed with a
  // DEBUG build and a serial cable before trusting what is drawn.

  // TODO(a54x): enable MIPI DSI + simple framebuffer once the S-Boot
  // display continuation has been characterised on hardware.
}
