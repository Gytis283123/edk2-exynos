/** @file

  Copyright (c) 2024, Galaxy A54 5G (SM-A546B) port contributors.

  SPDX-License-Identifier: BSD-2-Clause-Patent

  Early AArch64 exception vector table for the Exynos 1380 PrePi.

  The base tree fills PcdCpuVectorBaseAddress with a "b dead" table and
  (after the VBAR wiring fix) points VBAR at it, so any early exception
  hangs silently. This a54x-specific table is installed as the very
  first action of PlatformInitialize and replaces the dead-loop table
  with a handler that prints the fault context over the debug UART and
  then halts, turning an unexplainable reset/boot loop into a one-line
  diagnosis:

    - data abort while painting the framebuffer  -> wrong fb address or
      the splash buffer is still S2MPU-protected (fb unlock SFR wrong)
    - abort inside HOB/MMU setup                 -> memory map problem
    - SErrors routed to EL2                      -> monitor routed them
      here instead of EL3; the print makes the routing visible

  The handler never returns, so the phone hangs at the splash screen
  instead of resetting. With a UART attached the faulting PC/ESR/FAR
  identify the exact access; without one, a frozen splash (instead of a
  reboot loop) still proves the payload ran and faulted late.

**/

#include <AsmMacroIoLibV8.h>

.text
.align 3

GCC_ASM_EXPORT (EarlyExceptionsInstall)

// ELF section for the C-side reference; the table is referenced purely
// by its address, no linker symbols needed in C.
GCC_ASM_IMPORT (EarlyExceptionHandler)

// 16 exception classes, 128 bytes each, VBAR requires 2 KB alignment.
.align 11
ExceptionVectors:
  b _CommonVector
  .space 0x7C
  b _CommonVector
  .space 0x7C
  b _CommonVector
  .space 0x7C
  b _CommonVector
  .space 0x7C
  b _CommonVector
  .space 0x7C
  b _CommonVector
  .space 0x7C
  b _CommonVector
  .space 0x7C
  b _CommonVector
  .space 0x7C
  b _CommonVector
  .space 0x7C
  b _CommonVector
  .space 0x7C
  b _CommonVector
  .space 0x7C
  b _CommonVector
  .space 0x7C
  b _CommonVector
  .space 0x7C
  b _CommonVector
  .space 0x7C
  b _CommonVector
  .space 0x7C
  b _CommonVector
  .space 0x7C

//
// Common entry: pass ELR/ESR/FAR/SPSR of the current exception level to
// the C handler (x0..x3) and let it report. The handler never returns.
//
_CommonVector:
  mrs x21, CurrentEl

  cmp x21, #0xC
  b.eq _ReadEl3
  cmp x21, #0x8
  b.eq _ReadEl2

  // EL1 (or anything unexpected)
  mrs x0, elr_el1
  mrs x1, esr_el1
  mrs x2, far_el1
  mrs x3, spsr_el1
  b _CallHandler

_ReadEl3:
  mrs x0, elr_el3
  mrs x1, esr_el3
  mrs x2, far_el3
  mrs x3, spsr_el3
  b _CallHandler

_ReadEl2:
  mrs x0, elr_el2
  mrs x1, esr_el2
  mrs x2, far_el2
  mrs x3, spsr_el2

_CallHandler:
  // x4 = LR (who called into the faulting code), x5 = SP.
  mov x4, x30
  mov x5, sp
  bl EarlyExceptionHandler

// Belt and braces: if the handler ever returns, park here.
_Park:
  wfi
  b _Park

//
// VOID EarlyExceptionsInstall (VOID)
//
// Point the current exception level's VBAR at the table above. Runs at
// the EL S-Boot handed off to (normally EL2).
//
ASM_PFX(EarlyExceptionsInstall):
  adr x0, ExceptionVectors
  mrs x1, CurrentEl

  cmp x1, #0xC
  b.eq _InstallEl3
  cmp x1, #0x8
  b.eq _InstallEl2

  msr vbar_el1, x0
  b _InstallDone

_InstallEl3:
  msr vbar_el3, x0
  b _InstallDone

_InstallEl2:
  msr vbar_el2, x0
  // Also arm EL1: the DXE core runs at EL1, and without this a fault there uses
  // whatever table S-Boot left behind (silent reset, no report).
  msr vbar_el1, x0

_InstallDone:
  dsb sy
  isb
  ret
