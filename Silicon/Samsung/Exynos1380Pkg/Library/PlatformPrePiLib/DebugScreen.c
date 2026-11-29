/** @file

  Copyright (c) 2024, Galaxy A54 5G (SM-A546B) port contributors.

  SPDX-License-Identifier: BSD-2-Clause-Patent

  On-screen debug renderer - see DebugScreen.h.

  Glyphs are 8 rows of 8 bits, bit 7 = leftmost pixel. Scale factor 5
  (40 px glyphs) fits 16 hex digits plus a 4-character label inside 2340 px
  and leaves an 8-px gap at the 48-px row pitch the diagnostics use.

**/

#include <Base.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/IoLib.h>
#include <Library/PcdLib.h>
#include "DebugScreen.h"

#define GLYPH_W   8
#define GLYPH_H   8
#define SCALE     5
#define ADVANCE   (GLYPH_W * SCALE)

// Inert until PlatformInitialize proves the splash buffer writable. See
// DebugScreen.h - an unguarded write here resets the whole phone.
STATIC BOOLEAN mFbAvailable = FALSE;

//
// DECON re-arm. The DECON is left by the bootloader in COMMAND MODE with a
// hardware (TE) trigger, so it pushes one frame to the DSIM only when asked
// and otherwise the panel keeps its last frame. Proven on hardware: a payload
// that filled 0xFA200000 white and then re-armed the trigger turned the panel
// white, while identical paints with no re-arm changed nothing at all.
// (cal_qt/regs-decon.h: TRIG_CON 0x0030, HW_TRIG_MASK_DECON bit 4,
// HW_TRIG_EN bit 0; SHD_REG_UP_REQ 0x0050, SHD_REG_UP_REQ_GLOBAL bit 31.)
//
#define DECON_BASE            0x14940000U
#define DECON_TRIG_CON        0x0030U
#define DECON_SHD_REG_UP_REQ  0x0050U
#define DECON_HW_TRIG_MASK    (1U << 4)
#define DECON_HW_TRIG_EN      (1U << 0)
#define DECON_SHD_UP_GLOBAL   (1U << 31)

VOID
DebugScreenKick (
  VOID
  )
{
  UINT32 Trig;

  WriteBackInvalidateDataCacheRange (
    (VOID *)(UINTN)FixedPcdGet32 (PcdMipiFrameBufferAddress),
    (UINTN)FixedPcdGet32 (PcdMipiFrameBufferWidth) *
    (UINTN)FixedPcdGet32 (PcdMipiFrameBufferHeight) * 4
    );

  MmioWrite32 (DECON_BASE + DECON_SHD_REG_UP_REQ, DECON_SHD_UP_GLOBAL);
  Trig  = MmioRead32 (DECON_BASE + DECON_TRIG_CON);
  Trig &= ~DECON_HW_TRIG_MASK;
  Trig |= DECON_HW_TRIG_EN;
  MmioWrite32 (DECON_BASE + DECON_TRIG_CON, Trig);
}

VOID
DebugScreenBar (
  IN UINT32  Y,
  IN UINT32  Height,
  IN UINT32  Color
  )
{
  volatile UINT32 *Fb;
  UINT32          Width;
  UINT32          MaxY;
  UINT32          Row;
  UINT32          Col;

  if (!mFbAvailable) {
    return;
  }

  Fb    = (volatile UINT32 *)(UINTN)FixedPcdGet32 (PcdMipiFrameBufferAddress);
  Width = FixedPcdGet32 (PcdMipiFrameBufferWidth);
  MaxY  = FixedPcdGet32 (PcdMipiFrameBufferHeight);

  for (Row = Y; Row < Y + Height && Row < MaxY; Row++) {
    for (Col = 0; Col < Width; Col++) {
      Fb[Row * Width + Col] = Color;
    }
  }

  DebugScreenKick ();
}

VOID
DebugScreenSetAvailable (
  IN BOOLEAN  Available
  )
{
  mFbAvailable = Available;
}

BOOLEAN
DebugScreenIsAvailable (
  VOID
  )
{
  return mFbAvailable;
}

