/** @file

  Copyright (c) 2024, Galaxy A54 5G (SM-A546B) port contributors.

  SPDX-License-Identifier: BSD-2-Clause-Patent

  On-screen debug renderer - see DebugScreen.h.

  Glyphs are 8 rows of 8 bits, bit 7 = leftmost pixel. Scale factor 4
  (32 px glyphs) keeps hex strings readable on a 1080-wide panel.

**/

#include <Base.h>
#include <Library/PcdLib.h>
#include "DebugScreen.h"

#define GLYPH_W   8
#define GLYPH_H   8
#define SCALE     4
#define ADVANCE   (GLYPH_W * SCALE)

// "0123456789ABCDEF :LR" - index maps to the glyph table below.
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
  { 0x18, 0x3C, 0x66, 0x66, 0x7E, 0x66, 0x66, 0x00 },  // A
  { 0x7C, 0x66, 0x66, 0x7C, 0x66, 0x66, 0x7C, 0x00 },  // B
  { 0x3C, 0x66, 0x60, 0x60, 0x60, 0x66, 0x3C, 0x00 },  // C
  { 0x78, 0x6C, 0x66, 0x66, 0x66, 0x6C, 0x78, 0x00 },  // D
  { 0x7E, 0x60, 0x60, 0x7C, 0x60, 0x60, 0x7E, 0x00 },  // E
  { 0x7E, 0x60, 0x60, 0x7C, 0x60, 0x60, 0x60, 0x00 },  // F
  { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },  // space
  { 0x00, 0x18, 0x18, 0x00, 0x18, 0x18, 0x00, 0x00 },  // :
  { 0x60, 0x60, 0x60, 0x60, 0x60, 0x60, 0x7E, 0x00 },  // L
  { 0x7C, 0x66, 0x66, 0x7C, 0x70, 0x68, 0x66, 0x00 },  // R
  { 0x3C, 0x60, 0x60, 0x3C, 0x0C, 0x0C, 0x3C, 0x00 },  // S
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
  if (C >= 'A' && C <= 'F') {
    return 10 + (C - 'A');
  }
  if (C == ':') {
    return 17;
  }
  if (C == 'L') {
    return 18;
  }
  if (C == 'R') {
    return 19;
  }
  if (C == 'S') {
    return 20;
  }
  return 16;   // space
}

VOID
DebugScreenFill (
  IN UINT32   Color
  )
{
  volatile UINT32 *Fb =
    (volatile UINT32 *)(UINTN)FixedPcdGet32 (PcdMipiFrameBufferAddress);
  UINT32 Pixels = FixedPcdGet32 (PcdMipiFrameBufferWidth) *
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
  volatile UINT32 *Fb =
    (volatile UINT32 *)(UINTN)FixedPcdGet32 (PcdMipiFrameBufferAddress);
  UINT32 Width  = FixedPcdGet32 (PcdMipiFrameBufferWidth);
  UINT32 Height = FixedPcdGet32 (PcdMipiFrameBufferHeight);
  UINTN  Column = 0;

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
