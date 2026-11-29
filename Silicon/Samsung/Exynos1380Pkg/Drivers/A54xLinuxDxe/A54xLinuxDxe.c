/** @file
  A54xLinuxDxe - hand the embedded Linux kernel to its own EFI stub.

  v13.7. This board has no input device at all: exynos1380.fdf carries
  UsbBusDxe/UsbMouseDxe/UsbMassStorageDxe but no UsbKbDxe and no XHCI/EHCI
  host controller driver, and USE_UART=0 leaves SimpleTextInOutSerial out,
  so the "Press ESC in 1 seconds" prompt cannot be answered and the shell
  cannot be typed into. Rather than wait for a human, this driver performs
  the next experiment on its own once DXE is finished:

    1. unpacks the Tiano-compressed stock kernel Image that
       tools/make-pe-wrap.py embedded at RVA 0x01090000 (16.3 MiB instead
       of 38.3 MiB, so the whole payload stays below the RVA 0x02100000 the
       BootShim is copied to),
    2. installs the Samsung device tree (RVA 0x02110000) as the FDT
       configuration table b1b621d5-f19c-41a5-830b-d9152c69aae0, which is
       where the arm64 EFI stub of the kernel looks for it,
    3. paints the panel a solid blue so a photo separates "the kernel took
       the display away from UEFI" from "UEFI is still running",
    4. LoadImage/StartImage's the kernel with the stock cmdline fragments
       that matter for an early bring-up (console=ram, nokaslr, the panel
       parameters), no disk involved.

  Nothing is read from storage: the blobs live in the image's zero
  padding, so the ESP/disk question does not gate this experiment.

  v13.11 answers the one question two flashes failed to: does a frame we
  write reach the panel at all? Every fill now reports the EFI_STATUS of the
  Blt that performed it, the first screen is painted black through the same
  call, and the log readback shows only its last fourteen lines, one blank
  row apart, because a dense wall of small white glyphs is unreadable in a
  photo.

  v13.10 adds a readback of Samsung's kernel log buffer
  (0x200000@0x91200000, the address S-Boot itself passes) as the first
  screen: this kernel has neither fbcon nor simple-framebuffer, so a DRAM
  region that survives a warm reset is the only route its log can take off
  the device. The dump prints before the first load from that region, so an
  S2MPU fault there names itself instead of hanging silently.

  v13.9: the panel is now a staged test, because one photo of the v13.8
  result (a uniform near-white field) could not be attributed: our blue
  fill, the UEFI console and something else all were candidates. The
  driver paints dark blue, prints the GOP mode and the step report, draws
  five colour bars along the bottom, waits 20 s, turns green for 8 s, then
  turns red and only then calls StartImage.

  Outcome map for the resulting photos:
    blue + bars + "linux:" lines -> our fill and the step report, with the
                                    bars proving the pixel format and line
                                    stride; the %r of the failing step is
                                    in the photo,
    the blue never appears       -> the display is not the frame the GOP
                                    describes (see the gop: line on a later
                                    screen) or the driver did not run,
    green after 20 s             -> UEFI survived the whole load path,
    red, then anything else      -> the kernel took DECON away from UEFI,
                                    which is the first proof it executed.

  v13.12 makes the driver a mode switch instead of an unconditional one-way
  trip: the 512-byte A54XESP! header at 0x80751000 has a reserved word that
  used to be zero, and the ESP builder can write "LNX1" into it. With that
  word the driver runs the staged test and StartImage's the kernel; without
  it the driver returns without touching the panel or the GOP, and BDS goes
  on to start the UEFI Shell exactly as v13.6 did. The reason for the
  switch: v13.6's shell renders normally on this panel, while every image
  that starts the kernel ends on an unreadable field of vertical stripes,
  and one image should be able to produce both screens without a rebuild.

  v13.23: two changes, both from the v13.22 photo (a plain shell, no
  orange, no blue).

  1. The EndOfDxe group GUID was a hand-typed literal whose last six bytes
     were wrong, so CreateEventEx registered on a group nothing signals and
     this driver was dispatched into silence at every boot since v13.18. It
     now uses gEfiEndOfDxeEventGroupGuid from MdePkg.

  2. The panel is the report, not the console. The platform signals EndOfDxe
     at the top of PlatformBootManagerBeforeConsole, before BDS connects the
     consoles, so gST->ConOut is still the dummy console and every Print
     below may go nowhere. Each step therefore paints the whole panel with a
     colour that survives whether or not a single character was rendered:

       black   callback entered, console and GOP reported
       blue    display works, five bars drawn
       purple  the sboot DTB at 0x82150000 has the FDT magic
       cyan    Tiano header parsed: KernelSize / ScratchSize are known
       pink    the unpack buffer and the scratch pool were allocated
       green   the kernel unpacked: MZ, "ARMd" and a sane image_size
       yellow  the FDT table is installed and LoadImage returned
       red     StartImage returned - the kernel did not keep the machine

     A stall names itself: the colour on the panel is the last step that
     succeeded, and the step after it is the one to look at.

  Copyright (c) 2024, Galaxy A54 5G (SM-A546B) port contributors.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDecompressLib.h>
#include <Library/UefiLib.h>
#include <Guid/EventGroup.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/LoadedImage.h>

// Payload RVAs are physical = 0x80040000 + RVA, because S-Boot loads the
// boot image at 0x80040000 and the FD sits 0x11000 into it.
//   compressed kernel  RVA 0x01090000 -> 0x810D0000  (0x1057968 bytes)
//   device tree        RVA 0x02110000 -> 0x82150000  (0x6C13C bytes)
//
// v13.8: the first v13.7 image put the kernel at 0x82240000, which forced
// SizeOfImage to 0x3400000 (52 MiB) - Odin aborted the write ("Complete
// (Write) operation failed") because the boot partition is smaller. The
// kernel now sits in the padding between the UEFI heap and the entry RVA
// 0x02100000 (0x82140000, where make-pe-wrap.py keeps the BootShim copy
// S-Boot jumps to), so the whole image is 0x2120000 (33 MiB), below the
// 40.9 MiB of the v13.6 image that did flash.
// The heap had to shrink to 0x480000 so it stops at 0x810D0000.
#define KERNEL_PACKED_BASE   ((UINT64)0x810D0000)
#define KERNEL_PACKED_SIZE   (0x01057968U)
#define DTB_BASE             ((UINT64)0x82150000)
#define DTB_SIZE             (0x0006C13CU)
#define SEC_LOG_BASE         ((UINT64)0x91200000)
#define SEC_LOG_SIZE         (0x00200000U)
// Only the last few lines are shown, one blank row apart: the two screens
// v13.8 and v13.10 produced could not be read from a photo, and 47 dense
// lines of Samsung's scrambled log is exactly what "white lines and blocks"
// looks like. Fourteen double-spaced lines photograph cleanly.
#define SEC_LOG_LINES        14
#define SEC_LOG_WIDTH        100
// v13.12 mode switch. A54xEspDxe publishes the 512-byte A54XESP! header at
// 0x80751000 (FD_BASE + 0x700000); its last field was Reserved and ignored,
// and tools/mkesp.py now writes "LNX1" into it for a Linux-autostart build.
// Any other value, including the zero every earlier build wrote, means the
// shell must own the panel: this driver then returns without a single Blt.
#define ESP_HEADER_BASE      ((UINT64)0x80751000)
#define ESP_MODE_OFFSET      (0x14U)
#define ESP_MODE_LINUX       (0x314E584CU)   // "LNX1" little-endian

#define ARM64_IMAGE_MAGIC    0x644D5241U              // "ARMd" at 0x38
#define FDT_MAGIC            0xD00DFEEDU

// v13.23: this used to be a hand-typed literal ending ...81 0b 5d 7a ba db, which
// is not the EndOfDxe group. CreateEventEx accepted it, nothing ever signalled
// that group, and the driver sat in the FV doing nothing at every boot: every
// handoff build so far reaches the shell because of this one line. The platform
// signals gEfiEndOfDxeEventGroupGuid (Platform/RenegadePkg PlatformBm.c:486),
// so use the symbol and let the library own the bytes.
STATIC EFI_GUID  mFdtTableGuid = {
  0xb1b621d5, 0xf19c, 0x41a5, { 0x83, 0x0b, 0xd9, 0x15, 0x2c, 0x69, 0xaa, 0xe0 }
};

/**
  Fill the panel with one colour, so the photo tells whether UEFI still
  owns the display. A missing GOP is not fatal - the report still prints.
**/
STATIC
EFI_STATUS
PaintScreen (
  IN UINT8  Red,
  IN UINT8  Green,
  IN UINT8  Blue
  )
{
  EFI_STATUS                     Status;
  EFI_GRAPHICS_OUTPUT_PROTOCOL   *Gop;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Fill;

  Gop = NULL;
  Status = gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop);
  if (EFI_ERROR (Status) || (Gop == NULL) || (Gop->Mode == NULL) || (Gop->Mode->Info == NULL)) {
    if (!EFI_ERROR (Status)) {
      Status = EFI_NOT_FOUND;
    }

    return Status;
  }

  Fill.Blue     = Blue;
  Fill.Green    = Green;
  Fill.Red      = Red;
  Fill.Reserved = 0;

  // The return value is the whole point: FrameBufferBltLib rejects a
  // DestinationX + Width that is one pixel too wide, and v13.8/v13.10 could
  // not tell a rejected fill from a frame the panel never scanned.
  return Gop->Blt (
                Gop,
                &Fill,
                EfiBltVideoFill,
                0,
                0,
                0,
                0,
                Gop->Mode->Info->HorizontalResolution,
                Gop->Mode->Info->VerticalResolution,
                0
                );
}