// "0123456789ABCDEF :LR" - index maps to the glyph table below.
// 0-9, then A-Z, then ':', then space. Every label on screen is uppercase
// ASCII, so full coverage matters: the previous table only had 0-9, A-F and
// L/R/S, and GlyphIndex() silently mapped everything else to a blank, which is
// why "FV:", "PE:", "HND:", "ENT:", "LDR:" and "V129" printed as gaps.
static const UINT8 mFont[][GLYPH_H] = {
  { 0x3C, 0x66, 0x66, 0x66, 0x66, 0x66, 0x3C, 0x00 },  // 0
  { 0x18, 0x38, 0x18, 0x18, 0x18, 0x18, 0x3C, 0x00 },  // 1
  { 0x3C, 0x66, 0x06, 0x0C, 0x30, 0x60, 0x7E, 0x00 },  // 2
  { 0x3C, 0x66, 0x06, 0x1C, 0x06, 0x66, 0x3C, 0x00 },  // 3
  { 0x0C, 0x1C, 0x3C, 0x6C, 0x7E, 0x0C, 0x0C, 0x00 },  // 4
  { 0x7E, 0x60, 0x7C, 0x06, 0x06, 0x66, 0x3C, 0x00 },  // 5
  { 0x3C, 0x60, 0x60, 0x7C, 0x66, 0x66, 0x3C, 0x00 },  // 6
  { 0x7E, 0x06, 0x0C, 0x18, 0x30, 0x30, 0x30, 0x00 },  // 7
  { 0x3C, 0x66, 0x66, 0x3C, 0x66, 0x66, 0x3C, 0x00 },  // 8
  { 0x3C, 0x66, 0x66, 0x3E, 0x06, 0x06, 0x3C, 0x00 },  // 9
  { 0x3C, 0x66, 0x66, 0x7E, 0x66, 0x66, 0x66, 0x00 },  // A
  { 0x7C, 0x66, 0x66, 0x7C, 0x66, 0x66, 0x7C, 0x00 },  // B
  { 0x3C, 0x66, 0x60, 0x60, 0x60, 0x66, 0x3C, 0x00 },  // C
  { 0x78, 0x6C, 0x66, 0x66, 0x66, 0x6C, 0x78, 0x00 },  // D
  { 0x7E, 0x60, 0x60, 0x7C, 0x60, 0x60, 0x7E, 0x00 },  // E
  { 0x7E, 0x60, 0x60, 0x7C, 0x60, 0x60, 0x60, 0x00 },  // F
  { 0x3C, 0x66, 0x60, 0x6E, 0x66, 0x66, 0x3C, 0x00 },  // G
  { 0x66, 0x66, 0x66, 0x7E, 0x66, 0x66, 0x66, 0x00 },  // H
  { 0x3C, 0x18, 0x18, 0x18, 0x18, 0x18, 0x3C, 0x00 },  // I
  { 0x1E, 0x0C, 0x0C, 0x0C, 0x0C, 0x6C, 0x38, 0x00 },  // J
  { 0x66, 0x6C, 0x78, 0x70, 0x78, 0x6C, 0x66, 0x00 },  // K
  { 0x60, 0x60, 0x60, 0x60, 0x60, 0x60, 0x7E, 0x00 },  // L
  { 0x63, 0x77, 0x7F, 0x6B, 0x63, 0x63, 0x63, 0x00 },  // M
  { 0x66, 0x76, 0x7E, 0x7E, 0x6E, 0x66, 0x66, 0x00 },  // N
  { 0x3C, 0x66, 0x66, 0x66, 0x66, 0x66, 0x3C, 0x00 },  // O
  { 0x7C, 0x66, 0x66, 0x7C, 0x60, 0x60, 0x60, 0x00 },  // P
  { 0x3C, 0x66, 0x66, 0x66, 0x6A, 0x6C, 0x36, 0x00 },  // Q
  { 0x7C, 0x66, 0x66, 0x7C, 0x6C, 0x66, 0x66, 0x00 },  // R
  { 0x3C, 0x66, 0x60, 0x3C, 0x06, 0x66, 0x3C, 0x00 },  // S
  { 0x7E, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x00 },  // T
  { 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x3C, 0x00 },  // U
  { 0x66, 0x66, 0x66, 0x66, 0x66, 0x3C, 0x18, 0x00 },  // V
  { 0x63, 0x63, 0x63, 0x6B, 0x7F, 0x77, 0x63, 0x00 },  // W
  { 0x66, 0x66, 0x3C, 0x18, 0x3C, 0x66, 0x66, 0x00 },  // X
  { 0x66, 0x66, 0x66, 0x3C, 0x18, 0x18, 0x18, 0x00 },  // Y
  { 0x7E, 0x06, 0x0C, 0x18, 0x30, 0x60, 0x7E, 0x00 },  // Z
  { 0x00, 0x18, 0x18, 0x00, 0x18, 0x18, 0x00, 0x00 },  // :
  { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },  // space
};
STATIC
UINT32
GlyphIndex (
  IN CHAR8  C
  )
{
  if (C >= '0' && C <= '9') {
    return C - '0';
  }
  if (C >= 'a' && C <= 'z') {
    C = (CHAR8)(C - 'a' + 'A');
  }
  if (C >= 'A' && C <= 'Z') {
    return 10 + (C - 'A');
  }
  if (C == ':') {
    return 36;
  }
  return 37;   // space
}

