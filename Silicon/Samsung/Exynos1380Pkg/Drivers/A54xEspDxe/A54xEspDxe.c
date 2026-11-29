/** @file
  A54xEspDxe - publish the FAT volume embedded in the boot image as a
  BlockIo disk, so DiskIoDxe -> PartitionDxe -> FatDxe can mount it.

  The payload S-Boot loads is 0x2700000 bytes but only the first 0x711000
  are used (64 KiB header block, BootShim, 7 MiB FD). tools/make-pe-wrap.py
  writes a 512-byte A54XESP! header plus a complete MBR/FAT16 volume into the
  zero padding at RVA 0x711000.

  v13.27: the image runs at 0x80158000. That is measured, not inferred: the
  v13.25 readout photographed the signature at 0x80869000 and BootShim's own
  FD word at 0x80000008 as 0x80169000, and (0x80869000 - 0x700000) is
  exactly the FD that word points at. So the header lands at 0x80869000 and
  reaches 0x80CA8000, where the PrePi stack slot begins: 0x43F000 bytes,
  which is the size the volume is built with. PlatformMemoryMapLib reserves
  exactly that span as EfiReservedMemoryType so the DXE allocator can never
  hand it out. Up to v13.25 this driver read 0xA8000 LOWER than that (and
  before v13.24 0x70000 lower still), so it never found its own header and
  never published the volume.

  The three Print() calls are guarded: PrePi enters DXE with ConOut still
  NULL, and the DEBUG build's Print() ASSERTs in that case. A driver that
  installs a BlockIo handle must never be the reason the boot stops.

  No FAT driver is added here: FatPkg/EnhancedFatDxe and PartitionDxe are
  already part of the platform, they only lacked a BlockIo producer.

  Copyright (c) 2024, Galaxy A54 5G (SM-A546B) port contributors.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/BlockIo.h>
#include <Protocol/DevicePath.h>

// v13.27: the image does NOT sit at a fixed address. Two boots of an image of
// identical size landed 0x60000 apart - the v13.25 readout measured 0x80158000
// and the v13.26 readout 0x801B8000, both times with the signature at
// base + 0x711000 and the FD word at base + 0x11000 - so a constant here can
// only ever be right for one of them. Find the volume by its own signature.
#define ESP_SCAN_BASE   ((UINT64)0x80000000)   // first byte of HLOS DRAM
#define ESP_SCAN_END    ((UINT64)0x90000000)   // HLOS 1 starts here
#define ESP_MAX_SIZE    ((UINT64)0x43F000)     // what this build packs
#define ESP_SIGNATURE   "A54XESP!"
#define ESP_VERSION     1
#define ESP_BLOCK_SIZE  512
#define ESP_MODE_OFFSET 0x14
#define ESP_MODE_LINUX  ((UINT32)0x314E584C)   // "LXN1" as it sits in the image
#define ESP_FIXED_BASE  ((UINT64)0x80869000)   // the row the memory map pins

typedef struct {
  CHAR8   Signature[8];
  UINT32  Version;
  UINT32  ImageSize;
  UINT32  BlockSize;
  UINT32  Reserved;
} A54X_ESP_HEADER;

typedef struct {
  VENDOR_DEVICE_PATH        Vendor;
  EFI_DEVICE_PATH_PROTOCOL  End;
} A54X_ESP_DEVICE_PATH;

STATIC EFI_GUID mEspDeviceGuid = {
  0x5a54a1d1, 0x6c4e, 0x4b7e, { 0x9f, 0x1a, 0x2d, 0x3c, 0x4b, 0x5a, 0x69, 0x78 }
};

STATIC EFI_BLOCK_IO_MEDIA          mMedia;
STATIC EFI_BLOCK_IO_PROTOCOL       mBlockIo;
STATIC UINT8                       *mDiskBase;
STATIC A54X_ESP_DEVICE_PATH        mDevicePath;

STATIC
EFI_STATUS
EFIAPI
A54xEspReadBlocks (
  IN EFI_BLOCK_IO_PROTOCOL  *This,
  IN UINT32                 MediaId,
  IN EFI_LBA                Lba,
  IN UINTN                  BufferSize,
  OUT VOID                  *Buffer
  )
{
  UINT64 Offset;
  UINT64 Length;

  if (BufferSize == 0) {
    return EFI_SUCCESS;
  }
  if ((Buffer == NULL) || ((BufferSize % ESP_BLOCK_SIZE) != 0)) {
    return EFI_INVALID_PARAMETER;
  }
  if (MediaId != mMedia.MediaId) {
    return EFI_MEDIA_CHANGED;
  }
  if (Lba > mMedia.LastBlock) {
    return EFI_INVALID_PARAMETER;
  }
  Offset = MultU64x32 ((UINT64)Lba, ESP_BLOCK_SIZE);
  Length = (UINT64)BufferSize;
  if ((Offset + Length) > (MultU64x32 ((UINT64)mMedia.LastBlock + 1, ESP_BLOCK_SIZE))) {
    return EFI_INVALID_PARAMETER;
  }
  CopyMem (Buffer, mDiskBase + (UINTN)Offset, BufferSize);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
A54xEspWriteBlocks (
  IN EFI_BLOCK_IO_PROTOCOL  *This,
  IN UINT32                 MediaId,
  IN EFI_LBA                Lba,
  IN UINTN                  BufferSize,
  IN VOID                   *Buffer
  )
{
  UINT64 Offset;
  UINT64 Length;

  if (mMedia.ReadOnly) {
    return EFI_WRITE_PROTECTED;
  }
  if (BufferSize == 0) {
    return EFI_SUCCESS;
  }
  if ((Buffer == NULL) || ((BufferSize % ESP_BLOCK_SIZE) != 0)) {
    return EFI_INVALID_PARAMETER;
  }
  if (MediaId != mMedia.MediaId) {
    return EFI_MEDIA_CHANGED;
  }
  if (Lba > mMedia.LastBlock) {
    return EFI_INVALID_PARAMETER;
  }
  Offset = MultU64x32 ((UINT64)Lba, ESP_BLOCK_SIZE);
  Length = (UINT64)BufferSize;
  if ((Offset + Length) > (MultU64x32 ((UINT64)mMedia.LastBlock + 1, ESP_BLOCK_SIZE))) {
    return EFI_INVALID_PARAMETER;
  }
  CopyMem (mDiskBase + (UINTN)Offset, Buffer, BufferSize);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
A54xEspReset (
  IN EFI_BLOCK_IO_PROTOCOL  *This,
  IN BOOLEAN                ExtendedVerification
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
A54xEspFlushBlocks (
  IN EFI_BLOCK_IO_PROTOCOL  *This
  )
{
  return EFI_SUCCESS;
}

/**
  Find the "A54XESP!" header in DRAM.

  One page walk of HLOS DRAM, an 8-byte compare per page: 64K iterations. The
  pages are identity-mapped by the time this driver is dispatched - the Linux
  driver runs the same walk at EndOfDxe - and a signature that appears at two
  addresses would mean the image is loaded twice, so the first hit wins.

  @retval 0  no header found.
  @return    address of the header, i.e. the base of the volume.
**/
STATIC
UINT64
A54xFindEspBase (
  VOID
  )
{
  UINT64  Address;

  for (Address = ESP_SCAN_BASE; Address < ESP_SCAN_END; Address += 0x1000) {
    if (CompareMem ((VOID *)(UINTN)Address, ESP_SIGNATURE, 8) == 0) {
      return Address;
    }
  }

  return 0;
}

