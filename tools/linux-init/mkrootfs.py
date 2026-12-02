#!/usr/bin/env python3
"""Pack a host directory tree into a deterministic newc cpio.gz initramfs.

Same archive dialect as mkinitramfs.py (magic 070701, zeroed mtime/uid/gid,
names as plain relative paths, 512-byte trailer padding), but it walks a real
tree so the image can carry a static busybox and the files it needs.

Symlinks are supplied out of band with --links, because Windows hosts cannot
reliably create them: each line is "<path><tab><target>", emitted as a cpio
symlink entry rather than copied.  The length stamp is the little-endian byte
size in a 256-byte page, the contract A54xLinuxDxe reads at 0x217FF00.

Usage: mkrootfs.py <rootdir> <out.cpio.gz> <out.stamp> [slot_size] [--links f]
"""
import gzip
import os
import stat
import struct
import sys

FMT = b"070701"


def _hdr(ino, mode, nlink, size, namesize):
    fields = (ino, mode, 0, 0, nlink, 0, size, 0, 0, 0, 0, namesize, 0)
    return FMT + b"".join(b"%08X" % f for f in fields)


def entry(name, mode, data=b"", ino=1, nlink=1):
    namez = name.encode() + b"\x00"
    out = _hdr(ino, mode, nlink, len(data), len(namez)) + namez
    out += b"\x00" * ((4 - len(out) % 4) % 4)
    out += data
    out += b"\x00" * ((4 - len(out) % 4) % 4)
    return out


def collect(root, links):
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
    for path in list(items):
        parts = path.split("/")[:-1]
        for i in range(1, len(parts) + 1):
            items.setdefault("/".join(parts[:i]), ("dir", b""))
    return items


def build(root, links, execs):
    items = collect(root, links)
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
    if "--links" in argv:
        i = argv.index("--links")
        links_path = argv[i + 1]
        del argv[i:i + 2]
    if len(argv) < 3:
        raise SystemExit(
            "usage: mkrootfs.py <rootdir> <out.cpio.gz> <out.stamp> [slot] "
            "[--links f] [--exec path]...")

    root, out_gz, out_stamp = argv[0:3]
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
    blob, items = build(root, links, execs)
    gz = gzip.compress(blob, 9, mtime=0)
    if len(gz) > slot:
        raise SystemExit("initramfs %d bytes does not fit slot 0x%x"
                         % (len(gz), slot))
    open(out_gz, "wb").write(gz)
    stamp = struct.pack("<I", len(gz)) + b"\x00" * (0x100 - 4)
    open(out_stamp, "wb").write(stamp)
    biggest = sorted(((len(d), p) for p, (k, d) in items.items() if d),
                     reverse=True)[:4]
    print("rootfs %d entries (%d links), cpio %d bytes, gzip %d bytes, "
          "slot 0x%x, free 0x%x"
          % (len(items), len(links), len(blob), len(gz), slot,
             slot - len(gz)))
    for size, path in biggest:
        print("  %8d %s" % (size, path))
    print("stamp %s" % out_stamp)


if __name__ == "__main__":
    main()
