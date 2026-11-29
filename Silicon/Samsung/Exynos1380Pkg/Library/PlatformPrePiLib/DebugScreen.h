/** @file

  Copyright (c) 2024, Galaxy A54 5G (SM-A546B) port contributors.

  SPDX-License-Identifier: BSD-2-Clause-Patent

  On-screen debug renderer for the UART-less bring-up phase: a 19-glyph
  8x8 bitmap font ("0-9 A-F : space") drawn straight into the S-Boot
  splash framebuffer, byte-order-proof colours only (white/black).

  This gives the phone a UART-equivalent console without any hardware:
  faults print their ESR/ELR/FAR as hex digits, and boot phases leave
  progress markers that a photo can read.

**/

#ifndef __DEBUG_SCREEN_H__
#define __DEBUG_SCREEN_H__

#include <Base.h>

// White/black are identical in RGB888 and BGR888 - no pixel-format risk.
#define DEBUG_SCREEN_COLOR_WHITE  0x00FFFFFFu
#define DEBUG_SCREEN_COLOR_BLACK  0x00000000u

//
// Framebuffer access gate.
//
// On the A54 the S-Boot splash buffer is owned by the monitor (H-Arx /
// S2MPU) at handoff: the FIRST CPU write to it - even a single pixel -
// is answered with a clean PMU software reset (BORE: SOFT,
// INFORM3(abc0ead0)). Exception vectors cannot catch that because the
// reset is generated outside the CPU.
//
// So every framebuffer write in this library goes through these
// renderers, and they are inert until PlatformInitialize has obtained a
// monitor grant for the region and proven the buffer writable. Call
// DebugScreenSetAvailable(TRUE) only after that proof.
//
VOID
DebugScreenSetAvailable (
  IN BOOLEAN  Available
  );

// TRUE once the framebuffer has been proven CPU-writable.
BOOLEAN
DebugScreenIsAvailable (
  VOID
  );

// Draw an ASCII string (only "0-9A-F : " glyphs are defined; anything
// else renders as space) with a 4x scale at pixel (Px, Py).
VOID
DebugScreenText (
  IN UINT32     Px,
  IN UINT32     Py,
  IN CONST CHAR8  *Text,
  IN UINT32     Color
  );

// Render a 64-bit value as 16 hex digits at (Px, Py).
VOID
DebugScreenHex64 (
  IN UINT32   Px,
  IN UINT32   Py,
  IN UINT64   Value,
  IN UINT32   Color
  );

// Fill the whole framebuffer with Color.
VOID
DebugScreenFill (
  IN UINT32   Color
  );

//
// Push everything drawn so far to the panel.
//
// The DECON runs in COMMAND MODE with a hardware TE trigger, so it only sends
// a frame when re-armed. Nothing painted on this screen reaches the panel
// until this is called - that is why every earlier "paint the framebuffer"
// experiment looked like a no-op.
//
VOID
DebugScreenKick (
  VOID
  );

// Draw a horizontal band that spans the full width and kick it to the panel.
// Used for boot-stage markers: one bar per stage reached.
VOID
DebugScreenBar (
  IN UINT32  Y,
  IN UINT32  Height,
  IN UINT32  Color
  );

#endif // __DEBUG_SCREEN_H__