/**
  Entry point: find the ESP header, describe the volume and install
  BlockIo + DevicePath. A missing header is not an error - a build made
  without a payload simply exposes no extra file system.
**/
EFI_STATUS
EFIAPI
A54xEspDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  A54X_ESP_HEADER  *Header;
  EFI_HANDLE       Handle;
  EFI_STATUS       Status;
  UINT32           Mode;
  UINT32           Sectors;
  UINT64           EspBase;

  EspBase = A54xFindEspBase ();

  if (EspBase == 0) {
    DEBUG ((
      EFI_D_WARN,
      "A54xEspDxe: no A54XESP! signature in 0x%lx..0x%lx\n",
      (UINT64)ESP_SCAN_BASE,
      (UINT64)ESP_SCAN_END
      ));
    if ((gST != NULL) && (gST->ConOut != NULL)) {
      Print (L"A54xEspDxe: no embedded ESP found\n");
    }
    return EFI_SUCCESS;
  }

  Header = (A54X_ESP_HEADER *)(UINTN)EspBase;

  if (CompareMem (Header->Signature, ESP_SIGNATURE, 8) != 0) {
    return EFI_SUCCESS;
  }

  if ((Header->Version != ESP_VERSION) ||
      (Header->ImageSize == 0) ||
      ((Header->ImageSize % ESP_BLOCK_SIZE) != 0) ||
      ((UINT64)Header->ImageSize + 0x200 > ESP_MAX_SIZE))
  {
    DEBUG ((EFI_D_ERROR, "A54xEspDxe: bad header ver %u size 0x%x\n",
            Header->Version, Header->ImageSize));
    if ((gST != NULL) && (gST->ConOut != NULL)) {
      Print (L"A54xEspDxe: bad ESP header (ver %u size 0x%x)\n",
             Header->Version, Header->ImageSize);
    }
    return EFI_SUCCESS;
  }

  //
  // v13.28: the load base moves (v13.25 measured 0x80158000, v13.26 measured
  // 0x801B8000), so the volume is not always inside the Reserved row the
  // memory map pins for it. Two consequences, one per mode:
  //
  //   linux - nobody mounts this volume. The kernel and the DTB are read from
  //           the payload at fixed RVAs and the ESP is never opened, so
  //           publishing a BlockIo buys nothing while letting DiskIo,
  //           PartitionDxe and Fat bind to a window that, at a moved base,
  //           covers the live UEFI stack. Publish nothing.
  //   shell - the volume is the whole point, so copy it into its own row
  //           first and publish that instead of a window that straddles the
  //           stack. dst < src, so the forward copy is safe even where the
  //           two overlap.
  //
  Mode = *(volatile UINT32 *)(UINTN)(EspBase + ESP_MODE_OFFSET);
  if (Mode == ESP_MODE_LINUX) {
    DEBUG ((EFI_D_INFO, "A54xEspDxe: linux mode - no block device published\n"));
    return EFI_SUCCESS;
  }

  if (EspBase != ESP_FIXED_BASE) {
    DEBUG ((EFI_D_INFO, "A54xEspDxe: volume 0x%lx -> 0x%lx\n",
            (UINT64)EspBase, (UINT64)ESP_FIXED_BASE));
    CopyMem (
      (VOID *)(UINTN)ESP_FIXED_BASE,
      (VOID *)(UINTN)EspBase,
      (UINTN)(0x200 + Header->ImageSize)
      );
    EspBase = ESP_FIXED_BASE;
  }

  mDiskBase = (UINT8 *)(UINTN)(EspBase + 0x200);
  Sectors   = Header->ImageSize / ESP_BLOCK_SIZE;

  ZeroMem (&mMedia, sizeof (mMedia));
  mMedia.MediaId          = 1;
  mMedia.RemovableMedia   = FALSE;
  mMedia.MediaPresent     = TRUE;
  mMedia.LogicalPartition = FALSE;
  mMedia.ReadOnly         = FALSE;
  mMedia.BlockSize        = ESP_BLOCK_SIZE;
  mMedia.IoAlign          = 0;
  mMedia.LastBlock        = (EFI_LBA)(Sectors - 1);
  mMedia.LowestAlignedLba = 0;
  mMedia.LogicalBlocksPerPhysicalBlock        = 1;
  mMedia.OptimalTransferLengthGranularity     = 1;

  mBlockIo.Revision    = EFI_BLOCK_IO_PROTOCOL_REVISION2;
  mBlockIo.Media       = &mMedia;
  mBlockIo.Reset       = A54xEspReset;
  mBlockIo.ReadBlocks  = A54xEspReadBlocks;
  mBlockIo.WriteBlocks = A54xEspWriteBlocks;
  mBlockIo.FlushBlocks = A54xEspFlushBlocks;

  ZeroMem (&mDevicePath, sizeof (mDevicePath));
  mDevicePath.Vendor.Header.Type    = MEDIA_DEVICE_PATH;
  mDevicePath.Vendor.Header.SubType = MEDIA_VENDOR_DP;
  mDevicePath.Vendor.Header.Length[0] = (UINT8)sizeof (VENDOR_DEVICE_PATH);
  mDevicePath.Vendor.Header.Length[1] = 0;
  CopyMem (&mDevicePath.Vendor.Guid, &mEspDeviceGuid, sizeof (EFI_GUID));
  mDevicePath.End.Type    = END_DEVICE_PATH_TYPE;
  mDevicePath.End.SubType = END_ENTIRE_DEVICE_PATH_SUBTYPE;
  mDevicePath.End.Length[0] = (UINT8)sizeof (EFI_DEVICE_PATH_PROTOCOL);
  mDevicePath.End.Length[1] = 0;

  Handle = NULL;
  Status = gBS->InstallMultipleProtocolInterfaces (
                  &Handle,
                  &gEfiDevicePathProtocolGuid, &mDevicePath,
                  &gEfiBlockIoProtocolGuid,    &mBlockIo,
                  NULL
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR, "A54xEspDxe: install failed - %r\n", Status));
    return Status;
  }

  DEBUG ((EFI_D_INFO, "A54xEspDxe: ESP at 0x%lx, %u sectors (%u KiB)\n",
          (UINT64)EspBase, Sectors, (UINT32)(Header->ImageSize / 1024)));
  if ((gST != NULL) && (gST->ConOut != NULL)) {
    Print (L"A54xEspDxe: embedded ESP, %u KiB at 0x%lx\n",
           (UINT32)(Header->ImageSize / 1024), (UINT64)EspBase);
  }

  return EFI_SUCCESS;
}
