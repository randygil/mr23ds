#!/usr/bin/env python3
"""ISO9660 on a raw MODE2/2352 image: iso.py <bin> ls | get <path> <out>"""
import struct, sys


class Iso:
    def __init__(self, path):
        self.f = open(path, "rb")

    def sector(self, lba):
        self.f.seek(lba * 2352 + 24)
        return self.f.read(2048)

    def read(self, lba, size):
        out = bytearray()
        while len(out) < size:
            out += self.sector(lba)
            lba += 1
        return bytes(out[:size])

    def entries(self, lba, size):
        d = self.read(lba, size)
        o = 0
        while o < len(d):
            n = d[o]
            if n == 0:
                o = (o // 2048 + 1) * 2048
                continue
            l, s = struct.unpack_from("<I", d, o + 2)[0], struct.unpack_from("<I", d, o + 10)[0]
            flags, nl = d[o + 25], d[o + 32]
            name = d[o + 33:o + 33 + nl]
            if name not in (b"\x00", b"\x01"):
                yield name.decode("ascii", "replace").split(";")[0], l, s, bool(flags & 2)
            o += n

    def root(self):
        pvd = self.sector(16)
        return struct.unpack_from("<I", pvd, 156 + 2)[0], struct.unpack_from("<I", pvd, 156 + 10)[0]

    def walk(self, lba=None, size=None, prefix=""):
        if lba is None:
            lba, size = self.root()
        for name, l, s, isdir in self.entries(lba, size):
            if isdir:
                yield from self.walk(l, s, prefix + name + "/")
            else:
                yield prefix + name, l, s


if __name__ == "__main__":
    iso = Iso(sys.argv[1])
    if sys.argv[2] == "ls":
        for p, l, s in iso.walk():
            print("%8d %10d %s" % (l, s, p))
    else:
        for p, l, s in iso.walk():
            if p.upper() == sys.argv[3].upper():
                open(sys.argv[4], "wb").write(iso.read(l, s))
                break
        else:
            sys.exit("not found")
