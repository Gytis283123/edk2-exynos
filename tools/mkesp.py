#!/usr/bin/env python3
"""Build the A54x embedded ESP: a 512-byte A54XESP! header followed by a
complete MBR + FAT16 volume that A54xEspDxe publishes as a BlockIo disk.

Layout inside the boot image (RVA 0x721000, physical 0x80761000):

    0x000  A54XESP! header, 512 bytes
    0x200  MBR (partition 1 = type 0x06 at LBA 2048) + FAT16 volume

No partition-table-free "superfloppy" is used on purpose: an MBR is the
path PartitionDxe is guaranteed to handle, and it keeps a real ESP shape.

Usage: mkesp.py <payload-dir> <out-file> [--size BYTES]
"""
import os, struct, sys

HEADER_SIZE = 512
DEFAULT_SIZE = 0x49EE00          # region is 0x49F000; keep 0x200 for the header
START_LBA = 2048
ROOT_ENTRIES = 256
SEC = 512

VOLUME_LABEL = b"A54X ESP   "


def as83(name):
    """Fat 8.3 directory name -> (base8, ext3)."""
    base, dot, ext = name.rpartition(".")
    if not dot:
        base, ext = name, ""
    base = base.upper()
    ext = ext.upper()
    bad = set('"*+,./:;<=>?[\\]|')
    if not base or len(base) > 8 or len(ext) > 3:
        raise SystemExit(f"mkesp: {name!r} is not an 8.3 name")
    if any(ch in bad or ord(ch) < 0x20 for ch in base + ext):
        raise SystemExit(f"mkesp: {name!r} has characters FAT cannot store")
    return base.ljust(8).encode(), ext.ljust(3).encode()


def dir_entry(base, ext, attr, cluster, size):
    e = bytearray(32)
    e[0:8] = base
    e[8:11] = ext
    e[11] = attr
    e[12] = 0                                                 # NT reserved
    e[13] = 0                                                 # creation tenth
    struct.pack_into("<HH", e, 14, 0x0000, 0x5A21)            # creation time/date
    struct.pack_into("<H", e, 18, 0x5A21)                     # last access date
    struct.pack_into("<H", e, 20, 0)                          # first cluster, high word
    struct.pack_into("<HH", e, 22, 0x0000, 0x5A21)            # write time/date
    struct.pack_into("<H", e, 26, cluster & 0xFFFF)           # first cluster, low word
    struct.pack_into("<I", e, 28, size)
    return bytes(e)