/**
  Read one pixel back out of the framebuffer through the GOP.

  This is the difference between "our fill never landed in memory" and "our
  fill landed but the panel is not scanning that memory": the printed value
  is what a VideoToBltBuffer read returns for the coordinate, not what we
  meant to write.
**/
STATIC
UINT32
SamplePixel (
  IN UINTN  X,
  IN UINTN  Y
  )
{
  EFI_STATUS                     Status;
  EFI_GRAPHICS_OUTPUT_PROTOCOL   *Gop;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Pixel;

  Gop = NULL;
  Status = gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop);
  if (EFI_ERROR (Status) || (Gop == NULL) || (Gop->Mode == NULL) || (Gop->Mode->Info == NULL)) {
    return 0xDEAD0001;
  }

  Pixel.Blue     = 0xAA;
  Pixel.Green    = 0xAA;
  Pixel.Red      = 0xAA;
  Pixel.Reserved = 0xAA;

  Status = Gop->Blt (
                  Gop,
                  &Pixel,
                  EfiBltVideoToBltBuffer,
                  X,
                  Y,
                  0,
                  0,
                  1,
                  1,
                  0
                  );
  if (EFI_ERROR (Status)) {
    return 0xDEAD0002;
  }

  return *(UINT32 *)(VOID *)&Pixel;
}

