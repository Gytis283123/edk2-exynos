/** @file

  Copyright (c) 2024, Galaxy A54 5G (SM-A546B) port contributors.

  SPDX-License-Identifier: BSD-2-Clause-Patent

  SerialPortLib for Exynos 1380 (S5E8835) USI uart0.

  Facts (from the Samsung s5e8835 kernel DTS and serial driver):
   - uart0: 0x13800000, "samsung,exynos-uart" + "samsung,usi-serial-v2",
     fifo-size 0x100, IRQ (SPI) 0x190, and "samsung,dbg-uart-ch" -
     uart0 is the debug UART S-Boot itself uses.
   - uart0 source clock (samsung,source-clock-rate): 0x7F13BD0 =
     133,250,000 Hz (133.25 MHz), NOT the 25 MHz the Exynos 9820/990
     USI ports run at. If divisors are ever reprogrammed, this is the
     value to use (PcdUart0InputClockHz).
   - Pads: uart0-bus = gpq0-0 / gpq0-1 on pinctrl@11850000,
     pin-function 2, pull-up enabled (DTS uart0-bus node).
   - gpq0 bank: pctl base +0x40 (s5e8835_pin_alive in the kernel
     pinctrl driver); alive bank registers: CON +0x00, DAT +0x04,
     PUD +0x08, DRV +0x0c (exynos850_bank_type_alive).
   - Register model (serial_s3c.h): ULCON 0x00, UCON 0x04, UFCON 0x08,
     UMCON 0x0C, UTRSTAT 0x10, UERSTAT 0x14, UFSTAT 0x18, UTXH 0x20,
     URXH 0x24, UBRDIV 0x28, USI_CON 0xC4, USI_OPTION 0xC8.

  Handoff strategy: S-Boot has uart0 alive and producing output at the
  time ABL jumps to our payload (it is the debug UART). We therefore do
  NOT reprogram ULCON/UCON/UBRDIV/UDIVSLOT at init - a wrong divisor
  (e.g. assuming the 9820's 25 MHz input clock) garbles or kills the
  console, and an unverified clock assumption is exactly how the first
  bring-up attempt hung on the logo. Pads are (re)applied and FIFO mode
  is enabled only if S-Boot has not already set it, so a warm restart
  from our own UEFI still gets a working console.

  Every register poll is bounded. If the UART block is unpowered or its
  clock is gated (register reads return 0), SerialPortWrite degrades to
  a no-op after UART_POLL_LIMIT iterations instead of hanging forever;
  an early DEBUG print can never wedge the boot at a static logo again.

**/

#include <Base.h>
#include <Library/IoLib.h>
#include <Library/PcdLib.h>
#include <Library/SerialPortLib.h>
#include <Library/ArmLib.h>

// uart0 register offsets (serial_s3c.h)
#define S3C2410_ULCON   0x00
#define S3C2410_UCON    0x04
#define S3C2410_UFCON   0x08
#define S3C2410_UMCON   0x0C
#define S3C2410_UTRSTAT 0x10
#define S3C2410_UERSTAT 0x14
#define S3C2410_UFSTAT  0x18
#define S3C2410_UTXH    0x20
#define S3C2410_URXH    0x24
#define S3C2410_UBRDIV  0x28
#define S3C2443_DIVSLOT 0x2C
#define USI_CON         0xC4
#define USI_OPTION      0xC8

// UCON: TX/RX interrupt-request mode (level), IRQ enabled
#define S3C2410_UCON_TXIRQMODE  (1 << 2)
#define S3C2410_UCON_RXIRQMODE  (1 << 0)
#define UCON_BASIC  (S3C2410_UCON_TXIRQMODE | S3C2410_UCON_RXIRQMODE)

// UFCON: FIFO mode (S-Boot enables it; we only force it if unset)
#define S3C2410_UFCON_FIFOMODE  (1 << 0)
#define UFCON_BASIC  (S3C2410_UFCON_FIFOMODE)
#define UTRSTAT_TXE  (1 << 2)
#define UTRSTAT_RXDR (1 << 0)

