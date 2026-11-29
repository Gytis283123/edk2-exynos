A54x embedded ESP
=================

This FAT16 volume is stored inside the UEFI boot image itself: the payload
S-Boot loads is 0x2700000 bytes, but only the first 0x721000 are used
(64 KiB header block, BootShim stub, 7 MiB firmware volume). The rest was
zero padding. A54xEspDxe now publishes the padding region as a BlockIo
device, so DiskIoDxe -> PartitionDxe -> EnhancedFatDxe mount it and the
UEFI Shell shows it as a normal drive (FS2: in the v13.5 build).

Region: RVA 0x721000 in the boot image = physical 0x80761000 in DRAM,
because S-Boot loads the image at 0x80040000. PlatformMemoryMapLib marks
that span EfiReservedMemoryType so the DXE allocator cannot hand it out.

Limit for now: 0x49F000 bytes, ending where the PrePi stack begins at
0x80C00000. Growing it means moving the stack and the DXE heap above the
loaded image, which is the next step (26.7 MiB available there).

Files here are packed by tools/mkesp.py; 8.3 names only.