/**
  Print what the GOP says about the panel. If these numbers do not match
  1080x2340 with a 1080-pixel stride, the frame we paint is not the frame
  DECON scans.
**/
STATIC
VOID
PrintGopInfo (
  VOID
  )
{
  EFI_STATUS                    Status;
  EFI_GRAPHICS_OUTPUT_PROTOCOL  *Gop;

  Gop = NULL;
  Status = gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop);
  if (EFI_ERROR (Status) || (Gop == NULL) || (Gop->Mode == NULL) || (Gop->Mode->Info == NULL)) {
    Print (L"gop: none %r\r\n", Status);
    return;
  }

  // Every integer argument is read as UINTN by PrintLib, so the 32-bit
  // fields are widened on purpose: a UINT32 passed straight in leaves the
  // upper half of the register undefined on AArch64 and prints garbage.
  Print (
         L"gop: %dx%d stride %d fmt %d fb 0x%lx\r\n",
         (UINTN)Gop->Mode->Info->HorizontalResolution,
         (UINTN)Gop->Mode->Info->VerticalResolution,
         (UINTN)Gop->Mode->Info->PixelsPerScanLine,
         (UINTN)Gop->Mode->Info->PixelFormat,
         (UINT64)Gop->Mode->FrameBufferBase
         );
}