// Bounded polling: a dead/unclocked UART block returns 0 on every read
// and must never spin forever. 115200 baud * 64-byte FIFO depth gives a
// worst-case drain of a few ms; 100k iterations is a generous bound.
#define UART_POLL_LIMIT  (100000)

// GPIO_ALIVE pinctrl
#define EXYNOS1380_GPIO_ALIVE_BASE 0x11850000
#define EXYNOS1380_GAQ0_BANK       0x40
#define EXYNOS1380_BANK_CON        0x00
#define EXYNOS1380_BANK_PUD        0x08
#define GPQ0_UART_FUNC             0x2
#define GPQ0_PUD_UP                0x3   // 2 bits per pin: 11b = pull-up

STATIC UINTN mUartBase = 0;
STATIC BOOLEAN mUartInitialized = FALSE;

STATIC
VOID
UartProgramPads (
  VOID
  )
{
  UINTN Bank = EXYNOS1380_GPIO_ALIVE_BASE + EXYNOS1380_GAQ0_BANK;

  // gpq0-0 (UART RX), gpq0-1 (UART TX): function 2, both via CON low nibbles
  MmioAndThenOr32 (Bank + EXYNOS1380_BANK_CON, ~0xFFu, (GPQ0_UART_FUNC << 0) | (GPQ0_UART_FUNC << 4));

  // Pull-up enable for both pins (2 bits each: pin0 -> [3:0], pin1 -> [7:4])
  MmioAndThenOr32 (Bank + EXYNOS1380_BANK_PUD, ~0xFFu, (GPQ0_PUD_UP << 0) | (GPQ0_PUD_UP << 4));
}

RETURN_STATUS
EFIAPI
SerialPortInitialize (
  VOID
  )
{
  UINTN Base;
  UINT32 Ucon;

  if (mUartInitialized) {
    return RETURN_SUCCESS;
  }

  Base = (UINTN)FixedPcdGet32 (PcdUart0Base);
  mUartBase = Base;

  // Pinctrl: route gpq0-0/gpq0-1 to uart0 with pull-ups. Safe to redo:
  // if S-Boot already muxed the pads, this writes the same values back.
  UartProgramPads ();

  // S-Boot continuation: uart0 is the debug UART and is already
  // programmed (8N1, FIFO, correct divisors for the 133.25 MHz source
  // clock). Re-deriving UBRDIV/UDIVSLOT here with an unverified clock
  // assumption garbles or kills the console; we keep the live config.
  //
  // Only force FIFO mode if S-Boot has not enabled it already, so TX
  // status polling (UTRSTAT) follows the model S-Boot set up.
  if ((MmioRead32 (Base + S3C2410_UFCON) & S3C2410_UFCON_FIFOMODE) == 0) {
    MmioWrite32 (Base + S3C2410_UFCON, UFCON_BASIC);
  }

  // Sanitize UCON: make sure TX/RX are enabled even after a warm restart
  // from our own UEFI, without touching the clock-select bits.
  Ucon = MmioRead32 (Base + S3C2410_UCON);
  if ((Ucon & UCON_BASIC) != UCON_BASIC) {
    MmioWrite32 (Base + S3C2410_UCON, Ucon | UCON_BASIC);
  }

  mUartInitialized = TRUE;
  return RETURN_SUCCESS;
}

STATIC
BOOLEAN
UartTxReady (
  VOID
  )
{
  UINT32 Spin;

  for (Spin = 0; Spin < UART_POLL_LIMIT; Spin++) {
    if (MmioRead32 (mUartBase + S3C2410_UTRSTAT) & UTRSTAT_TXE) {
      return TRUE;
    }
  }

  return FALSE;
}

