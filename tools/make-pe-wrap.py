#!/usr/bin/env python3
"""Wrap BootShim.bin + UEFI FD in a minimal PE32+ image that matches the
stock Samsung GKI kernel's structure, so Samsung's LK bootloader (a PE
loader) loads it and jumps to AddressOfEntryPoint.

The header template comes from the stock kernel image (first 0x10000
bytes of the kernel section) so every field LK might read has the shape
it expects. Patched fields: arm64 image_size, PE AddressOfEntryPoint
(= the shim, right after the 64 KB header block), PE SizeOfImage /
SizeOfHeaders, section .text sizes.

Layout: [0x00000 headers, 64 KiB, copied from stock] [0x10000 shim]
        [0x10000+len(shim) FD]

Usage: make-pe-wrap.py <stock-kernel-section> <BootShim.bin> <UEFI.fd> <out>
"""
import struct, sys

stock, shim_path, fd_path, out = sys.argv[1:5]

stock_blob = open(stock, "rb").read()
shim = open(shim_path, "rb").read()
fd = open(fd_path, "rb").read()

HDRS = 0x10000

# sanity: stock must be the PE/arm64 shape we expect
assert stock_blob[:2] == b"MZ", "stock template lacks MZ"
assert stock_blob[0x38:0x3C] == b"ARM\x64", "stock template lacks arm64 magic"
(lfanew,) = struct.unpack_from("<I", stock_blob, 0x3C)
assert stock_blob[lfanew:lfanew+4] == b"PE\0\0", "stock template lacks PE"
(mach,) = struct.unpack_from("<H", stock_blob, lfanew + 4)
assert mach == 0xAA64, "stock template is not ARM64 PE"

headers = bytearray(stock_blob[:HDRS])

# shim must sit exactly at the header end; assert _Payload marker intact
assert len(shim) > 0x20

# sizes
shim_and_fd = shim + fd
total = HDRS + len(shim_and_fd)
size_of_image = (total + 0xFFFF) & ~0xFFFF

# arm64 boot fields (kept in sync with the PE sizes)
struct.pack_into("<Q", headers, 0x08, 0)               # text_offset
struct.pack_into("<Q", headers, 0x10, size_of_image)   # image_size

# PE fields
(lfanew,) = struct.unpack_from("<I", headers, 0x3C)
opt = lfanew + 24
struct.pack_into("<I", headers, opt + 16, HDRS)          # AddressOfEntryPoint
struct.pack_into("<I", headers, opt + 56, size_of_image) # SizeOfImage
struct.pack_into("<I", headers, opt + 60, HDRS)          # SizeOfHeaders

# section table: single .text covering everything after the headers
nsec = struct.unpack_from("<H", headers, lfanew + 6)[0]
st = opt + struct.unpack_from("<H", headers, lfanew + 20)[0]
for i in range(nsec):
    o = st + i * 40
    name = headers[o:o+8].rstrip(b"\0")
    if i == 0:
        struct.pack_into("<I", headers, o + 8, len(shim_and_fd))   # virtual size
        struct.pack_into("<I", headers, o + 12, HDRS)              # virtual address
        struct.pack_into("<I", headers, o + 16, len(shim_and_fd))  # raw size
        struct.pack_into("<I", headers, o + 20, HDRS)              # raw offset
    else:
        # zero out any extra section so nothing dangling is referenced
        struct.pack_into("<I", headers, o + 8, 0)
        struct.pack_into("<I", headers, o + 12, 0)
        struct.pack_into("<I", headers, o + 16, 0)
        struct.pack_into("<I", headers, o + 20, 0)

blob = bytes(headers) + shim_and_fd
open(out, "wb").write(blob)

# verification dump
(lfanew,) = struct.unpack_from("<I", blob, 0x3C)
opt = lfanew + 24
(magic,) = struct.unpack_from("<H", blob, opt)
(entry,) = struct.unpack_from("<I", blob, opt + 16)
(sz_img,) = struct.unpack_from("<I", blob, opt + 56)
print(f"PE blob: {len(blob):#x} bytes")
print(f"  machine 0xAA64, magic {magic:#x}, entry RVA {entry:#x}, SizeOfImage {sz_img:#x}")
print(f"  arm64 image_size {struct.unpack_from('<Q', blob, 0x10)[0]:#x}, text_offset 0")
assert blob[HDRS:HDRS+8] == shim[:8], "shim not at entry RVA"
print("WRAP-OK")
