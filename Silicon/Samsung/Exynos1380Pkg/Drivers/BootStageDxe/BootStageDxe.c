/** @file

  BootStageDxe - DXE-side heartbeat on the panel.

  Copyright (c) 2024, Galaxy A54 5G (SM-A546B) port contributors.

  SPDX-License-Identifier: BSD-2-Clause-Patent

  Why this exists: the panel is the only console this phone has. PrePi can
  paint stage bars, but everything after the handoff was invisible - a hang
  inside the DXE core, an ASSERT in a driver (DEBUG builds halt on ASSERT),
  or a driver that never got dispatched all looked identical: nothing.

  This driver runs as soon as the DXE dispatcher gets to it, paints a green
  band at the bottom of the panel and then advances a green column every
  250 ms. So:

    white screen, no green    DXE never dispatched a single driver
    green band, columns stuck  DXE is alive, something later hangs/asserts
    green columns advancing    DXE is running normally

  The DECON is re-armed after every paint (it is left in COMMAND MODE with a
  hardware TE trigger by the bootloader, so it only sends a frame when asked).

**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/PcdLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>

#define DECON_BASE            0x14940000U
#define DECON_TRIG_CON        0x0030U
#define DECON_SHD_REG_UP_REQ  0x0050U
#define DECON_HW_TRIG_MASK    (1U << 4)
#define DECON_HW_TRIG_EN      (1U << 0)
#define DECON_SHD_UP_GLOBAL   (1U << 31)

#define GREEN                 0x0000FF00U
#define BLUE                  0x00FF0000U

STATIC UINT32  mTicks;
STATIC UINT32  mWidth;
STATIC UINT32  mHeight;
STATIC UINT32  *mFb;

STATIC
VOID
Kick (
  VOID
  )
{
  UINT32 Trig;

  WriteBackInvalidateDataCacheRange (
    (VOID *)(UINTN)mFb,
    (UINTN)mWidth * mHeight * sizeof (UINT32)
    );

  MmioWrite32 (DECON_BASE + DECON_SHD_REG_UP_REQ, DECON_SHD_UP_GLOBAL);
  Trig  = MmioRead32 (DECON_BASE + DECON_TRIG_CON);
  Trig &= ~DECON_HW_TRIG_MASK;
  Trig |= DECON_HW_TRIG_EN;
  MmioWrite32 (DECON_BASE + DECON_TRIG_CON, Trig);
}

STATIC
VOID
FillRect (
  IN UINT32  X,
  IN UINT32  Y,
  IN UINT32  W,
  IN UINT32  H,
  IN UINT32  Color
  )
{
  UINT32 Row;
  UINT32 Col;

  for (Row = Y; Row < Y + H && Row < mHeight; Row++) {
    for (Col = X; Col < X + W && Col < mWidth; Col++) {
      mFb[Row * mWidth + Col] = Color;
    }
  }
}

STATIC
VOID
EFIAPI
Heartbeat (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  UINT32 Column;

  mTicks++;
  Column = mTicks % (mWidth / 20);

  /* one 20 px column per tick, painted left to right on the row above the
   * band - a stuck firmware leaves this row frozen */
  FillRect (Column * 20, mHeight - 160, 18, 50, GREEN);
  Kick ();
}

EFI_STATUS
EFIAPI
BootStageDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  EFI_EVENT   Timer;

  mWidth  = FixedPcdGet32 (PcdMipiFrameBufferWidth);
  mHeight = FixedPcdGet32 (PcdMipiFrameBufferHeight);
  mFb     = (UINT32 *)(UINTN)FixedPcdGet32 (PcdMipiFrameBufferAddress);

  if ((mWidth == 0) || (mHeight == 0) || (mFb == NULL)) {
    return EFI_DEVICE_ERROR;
  }

  /* entry marker: a solid green band across the bottom of the panel */
  FillRect (0, mHeight - 100, mWidth, 100, GREEN);
  Kick ();

  /* prove timers/events work too */
  Status = gBS->CreateEvent (EVT_TIMER, TPL_CALLBACK, Heartbeat, NULL, &Timer);
  if (!EFI_ERROR (Status)) {
    gBS->SetTimer (Timer, TimerPeriodic, EFI_TIMER_PERIOD_MICROSECONDS (250000));
  } else {
    /* no timer arch protocol yet: leave a blue pixel row as the marker */
    FillRect (0, mHeight - 110, mWidth, 8, BLUE);
    Kick ();
  }

  return EFI_SUCCESS;
}
