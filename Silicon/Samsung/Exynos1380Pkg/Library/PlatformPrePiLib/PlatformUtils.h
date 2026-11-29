#ifndef __PLATFORM_UTILS_H__
#define __PLATFORM_UTILS_H__

#include <Library/ArmLib.h>

#define EXYNOS1380_UART0_BASE 0x13800000

// Early exception support (EarlyVectors.S + PlatformUtils.c). Installed
// before any device access in PlatformInitialize; the handler reports
// the fault on the debug UART and halts instead of resetting the phone.
VOID
EarlyExceptionsInstall (
  VOID
  );

VOID
EarlyExceptionHandler (
  IN UINT64  Elr,
  IN UINT64  Esr,
  IN UINT64  Far,
  IN UINT64  Spsr,
  IN UINT64  Lr,
  IN UINT64  Sp
  );

// Bounded UART hex dump ("xxxxxxxx: 16 bytes per line"), usable with the
// MMU off. Used for the S-Boot FDT capture (PcdDumpFdtOnUart).
VOID
UartHexDump (
  IN UINT8  *Buffer,
  IN UINTN   Length
  );

#endif // __PLATFORM_UTILS_H__
