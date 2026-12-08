#!/usr/bin/env python3
"""Pack a host directory tree into a deterministic newc cpio initramfs.

Same archive dialect as mkinitramfs.py (magic 070701, zeroed mtime/uid/gid,
names as plain relative paths, 512-byte trailer padding), but it walks a real
tree so the image can carry a static busybox and the files it needs.

Symlinks are supplied out of band with --links, because Windows hosts cannot
reliably create them: each line is "<path><tab><target>", emitted as a cpio
symlink entry rather than copied.

Device nodes are supplied the same way with --devices, one
"<path><tab><major><tab><minor>" per line, because a Windows host cannot mknod
either.  They become mode 020600 char-device entries carrying rdevmajor and
rdevminor, which is what the kernel's devtmpfs-less rootfs needs: /dev/console
is the node console_on_rootfs() opens before PID 1 exists.

The length stamp is a 256-byte page the driver reads at 0x217FF00:

    +0  u32 little-endian payload byte count
    +4  u32 little-endian CRC-32 of those bytes (zlib/IEEE, == CalculateCrc32)
    +8  u32 little-endian tag 0x4F495043, "CPIO" for an uncompressed archive

v13.65 introduces the CRC and the tag; a driver that predates them reads only
the first word, so --format gzip still produces the v13.40..v13.64 shape.

Usage: mkrootfs.py <rootdir> <out> <out.stamp> [slot] [--links f]
                   [--exec path]... [--format cpio|gzip]
"""
import gzip
import os
import stat
import struct
import sys
import zlib

FMT = b"070701"
TAG_CPIO = 0x4F495043   # "CPIO"
TAG_GZIP = 0x50495A47   # "GZIP"


def _hdr(ino, mode, nlink, size, namesize, rdevmajor=0, rdevminor=0):
    fields = (ino, mode, 0, 0, nlink, 0, size, 0, 0,
              rdevmajor, rdevminor, namesize, 0)
    return FMT + b"".join(b"%08X" % f for f in fields)


def entry(name, mode, data=b"", ino=1, nlink=1, rdevmajor=0, rdevminor=0):
    namez = name.encode() + b"\x00"
    out = _hdr(ino, mode, nlink, len(data), len(namez),
               rdevmajor, rdevminor) + namez
    out += b"\x00" * ((4 - len(out) % 4) % 4)
    out += data
    out += b"\x00" * ((4 - len(out) % 4) % 4)
    return out


def collect(root, links, devices):
    """Return {relpath: (kind, payload)} with dirs implied by children."""
    items = {}

    def walk(rel):
        here = os.path.join(root, rel) if rel else root
        for name in sorted(os.listdir(here)):
            if name in (".git", ".DS_Store"):
                continue
            child = (rel + "/" + name) if rel else name
            full = os.path.join(root, child)
            st = os.lstat(full)
            if stat.S_ISDIR(st.st_mode):
                items[child] = ("dir", b"")
                walk(child)
            elif stat.S_ISREG(st.st_mode):
                kind = "exec" if st.st_mode & stat.S_IXUSR else "file"
                items[child] = (kind, open(full, "rb").read())
            else:
                raise SystemExit("unsupported file type: %s" % child)

    walk("")
    for path, target in links.items():
        if path in items:
            raise SystemExit("link %s collides with a real file" % path)
        items[path] = ("link", target.encode())
    for path, rdev in devices.items():
        if path in items:
            raise SystemExit("device %s collides with a real file" % path)
        items[path] = ("char", rdev)
    for path in list(items):
        parts = path.split("/")[:-1]
        for i in range(1, len(parts) + 1):
            items.setdefault("/".join(parts[:i]), ("dir", b""))
    return items


def build(root, links, execs, devices):
    items = collect(root, links, devices)
    for path in execs:
        kind, data = items.get(path, (None, None))
        if kind not in ("file", "exec"):
            raise SystemExit("--exec %s is not a regular file in the tree" % path)
        items[path] = ("exec", data)
    blob = entry(".", 0o040755, b"", 1, 2)
    ino = 2
    for path in sorted(items):
        kind, data = items[path]
        if kind == "dir":
            mode, nlink = 0o040755, 2
        elif kind == "link":
            mode, nlink = 0o120777, 1
        elif kind == "char":
            blob += entry(path, 0o020600, b"", ino, 1, data[0], data[1])
            ino += 1
            continue
        elif kind == "exec":
            mode, nlink = 0o100755, 1
        else:
            mode, nlink = 0o100644, 1
        blob += entry(path, mode, data, ino, nlink)
        ino += 1
    blob += entry("TRAILER!!!", 0, b"", 0, 1)
    blob += b"\x00" * ((512 - len(blob) % 512) % 512)
    return blob, items


def main():
    argv = sys.argv[1:]
    links_path = None
    devices_path = None
    fmt = "gzip"
    for flag in ("--links", "--devices", "--format"):
        if flag in argv:
            i = argv.index(flag)
            value = argv[i + 1]
            del argv[i:i + 2]
            if flag == "--links":
                links_path = value
            elif flag == "--devices":
                devices_path = value
            else:
                fmt = value
    if fmt not in ("cpio", "gzip"):
        raise SystemExit("--format must be cpio or gzip")
    if len(argv) < 3:
        raise SystemExit(
            "usage: mkrootfs.py <rootdir> <out> <out.stamp> [slot] "
            "[--links f] [--devices f] [--exec path]... [--format cpio|gzip]")

    root, out_path, out_stamp = argv[0:3]
    slot = int(argv[3], 0) if len(argv) > 3 else 0x200000
    links = {}
    execs = []
    while "--exec" in argv:
        i = argv.index("--exec")
        execs.append(argv[i + 1])
        del argv[i:i + 2]
    if links_path:
        for line in open(links_path, encoding="utf-8"):
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            path, target = line.split("\t")
            links[path] = target
    devices = {}
    if devices_path:
        for line in open(devices_path, encoding="utf-8"):
            line = line.rstrip("\r\n")
            if not line.strip() or line.lstrip().startswith("#"):
                continue
            path, major, minor = line.split("\t")
            devices[path] = (int(major, 0), int(minor, 0))
    blob, items = build(root, links, execs, devices)
    if fmt == "gzip":
        payload = gzip.compress(blob, 9, mtime=0)
        tag = TAG_GZIP
    else:
        payload = blob
        tag = TAG_CPIO
    if len(payload) > slot:
        raise SystemExit("initramfs %d bytes does not fit slot 0x%x"
                         % (len(payload), slot))
    crc = zlib.crc32(payload) & 0xFFFFFFFF
    open(out_path, "wb").write(payload)
    stamp = struct.pack("<III", len(payload), crc, tag) + b"\x00" * (0x100 - 12)
    open(out_stamp, "wb").write(stamp)
    biggest = sorted(((len(d), p) for p, (k, d) in items.items()
                      if isinstance(d, bytes) and d), reverse=True)[:4]
    print("rootfs %d entries (%d links, %d devices), cpio %d bytes, %s %d bytes, "
          "crc 0x%08X, slot 0x%x, free 0x%x"
          % (len(items), len(links), len(devices), len(blob), fmt, len(payload),
             crc, slot, slot - len(payload)))
    for size, path in biggest:
        print("  %8d %s" % (size, path))
    print("stamp %s" % out_stamp)


if __name__ == "__main__":
    main()
