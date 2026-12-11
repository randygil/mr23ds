"""The labels of the ranch's panels (monster data, drills, months...) for mr2patch.

They are the last sections of a container, one string each, but the game
does not go by the container's offsets for all of them: each stays where it
is, so a translation can be no longer than its English.

    <src>/labels.txt      English <TAB> Spanish, for every file in FILES
"""
import os
import struct

import mr2patch as P

FILES = (99, 160)       # the ranch's two sets of data
END = b"\xFF"


def read(src):
    tr = {}
    path = os.path.join(src, "labels.txt")
    if os.path.exists(path):
        for line in open(path, encoding="utf-8"):
            t = line.rstrip("\n").split("\t")
            if len(t) == 2 and not line.startswith("#"):
                tr[t[0]] = t[1]
    return tr


def build(disc, src, put):
    tr = read(src)
    if not tr:
        return
    for k in FILES:
        lba, size = disc.entry(k)
        b = disc.entry_data(k)
        n = struct.unpack_from("<I", b, 0)[0]
        offs = list(struct.unpack_from("<%dI" % n, b, 8))
        starts = sorted(set(offs))
        if starts[0] != 8 + 4 * n or starts[-1] >= size:
            raise SystemExit("labels: entry %d is not the container it was" % k)
        out = bytearray(b)
        done = 0
        for a, e in zip(starts, starts[1:] + [size]):
            raw = b[a:e]
            if not raw.endswith(END) or raw.count(END) != 1:
                continue
            en = P.to_text(raw[:-1])
            if en not in tr:
                continue
            new = P.to_bytes(tr[en])
            if len(new) > len(raw) - 1:
                raise SystemExit("labels: '%s' is longer than '%s'" % (tr[en], en))
            out[a:e] = new.ljust(len(raw), END)
            done += 1
        room = (size + 2047) // 2048 * 2048
        put(lba, bytes(out).ljust(room, bytes(1)))
        print("labels: %d in entry %d" % (done, k))
