/** @file
  A54xEspDxe - publish the FAT volume embedded in the boot image as a
  BlockIo disk, so DiskIoDxe -> PartitionDxe -> FatDxe can mount it.

  The payload S-Boot loads is 0x2700000 bytes but only the first 0x711000
  are used (64 KiB header block, BootShim, 7 MiB FD). tools/make-pe-wrap.py
  writes a 512-byte A54XESP! header plus a complete MBR/FAT16 volume into the
  zero padding at RVA 0x711000.

  v13.26: the image runs at 0x80158000. That is measured, not inferred: the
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

// Where the ESP header starts in DRAM: FD_BASE 0x80169000 + 0x700000, i.e.
// the first byte after the FD. FD_BASE is PAYLOAD_BASE 0x80158000 + 0x11000;
// see A54xLinuxDxe.c for how that base was measured (v13.25 readout).
#define ESP_BASE        ((UINT64)0x80869000)
#define ESP_MAX_SIZE    ((UINT64)0x43F000)   // up to the PrePi stack
#define ESP_SIGNATURE   "A54XESP!"
#define ESP_VERSION     1
#define ESP_BLOCK_SIZE  512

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
  Entry point: look for the ESP header, describe the volume and install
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
  UINT32           Sectors;

  Header = (A54X_ESP_HEADER *)(UINTN)ESP_BASE;

  if (CompareMem (Header->Signature, ESP_SIGNATURE, 8) != 0) {
    DEBUG ((EFI_D_WARN, "A54xEspDxe: no A54XESP! header at 0x%lx\n", (UINT64)ESP_BASE));
    if ((gST != NULL) && (gST->ConOut != NULL)) {
      Print (L"A54xEspDxe: no embedded ESP at 0x%lx\n", (UINT64)ESP_BASE);
    }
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

  mDiskBase = (UINT8 *)(UINTN)(ESP_BASE + 0x200);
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
          (UINT64)ESP_BASE, Sectors, (UINT32)(Header->ImageSize / 1024)));
  if ((gST != NULL) && (gST->ConOut != NULL)) {
    Print (L"A54xEspDxe: embedded ESP, %u KiB at 0x%lx\n",
           (UINT32)(Header->ImageSize / 1024), (UINT64)ESP_BASE);
  }

  return EFI_SUCCESS;
}