VOID
DebugScreenFill (
  IN UINT32   Color
  )
{
  volatile UINT32 *Fb;
  UINT32           Pixels;

  if (!mFbAvailable) {
    return;
  }

  Fb     = (volatile UINT32 *)(UINTN)FixedPcdGet32 (PcdMipiFrameBufferAddress);
  Pixels = FixedPcdGet32 (PcdMipiFrameBufferWidth) *
           FixedPcdGet32 (PcdMipiFrameBufferHeight);

  while (Pixels--) {
    *Fb++ = Color;
  }
}

VOID
DebugScreenText (
  IN UINT32       Px,
  IN UINT32       Py,
  IN CONST CHAR8  *Text,
  IN UINT32       Color
  )
{
  volatile UINT32 *Fb;
  UINT32           Width;
  UINT32           Height;
  UINTN            Column = 0;

  if (!mFbAvailable || Text == NULL) {
    return;
  }

  Fb     = (volatile UINT32 *)(UINTN)FixedPcdGet32 (PcdMipiFrameBufferAddress);
  Width  = FixedPcdGet32 (PcdMipiFrameBufferWidth);
  Height = FixedPcdGet32 (PcdMipiFrameBufferHeight);

  while (*Text != 0) {
    CONST UINT8 *Glyph = mFont[GlyphIndex (*Text++)];
    UINT32      Row;
    UINT32      Col;

    for (Row = 0; Row < GLYPH_H; Row++) {
      UINT32 FbRow = Py + Row * SCALE;
      if (FbRow >= Height) {
        break;
      }
      for (Col = 0; Col < GLYPH_W; Col++) {
        UINT32 FbCol;
        UINT32 Sx;
        UINT32 Sy;

        if ((Glyph[Row] & (0x80 >> Col)) == 0) {
          continue;
        }
        for (Sy = 0; Sy < SCALE; Sy++) {
          for (Sx = 0; Sx < SCALE; Sx++) {
            FbCol = Px + Column * ADVANCE + Col * SCALE + Sx;
            if (FbCol < Width) {
              Fb[(FbRow + Sy) * Width + FbCol] = Color;
            }
          }
        }
      }
    }

    Column++;
    if (Px + Column * ADVANCE >= Width) {
      break;
    }
  }
}

VOID
DebugScreenHex64 (
  IN UINT32   Px,
  IN UINT32   Py,
  IN UINT64   Value,
  IN UINT32   Color
  )
{
  CHAR8  Buf[17];
  INTN   i;

  for (i = 15; i >= 0; i--) {
    UINTN  Nibble = (Value >> (i * 4)) & 0xF;
    Buf[15 - i] = (CHAR8)((Nibble < 10) ? ('0' + Nibble) : ('A' + Nibble - 10));
  }
  Buf[16] = 0;

  DebugScreenText (Px, Py, Buf, Color);
}
