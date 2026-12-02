#!/usr/bin/env python3
"""Build a newc cpio.gz initramfs for the A54x handoff, then a length stamp.

Deterministic: fixed mtime/uid/gid, gzip mtime 0, no filename in the gzip header.
Also used by verify1339.py, so it can nothing-but-archive: build, then parse back.
"""
import gzip, os, struct, sys

FMT = b"070701"

def _hdr(ino, mode, nlink, size, namesize):
    fields = (ino, mode, 0, 0, nlink, 0, size, 0, 0, 0, 0, namesize, 0)
    return FMT + b"".join(b"%08X" % f for f in fields)

def _pad4(b):
    return b + b"\x00" * ((4 - len(b) % 4) % 4)

def entry(name, mode, data=b"", ino=1, nlink=1):
    # Padding is relative to the archive, not to each chunk: the 110-byte
    # header is not 4-aligned, so both the name and the data are padded by
    # the position they occupy.
    namez = name.encode() + b"\x00"
    out = _hdr(ino, mode, nlink, len(data), len(namez)) + namez
    out += b"\x00" * ((4 - len(out) % 4) % 4)
    out += data
    out += b"\x00" * ((4 - len(out) % 4) % 4)
    return out

def build(src_dir):
    items = [(".", 0o040755, b"", 1, 2)]
    items.append(("init", 0o100755, open(os.path.join(src_dir, "init"), "rb").read(), 2, 1))
    for d in ("dev", "proc", "sys"):
        items.append((d, 0o040755, b"", 3, 2))
    blob = b""
    for name, mode, data, ino, nlink in items:
        blob += entry(name, mode, data, ino, nlink)
    blob += entry("TRAILER!!!", 0, b"", 0, 1)
    blob += b"\x00" * ((512 - len(blob) % 512) % 512)
    return blob

def parse(blob):
    out, off = [], 0
    while off + 110 <= len(blob):
        if blob[off:off + 6] != FMT:
            raise SystemExit("bad magic at %d" % off)
        f = [int(blob[off + 6 + 8 * i: off + 14 + 8 * i], 16) for i in range(13)]
        name = blob[off + 110: off + 110 + f[11] - 1].decode()
        size = f[6]
        data_off = off + 110 + f[11]
        data_off += (4 - data_off % 4) % 4
        out.append((name, f[1], size))
        off = data_off + size
        off += (4 - off % 4) % 4
        if name == "TRAILER!!!":
            break
    return out

def main():
    if len(sys.argv) < 4:
        raise SystemExit("usage: mkinitramfs.py <initdir> <out.cpio.gz> <out.stamp> [slot_size]"
                         )
    src, out_gz, out_stamp = sys.argv[1], sys.argv[2], sys.argv[3]
    slot = int(sys.argv[4], 0) if len(sys.argv) > 4 else 0x40000
    blob = build(src)
    names = parse(blob)
    assert names[0][0] == "." and any(n[0] == "init" for n in names), names
    init_size = [n[2] for n in names if n[0] == "init"][0]
    gz = gzip.compress(blob, 9, mtime=0)
    if len(gz) > slot:
        raise SystemExit("initramfs %d bytes does not fit slot 0x%x" % (len(gz), slot))
    open(out_gz, "wb").write(gz)
    # Length stamp: 4-byte LE size in a 256-byte page, read by the driver
    # before it writes /chosen linux,initrd-start/end.
    stamp = struct.pack("<I", len(gz)) + b"\x00" * (0x100 - 4)
    open(out_stamp, "wb").write(stamp)
    print("initramfs %d bytes (init %d), slot 0x%x, free 0x%x"
          % (len(gz), init_size, slot, slot - len(gz)))
    print("stamp %s" % out_stamp)

if __name__ == "__main__":
    main()