/**
  Five equal bars across the bottom: white, red, green, blue, black. Their
  order and positions are a direct test of the pixel format and the line
  stride, which a solid fill cannot show.
**/
STATIC
VOID
PaintBars (
  VOID
  )
{
  EFI_STATUS                     Status;
  EFI_GRAPHICS_OUTPUT_PROTOCOL   *Gop;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Bar[5];
  UINTN                          Index;
  UINTN                          Width;
  UINTN                          BarWidth;
  UINTN                          Height;

  Gop = NULL;
  Status = gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop);
  if (EFI_ERROR (Status) || (Gop == NULL) || (Gop->Mode == NULL) || (Gop->Mode->Info == NULL)) {
    return;
  }

  SetMem (Bar, sizeof (Bar), 0);
  Bar[0].Red = 0xFF; Bar[0].Green = 0xFF; Bar[0].Blue = 0xFF;   // white
  Bar[1].Red = 0xFF;                                            // red
  Bar[2].Green = 0xFF;                                          // green
  Bar[3].Blue = 0xFF;                                           // blue
                                                                // black = all 0

  Width    = Gop->Mode->Info->HorizontalResolution;
  Height   = Gop->Mode->Info->VerticalResolution;
  BarWidth = Width / 5;

  for (Index = 0; Index < 5; Index++) {
    Gop->Blt (
           Gop,
           &Bar[Index],
           EfiBltVideoFill,
           0,
           0,
           Index * BarWidth,
           Height - 140,
           BarWidth,
           120,
           0
           );
  }
}

/**
  Print whatever text the previous boot's kernel left in Samsung's log
  buffer.

  The stock kernel has no fbcon and no simple-framebuffer - it cannot put a
  single character on this panel - so a DRAM buffer that survives a warm
  reset is the only way its log can reach a human. The bootloader reads this
  same region after a panic and writes it to the last_kmsg partition, which
  is why 0x200000@0x91200000 is what S-Boot passes every boot.

  Nothing here is fatal: an empty region, or a region full of binary, just
  prints a short note and the staged display test proceeds.
**/
STATIC
VOID
DumpSecLog (
  VOID
  )
{
  UINT8   *Base;
  UINTN   Len;
  UINTN   Index;
  UINTN   Probe;
  UINTN   RunStart;
  UINTN   Column;
  UINTN   LineCount;
  UINTN   LineNo;
  UINTN   Slot;
  UINTN   Shown;
  CHAR16  Lines[SEC_LOG_LINES][SEC_LOG_WIDTH];
  UINT8   Char;

  Base = (UINT8 *)(UINTN)SEC_LOG_BASE;
  Len  = SEC_LOG_SIZE;

  // The probe line is printed before the first load from the region, so a
  // hang caused by an S2MPU fault at that address names itself.
  Print (L"seclog: probe 0x%lx size 0x%x\r\n", (UINT64)SEC_LOG_BASE, (UINTN)SEC_LOG_SIZE);
  gBS->Stall (300000);
  Print (
         L"seclog: head %x %x %x %x\r\n",
         (UINTN)Base[0],
         (UINTN)Base[1],
         (UINTN)Base[2],
         (UINTN)Base[3]
         );

  // Walk backwards and stop at the first hit: the newest text is the last
  // long printable run in the buffer, so the search starts where the answer
  // is instead of sweeping all 2 MiB.
  RunStart = 0;
  Index    = Len - 96;
  while (Index-- != 0) {
    for (Probe = 0; Probe < 96; Probe++) {
      Char = Base[Index + Probe];
      if (!(((Char >= 0x20) && (Char < 0x7F)) || (Char == '\n') || (Char == '\r') || (Char == '\t'))) {
        break;
      }
    }

    if (Probe == 96) {
      RunStart = Index;
      break;
    }
  }

  if (RunStart == 0) {
    Print (L"seclog: no printable text\r\n");
    return;
  }

  Print (L"seclog: newest text at 0x%lx\r\n", (UINT64)(SEC_LOG_BASE + RunStart));

  // Keep only the last SEC_LOG_LINES lines. What matters is the tail - the
  // last thing the kernel said before it stopped - and fourteen double
  // spaced lines can actually be read off a phone photo, unlike 47 dense
  // ones.
  ZeroMem (Lines, sizeof (Lines));
  LineCount = 0;
  Column    = 0;
  for (Index = RunStart; Index < Len; Index++) {
    Char = Base[Index];
    if ((Char == '\n') || (Char == '\r')) {
      if ((Char == '\n') && (Column != 0)) {
        Lines[LineCount % SEC_LOG_LINES][Column] = 0;
        LineCount++;
        Column = 0;
      }

      continue;
    }

    if ((Char < 0x20) || (Char >= 0x7F)) {
      Char = '.';
    }

    if (Column < (SEC_LOG_WIDTH - 1)) {
      Lines[LineCount % SEC_LOG_LINES][Column++] = (CHAR16)Char;
    }
  }

  if (Column != 0) {
    Lines[LineCount % SEC_LOG_LINES][Column] = 0;
    LineCount++;
  }

  Shown = MIN (LineCount, (UINTN)SEC_LOG_LINES);
  Print (L"seclog: %d lines, last %d:\r\n", LineCount, Shown);
  for (LineNo = 0; LineNo < Shown; LineNo++) {
    Slot = ((LineCount - Shown) + LineNo) % SEC_LOG_LINES;
    Print (L"%2d|%s\r\n\r\n", LineNo, Lines[Slot]);
  }

  Print (L"seclog: end\r\n");
}