STATIC
VOID
UartPutChar (
  IN CHAR8  Ch
  )
{
  if (mUartBase == 0) {
    return;
  }

  if (!UartTxReady ()) {
    return;   // UART dead/gated: drop the byte, never hang the boot
  }

  MmioWrite8 (mUartBase + S3C2410_UTXH, (UINT8)Ch);
}

// ---- RAM console: REMOVED (v7.5) ------------------------------------------
//
// v7.3/v7.4 mirrored every SerialPortWrite byte into a "persistent RAM
// console" at 0xFD010000. That address sits inside the `debug` FDT
// reserved-memory region (0xFD000000+), which is monitor-owned at
// handoff. v7.4 - which performed no framebuffer write, no HVC and no
// probe (PcdEnableFbPaint was FALSE) - still clean-reset the phone
// instantly, and these mirror writes were its only device writes besides
// UART SFRs S-Boot itself uses. By elimination, writing 0xFD010000
// triggers the same monitor-generated SOFT reset as an ungranted
// framebuffer write (proven independently by the v8a shim-only build).
// The mirror is gone until a region S-Boot demonstrably preserves is
// identified; the console is UART-only again.

UINTN
EFIAPI
SerialPortWrite (
  IN UINT8     *Buffer,
  IN UINTN     NumberOfBytes
  )
{
  UINTN i;

  if (Buffer == NULL || NumberOfBytes == 0) {
    return 0;
  }

  if (mUartBase == 0) {
    return NumberOfBytes;
  }

  for (i = 0; i < NumberOfBytes; i++) {
    if (Buffer[i] == '\n') {
      UartPutChar ('\r');
    }
    UartPutChar (Buffer[i]);
  }

  return NumberOfBytes;
}

UINTN
EFIAPI
SerialPortRead (
  IN  UINT8     *Buffer,
  IN  UINTN     NumberOfBytes
  )
{
  UINTN i;

  if (Buffer == NULL || mUartBase == 0) {
    return 0;
  }

  for (i = 0; i < NumberOfBytes; i++) {
    UINT32 Spin;

    for (Spin = 0; Spin < UART_POLL_LIMIT; Spin++) {
      if (MmioRead32 (mUartBase + S3C2410_UTRSTAT) & UTRSTAT_RXDR) {
        break;
      }
    }

    if (Spin == UART_POLL_LIMIT) {
      return i;   // no data arrived; return what we have
    }

    Buffer[i] = MmioRead8 (mUartBase + S3C2410_URXH);
  }

  return NumberOfBytes;
}

BOOLEAN
EFIAPI
SerialPortPoll (
  VOID
  )
{
  if (mUartBase == 0) {
    return FALSE;
  }

  return (MmioRead32 (mUartBase + S3C2410_UTRSTAT) & UTRSTAT_RXDR) != 0;
}

RETURN_STATUS
EFIAPI
SerialPortSetControl (
  IN UINT32 Control
  )
{
  return RETURN_UNSUPPORTED;
}

RETURN_STATUS
EFIAPI
SerialPortGetControl (
  OUT UINT32 *Control
  )
{
  if (Control == NULL || mUartBase == 0) {
    return RETURN_UNSUPPORTED;
  }

  *Control = 0;

  if (!SerialPortPoll ()) {
    *Control |= EFI_SERIAL_INPUT_BUFFER_EMPTY;
  }

  if (UartTxReady ()) {
    *Control |= EFI_SERIAL_OUTPUT_BUFFER_EMPTY;
  }

  return RETURN_SUCCESS;
}

RETURN_STATUS
EFIAPI
SerialPortSetAttributes (
  IN OUT UINT64             *BaudRate,
  IN OUT UINT32             *ReceiveFifoDepth,
  IN OUT UINT32             *Timeout,
  IN OUT EFI_PARITY_TYPE    *Parity,
  IN OUT UINT8              *DataBits,
  IN OUT EFI_STOP_BITS_TYPE *StopBits
  )
{
  return RETURN_UNSUPPORTED;
}
