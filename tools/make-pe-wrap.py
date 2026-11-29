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
        [pad to 4 KiB] [FD]

The FD start is padded to a 4 KiB boundary so that, with S-Boot loading
the image at its fixed address 0x800B0000, the FD lands at a page-aligned
address (v7.6: FD_BASE = load + fd_rva). The shim verifies the FD is
already at UEFI_BASE (FV magic) and jumps in place - there is no copy.

Usage: make-pe-wrap.py <stock-kernel-section> <BootShim.bin> <UEFI.fd> <out>
"""
import struct, sys

stock, shim_path, fd_path, out = sys.argv[1:5]

# v8.1 shape test: optional 5th/6th args place the shim at a DEEP entry RVA
# and pad the image to the stock kernel's SizeOfImage. S-Boot's PE-loader
# path kills non-stock-shaped blobs at the jump (every PE-wrapped build
# since v7.0 dies in seconds; stock/Magisk blobs boot). Default behavior
# (no extra args) is unchanged.
ENTRY_RVA = int(sys.argv[5], 0) if len(sys.argv) > 5 else 0x10000
PAD_TO = int(sys.argv[6], 0) if len(sys.argv) > 6 else 0

# v13.5: --esp <file> <rva> drops the embedded FAT volume into the zero
# padding of the stock-shaped image, where A54xEspDxe finds it at runtime.
ESP_FILE = None
ESP_RVA = 0
if "--esp" in sys.argv:
    _i = sys.argv.index("--esp")
    ESP_FILE = sys.argv[_i + 1]
    ESP_RVA = int(sys.argv[_i + 2], 0)

# v13.7: --file <path> <rva> (repeatable) embeds arbitrary blobs into the
# same zero padding: the stock Linux Image and its device tree, so
# A54xLinuxDxe can hand them to the kernel's own EFI stub without needing
# any storage driver to come up first.
FILES = []
if "--file" in sys.argv:
    _i = 0
    while True:
        try:
            _i = sys.argv.index("--file", _i + 1)
        except ValueError:
            break
        FILES.append((sys.argv[_i + 1], int(sys.argv[_i + 2], 0)))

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

# sizes - FD starts on the next 4 KiB boundary after the shim
fd_rva = (HDRS + len(shim) + 0xFFF) & ~0xFFF
shim_and_fd = shim + b"\x00" * (fd_rva - HDRS - len(shim)) + fd
total = HDRS + len(shim_and_fd)
size_of_image = (total + 0xFFFF) & ~0xFFFF
if PAD_TO:
    # stock-shape mode (v8.2): the stub+FD keep their normal slots
    # (stub @0x10000, FD @0x11000 = its linked base), the SAME stub is
    # copied to the DEEP entry RVA, and the image is padded to PAD_TO.
    assert ENTRY_RVA >= HDRS
    body = bytearray(PAD_TO - HDRS)
    body[0:len(shim_and_fd)] = shim_and_fd
    body[ENTRY_RVA - HDRS:ENTRY_RVA - HDRS + len(shim)] = shim
    shim_and_fd = bytes(body)
    total = HDRS + len(shim_and_fd)
    size_of_image = PAD_TO

if ESP_FILE:
    assert PAD_TO, "--esp needs the stock-shaped (padded) mode"
    assert ESP_RVA >= HDRS, "--esp rva must be past the header block"
    esp = open(ESP_FILE, "rb").read()
    off = ESP_RVA - HDRS
    assert off + len(esp) <= len(shim_and_fd), "ESP does not fit in the image"
    body = bytearray(shim_and_fd)
    assert body[off:off + len(esp)] == b"\x00" * len(esp), \
        "ESP target region is not empty padding"
    body[off:off + len(esp)] = esp
    shim_and_fd = bytes(body)
    print(f"  ESP {len(esp):#x} bytes at RVA {ESP_RVA:#x} "
          f"(physical {0x80040000 + ESP_RVA:#x})")

for _path, _rva in FILES:
    assert PAD_TO, "--file needs the stock-shaped (padded) mode"
    assert _rva >= HDRS, "--file rva must be past the header block"
    _blob = open(_path, "rb").read()
    _off = _rva - HDRS
    assert _off + len(_blob) <= len(shim_and_fd), f"{_path} does not fit in the image"
    body = bytearray(shim_and_fd)
    assert body[_off:_off + len(_blob)] == b"\x00" * len(_blob), \
        f"{_path} target region is not empty padding"
    body[_off:_off + len(_blob)] = _blob
    shim_and_fd = bytes(body)
    print(f"  {_path}: {len(_blob):#x} bytes at RVA {_rva:#x} "
          f"(physical {0x80040000 + _rva:#x})")

# arm64 boot fields (kept in sync with the PE sizes)
struct.pack_into("<Q", headers, 0x08, 0)               # text_offset
struct.pack_into("<Q", headers, 0x10, size_of_image)   # image_size

# PE fields
(lfanew,) = struct.unpack_from("<I", headers, 0x3C)
opt = lfanew + 24
struct.pack_into("<I", headers, opt + 16, ENTRY_RVA)     # AddressOfEntryPoint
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
print(f"  FD RVA {fd_rva:#x} -> in-place at 0x{0x800B0000 + fd_rva:08x} (load 0x800B0000)")
assert blob[ENTRY_RVA:ENTRY_RVA+8] == shim[:8], "shim not at entry RVA"
assert blob[fd_rva:fd_rva+len(fd)] == fd, "FD not at padded RVA"
if ESP_FILE:
    assert blob[ESP_RVA:ESP_RVA + len(esp)] == esp, "ESP not at its RVA"
    assert blob[ESP_RVA:ESP_RVA + 8] == b"A54XESP!", "ESP header missing"
print("WRAP-OK")