/**
  Wait `Seconds` seconds without touching the display, so a photo can be
  taken of whatever is on the panel at that moment.
**/
STATIC
VOID
HoldFor (
  IN UINT32  Seconds
  )
{
  while (Seconds-- != 0) {
    gBS->Stall (1000000);
  }
}

STATIC
VOID
EFIAPI
A54xLinuxStart (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  EFI_STATUS                  Status;
  EFI_STATUS                  SubStatus;
  EFI_HANDLE                  KernelHandle;
  EFI_LOADED_IMAGE_PROTOCOL  *LoadedImage;
  VOID                        *Kernel;
  VOID                        *Scratch;
  UINT32                      KernelSize;
  UINT32                      ScratchSize;
  UINT32                      ImageSize;
  UINTN                       Pages;
  UINT32                      EspMode;
  // v13.23: CHAR8, not CHAR16. LoadOptions is a byte string to the arm64 stub
  // (it appends it to /chosen/bootargs verbatim), so a UCS-2 literal would
  // reach the kernel as "c\0o\0n\0..." and parse as garbage.
  CHAR8                       CmdLine[] =
    "console=ram loglevel=7 ignore_loglevel nokaslr arm64.nomte "
    "clocksource=arch_sys_counter consoleblank=0 exynos-drm.no_display=0 "
    "lcdtype=8388613 mcd-panel.boot_panel_id=8388613 mcd-panel.board_rev=8 "
    // Without these S-Boot's own log-buffer hint never reaches the kernel, so
    // the next boot would have nothing of ours to read back.
    "sec_debug_next=0x200000@0x91200000 sec_debug.level=0 sec_debug.bin=C";

  KernelHandle = NULL;
  Kernel       = NULL;
  Scratch      = NULL;

  gBS->CloseEvent (Event);

  // v13.23 (branch linux-payload): the handoff. v13.19 and v13.20 cleared the
  // payload and this module as suspects, v13.21 cleared the minimal carve, so
  // the boot is finally allowed to run past the point the panel could never
  // describe:
  //
  //   0x810D0000  stock Image, Tiano-compressed   (0x1057968 B, Reserved row)
  //   0x82150000  sboot device tree               (0x0006C13C B, Reserved row)
  //   heap B      decompressed Image (38316544 B) and LoadImage's own
  //               40894464-byte copy of it
  //
  // The A54XESP! mode word decides. LNX1 = this routine owns the panel from
  // here on; anything else and the shell keeps it, exactly as in every build
  // up to v13.21.
  //
  // Colour legend, because the photo is the only telemetry there is:
  //   black/blue  reached EndOfDxe in linux mode, nothing unpacked yet
  //   YELLOW      decompressed, FDT table installed, LoadImage succeeded,
  //               StartImage about to be called
  //   RED         StartImage RETURNED - the kernel did not take the machine,
  //               and the text on the red field says why
  //   anything else (black, a kernel frame)  the kernel is running
  // v13.12: the mode word decides who owns the panel. Reading it is a plain
  // load from the image's own zero padding - no storage, no protocol, and
  // nothing to undo if the header is missing.
  EspMode = *(volatile UINT32 *)(UINTN)(ESP_HEADER_BASE + ESP_MODE_OFFSET);
  if (EspMode != ESP_MODE_LINUX) {
    Print (
           L"A54xLinuxDxe v13.23: shell mode (mode word 0x%x) - panel left to BDS\r\n",
           (UINTN)EspMode
           );

    // v13.23 insurance: the mode-word gate has never been exercised on this
    // device, so leave a mark on this path too. Six seconds of dark orange and
    // the word that was read means the module IS dispatched and the word is not
    // LNX1; a boot that goes straight from the logo to the shell means the
    // module never ran at all. Without this the two failures look identical.
    PaintScreen (0xC0, 0x50, 0x00);
    if (gST->ConOut != NULL) {
      gST->ConOut->SetCursorPosition (gST->ConOut, 0, 0);
    }

    Print (
           L"A54xLinuxDxe v13.23: ORANGE - shell mode, word 0x%x\r\n",
           (UINTN)EspMode
           );
    HoldFor (6);
    return;
  }

  Print (L"A54xLinuxDxe v13.23: linux mode - staged test, then StartImage\r\n");

  // v13.11 phase 1: black through the same full-screen Blt every later
  // colour uses, then its status. If the panel stays white while this print
  // says success, the frame we fill is not the frame DECON scans; if it says
  // a failure code, the fill never happened at all. Either answer is worth a
  // flash, which "white lines and blocks" alone was not.
  Status = PaintScreen (0x00, 0x00, 0x00);
  if (gST->ConOut != NULL) {
    gST->ConOut->SetCursorPosition (gST->ConOut, 0, 0);
  }

  Print (L"A54xLinuxDxe v13.23 - fill(N) %r\r\n", Status);
  PrintGopInfo ();
  Print (
         L"readback(N) %08x %08x %08x\r\n",
         (UINTN)SamplePixel (10, 10),
         (UINTN)SamplePixel (540, 1170),
         (UINTN)SamplePixel (1070, 2330)
         );

  // v13.10: the previous boot's kernel log, last lines only.
  DumpSecLog ();
  Print (L"seclog: hold 4 s, then the staged test\r\n");
  HoldFor (4);

  // v13.9: staged display test. The blue field and the step report stay on
  // the panel while the kernel is unpacked and loaded, so one photo of the
  // blue screen carries the status of every step. The colour then changes
  // on a fixed schedule; whatever replaces YELLOW was written by something
  // other than UEFI.
  Status = PaintScreen (0x10, 0x10, 0x90);
  if (gST->ConOut != NULL) {
    gST->ConOut->SetCursorPosition (gST->ConOut, 0, 0);
  }

  Print (L"A54xLinuxDxe v13.23 - fill(B) %r\r\n", Status);
  PrintGopInfo ();
  Print (
         L"readback(B) %08x %08x %08x\r\n",
         (UINTN)SamplePixel (10, 10),
         (UINTN)SamplePixel (540, 1170),
         (UINTN)SamplePixel (1070, 2330)
         );
  PaintBars ();
  Print (L"linux: blue field + bars drawn\r\n");

  if (*(UINT32 *)(UINTN)DTB_BASE != FDT_MAGIC) {
    Print (L"linux: no dtb magic at 0x%lx\r\n", (UINT64)DTB_BASE);
    return;
  }

  // The colour ladder from the header comment: each fill is the status the
  // photo carries, because the console at EndOfDxe is the dummy one.
  PaintScreen (0x70, 0x00, 0xB0);   // purple: DTB magic ok

  KernelSize  = 0;
  ScratchSize = 0;
  Status      = UefiDecompressGetInfo (
                  (VOID *)(UINTN)KERNEL_PACKED_BASE,
                  KERNEL_PACKED_SIZE,
                  &KernelSize,
                  &ScratchSize
                  );
  Print (
         L"linux: packed 0x%x -> 0x%x (scratch 0x%x) %r\r\n",
         (UINTN)KERNEL_PACKED_SIZE,
         (UINTN)KernelSize,
         (UINTN)ScratchSize,
         Status
         );
  if (EFI_ERROR (Status) || (KernelSize == 0)) {
    return;
  }

  PaintScreen (0x00, 0xA0, 0xC0);   // cyan: KernelSize and ScratchSize known

  // v13.23: AllocatePages instead of the fixed 0x8C000000 that the 17-row
  // carve used to reserve. This buffer only has to hold the Image until
  // LoadImage has copied it into its own 0x2700000-byte allocation, so 4 KiB
  // alignment is enough: the arm64 stub relocates itself when it is not 2 MiB
  // aligned (flags bit 3, relocatable, is set in this kernel).
  Pages  = EFI_SIZE_TO_PAGES ((UINTN)KernelSize);
  Kernel = NULL;
  Status = gBS->AllocatePages (
                  AllocateAnyPages,
                  EfiLoaderData,
                  Pages,
                  (EFI_PHYSICAL_ADDRESS *)(VOID *)&Kernel
                  );
  Print (
         L"linux: unpack -> 0x%lx, %u pages %r\r\n",
         (UINT64)(UINTN)Kernel,
         (UINTN)Pages,
         Status
         );
  if (EFI_ERROR (Status) || (Kernel == NULL)) {
    Print (L"linux: no room for the image\r\n");
    return;
  }
  if (ScratchSize != 0) {
    Scratch = AllocatePool (ScratchSize);
    if (Scratch == NULL) {
      Print (L"linux: no room for scratch\r\n");
      return;
    }
  }

  PaintScreen (0xC0, 0x00, 0x80);   // pink: unpack buffer and scratch allocated

  // 3 arguments: source, destination, scratch. There is no size argument at
  // all - Tiano's header carries the uncompressed size, GetInfo() already
  // handed it to us, and the destination below is at least that big.
  Status = UefiDecompress (
             (VOID *)(UINTN)KERNEL_PACKED_BASE,
             Kernel,
             Scratch
             );
  Print (L"linux: unpacked %r\r\n", Status);

  if (*(UINT16 *)Kernel != 0x5A4D) {
    Print (L"linux: no MZ in unpacked image\r\n");
    return;
  }

  if (*(UINT32 *)((UINTN)Kernel + 0x38) != ARM64_IMAGE_MAGIC) {
    Print (L"linux: no arm64 magic in unpacked image\r\n");
    return;
  }

  // 0x2700000 for this kernel. Anything else means the stream unpacked short
  // (Tiano has no size check of its own), so say so instead of guessing.
  ImageSize = *(UINT32 *)((UINTN)Kernel + 0x10);
  Print (L"linux: arm64 image_size 0x%x\r\n", (UINTN)ImageSize);
  if (ImageSize != 0x2700000) {
    Print (L"linux: image_size 0x%x, expected 0x2700000\r\n", (UINTN)ImageSize);
  }

  PaintScreen (0x00, 0xC0, 0x00);   // green: unpacked kernel looks like an arm64 Image

  Status = gBS->InstallConfigurationTable (&mFdtTableGuid, (VOID *)(UINTN)DTB_BASE);
  Print (L"linux: fdt table %r\r\n", Status);

  Status = gBS->LoadImage (
                  FALSE,
                  gImageHandle,
                  NULL,
                  Kernel,
                  KernelSize,
                  &KernelHandle
                  );
  Print (L"linux: LoadImage %r\r\n", Status);
  if (EFI_ERROR (Status)) {
    return;
  }

  SubStatus = gBS->HandleProtocol (
                    KernelHandle,
                    &gEfiLoadedImageProtocolGuid,
                    (VOID **)&LoadedImage
                    );
  if (!EFI_ERROR (SubStatus)) {
    LoadedImage->LoadOptionsSize = (UINT32)sizeof (CmdLine);
    LoadedImage->LoadOptions     = CmdLine;
  }

  Print (L"linux: YELLOW, then StartImage\r\n");
  Status = PaintScreen (0xE0, 0xD0, 0x00);
  if (gST->ConOut != NULL) {
    gST->ConOut->SetCursorPosition (gST->ConOut, 0, 0);
  }

  Print (L"linux: YELLOW - fill(Y) %r, StartImage now\r\n", Status);
  Status = gBS->StartImage (KernelHandle, NULL, NULL);

  // Getting here means the kernel did NOT take the machine: the arm64 stub
  // returned instead of leaving through ExitBootServices. Red plus that status
  // is the answer; a panel that is not red means the kernel is running.
  PaintScreen (0xE0, 0x10, 0x10);
  if (gST->ConOut != NULL) {
    gST->ConOut->SetCursorPosition (gST->ConOut, 0, 0);
  }

  Print (L"linux: RED - StartImage returned %r\r\n", Status);
}

/**
  Entry point: arm the EndOfDxe notification. Nothing is done at dispatch
  time - the console and the GOP do not exist yet.
**/
EFI_STATUS
EFIAPI
A54xLinuxDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  EFI_EVENT   Event;

  Event = NULL;
  Status = gBS->CreateEventEx (
                  EVT_NOTIFY_SIGNAL,
                  TPL_CALLBACK,
                  A54xLinuxStart,
                  NULL,
                  &gEfiEndOfDxeEventGroupGuid,
                  &Event
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "A54xLinuxDxe: CreateEventEx - %r\n", Status));
  }

  return EFI_SUCCESS;
}