def main():
    if len(sys.argv) < 3:
        raise SystemExit(__doc__)
    payload, out = sys.argv[1], sys.argv[2]
    size = DEFAULT_SIZE
    if "--size" in sys.argv:
        size = int(sys.argv[sys.argv.index("--size") + 1], 0)
    size -= size % SEC

    # The header's last word was reserved and is now the A54xLinuxDxe mode
    # switch: "LNX1" lets that driver run the staged test and start the
    # kernel, zero leaves the panel to BDS, which starts the UEFI Shell.
    mode = 0
    if "--mode" in sys.argv:
        name = sys.argv[sys.argv.index("--mode") + 1].lower()
        try:
            mode = {"shell": 0, "linux": 0x314E584C}[name]
        except KeyError:
            raise SystemExit("mkesp: --mode must be shell or linux")

    files = []
    for name in sorted(os.listdir(payload)):
        path = os.path.join(payload, name)
        if os.path.isfile(path):
            files.append((as83(name), open(path, "rb").read()))
    if len(files) + 1 > ROOT_ENTRIES:
        raise SystemExit("mkesp: too many files for the root directory")

    total_sectors = size // SEC
    if total_sectors <= START_LBA + 64:
        raise SystemExit("mkesp: volume too small")
    vol_sectors = total_sectors - START_LBA
    root_secs = ROOT_ENTRIES * 32 // SEC

    fat_secs = 1
    while True:
        clusters = vol_sectors - 1 - 2 * fat_secs - root_secs
        if ((clusters + 2) * 2 + SEC - 1) // SEC <= fat_secs:
            break
        fat_secs += 1
    if not (4085 <= clusters < 65525):
        raise SystemExit(f"mkesp: {clusters} clusters is not a valid FAT16 count")

    fat = struct.pack("<HH", 0xFFF8, 0xFFFF) + b"\xff\xff" * clusters
    fat += b"\x00" * (fat_secs * SEC - len(fat))

    root = bytearray(root_secs * SEC)
    root[0:32] = dir_entry(VOLUME_LABEL[0:8], VOLUME_LABEL[8:11], 0x08, 0, 0)

    data = bytearray()
    next_cluster = 2
    chain = []
    slot = 1                              # root entry 0 is the volume label
    for (base, ext), blob in files:
        orig_len = len(blob)
        n = max(1, (orig_len + SEC - 1) // SEC)
        if next_cluster + n > clusters + 2:
            raise SystemExit("mkesp: payload does not fit in the volume")
        for i in range(n):
            chain.append(next_cluster + i)
        first = next_cluster
        next_cluster += n
        data += blob + b"\x00" * (n * SEC - orig_len)
        root[32 * slot:32 * slot + 32] = dir_entry(base, ext, 0x20, first, orig_len)
        slot += 1

    # FAT chains: allocated clusters run in order, every run ends in 0xFFFF
    fatarr = bytearray(fat)
    for i, cl in enumerate(chain):
        nxt = chain[i + 1] if (i + 1 < len(chain)) else 0xFFFF
        # a run boundary is where the next cluster is not contiguous
        struct.pack_into("<H", fatarr, cl * 2, nxt)
    fat = bytes(fatarr)

    boot = bytearray(SEC)
    boot[0:3] = b"\xeb\x3c\x90"
    boot[3:11] = b"MSDOS5.0"
    struct.pack_into("<HBHBHHBHHHII", boot, 11,
                     SEC, 1, 1, 2, ROOT_ENTRIES,
                     vol_sectors if vol_sectors < 0x10000 else 0,
                     0xF8, fat_secs, 32, 64, START_LBA, 0)
    struct.pack_into("<BBBI", boot, 36, 0x80, 0, 0x29, 0x41353458)
    boot[43:54] = VOLUME_LABEL
    boot[54:62] = b"FAT16   "
    boot[510:512] = b"\x55\xaa"

    mbr = bytearray(SEC)
    pe = 0x1BE
    mbr[pe + 0] = 0x00
    mbr[pe + 1:pe + 4] = b"\xfe\xff\xff"
    mbr[pe + 4] = 0x06
    mbr[pe + 5:pe + 8] = b"\xfe\xff\xff"
    struct.pack_into("<II", mbr, pe + 8, START_LBA, vol_sectors)
    mbr[510:512] = b"\x55\xaa"

    image = bytearray(size)
    image[0:SEC] = mbr
    off = START_LBA * SEC
    image[off:off + SEC] = boot
    off += SEC
    image[off:off + len(fat)] = fat
    off += len(fat)
    image[off:off + len(fat)] = fat
    off += len(fat)
    image[off:off + len(root)] = root
    off += len(root)
    image[off:off + len(data)] = data

    header = bytearray(HEADER_SIZE)
    header[0:8] = b"A54XESP!"
    struct.pack_into("<IIII", header, 8, 1, size, SEC, mode)

    with open(out, "wb") as f:
        f.write(bytes(header) + bytes(image))

    print(f"mkesp: {out} = {HEADER_SIZE + size} bytes")
    print(f"  volume {vol_sectors} sectors at LBA {START_LBA}, FAT16 "
          f"{fat_secs} sectors x2, {clusters} clusters of {SEC} bytes")
    print(f"  mode {'linux (LNX1)' if mode else 'shell (0)'}")
    print(f"  {len(files)} file(s): " + ", ".join(
        f"{b.strip().decode()}.{e.strip().decode()}({len(d)})" for (b, e), d in files))


if __name__ == "__main__":
    main()
