"""The scene files of Monster Rancher 2 (town, events, tournaments...) for mr2patch.

A scene file is a container: u32 sections, u32 0, the sections' offsets. Its
first section is a text table like the ranch's (u32 offsets from the section,
then the strings). The game loads these files where it has room, so their
translated entries hold the address of the string in the text ROM itself
(rt_gate_text in the runtime takes it from there).

The work file hides the commands that only time the faces and the pauses
({D3 ..} and {FC}): the translation is plain text, and those commands go back
at the same share of the way through each page, between words.

    number <TAB> text      [M] monster, [T] trainer, <1>.. other commands,
                           "|" forced new line, "^" new page
"""
import os
import re
import struct

import mr2patch as P

HIDDEN = re.compile(r"\{D3 [^}]*\}|\{FC\}")
ATOM = re.compile(r"\{[^}]*\}|.", re.S)


def scene_tables(disc):
    """(entry, offset of the table in it, number of entries) of every scene file"""
    out = []
    for k in range(len(disc.obj) // 8):
        lba, size = disc.entry(k)
        if size < 64:
            continue
        h = disc.read(lba, 1)
        n, zero = struct.unpack_from("<II", h, 0)
        if not 1 <= n <= 16 or zero:
            continue
        offs = struct.unpack_from("<%dI" % n, h, 8)
        if offs[0] != 8 + 4 * n or any(o >= size for o in offs) or list(offs) != sorted(offs):
            continue
        b = disc.entry_data(k)
        o0 = offs[0]
        o1 = offs[1] if n > 1 else size
        t0 = struct.unpack_from("<I", b, o0)[0]
        if t0 % 4 or t0 < 4 or t0 > 0x400 or o0 + t0 > o1:
            continue
        tbl = struct.unpack_from("<%dI" % (t0 // 4), b, o0)
        if any(x < t0 or o0 + x > o1 for x in tbl):
            continue
        out.append((k, o0, t0 // 4, b))
    return out


# text tables inside other files (expeditions, battles, the town's rooms...):
# entry -> offsets of its tables. Found by build/findtables.py.
MORE = [(8, 0xC178), (10, 0x2178), (137, 0x13BB4), (137, 0x16284), (138, 0x3FC14), (138, 0x42514),
        (139, 0x39020), (139, 0x3B984), (140, 0x38BD0), (140, 0x3B468), (145, 0x2B574),
        (205, 0x85C), (207, 0x85C), (207, 0x4000), (257, 0x15000), (311, 0x84),
        (346, 0x10A64), (359, 0x18DC), (449, 0x8A4),
        # found later: they go last so that the numbers of the work files stay
        (259, 0), (18, 0)]


def more_tables(disc):
    out = []
    for k, o0 in MORE:
        b = disc.entry_data(k)
        out.append((k, o0, struct.unpack_from("<I", b, o0)[0] // 4, b))
    return out


def split_hidden(text):
    """text without the hidden commands, and those: (page, place, of, command)"""
    hidden = []
    pages = []
    for pn, page in enumerate(text.split("^")):
        vis = 0
        keep = []
        marks = []
        for m in ATOM.finditer(page):
            a = m.group(0)
            if HIDDEN.fullmatch(a):
                marks.append((vis, a))
            else:
                keep.append(a)
                if a != "|":
                    vis += 1
        hidden += [(pn, v, vis, a) for v, a in marks]
        pages.append("".join(keep))
    return "^".join(pages), hidden


def unique(disc, tables=None):
    """compact English -> (commands, hidden commands, [(entry, index)...])"""
    out = {}
    for k, o0, n, b in tables or scene_tables(disc):
        offs = struct.unpack_from("<%dI" % n, b, o0)
        seen = set()
        for i, a in enumerate(offs):
            if a in seen:
                continue
            seen.add(a)
            end = b.find(b"\xFF", o0 + a)
            if end < 0:
                continue
            raw = b[o0 + a:end]
            plain, hidden = split_hidden(P.to_text(raw))
            c, toks = P.compact(plain)
            if not c.strip():
                continue
            # the same words in two files are one line to translate, but each
            # place keeps its own commands: the faces of a scene are its own,
            # and those of another scene name things that scene never loaded
            out.setdefault(c, (toks, hidden, []))[2].append((k, o0, i, toks, hidden))
    return out


def dump(disc, path, tables=None):
    u = unique(disc, tables)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        for n, c in enumerate(u):
            f.write("%d\t%s\n" % (n, c))
    print(len(u), "strings,", sum(len(c) for c in u), "characters")


def put_back(text, hidden):
    """the wrapped translation (commands spelled out) with the hidden commands in again"""
    pages = text.split("^")
    by_page = {}
    npages = max([h[0] for h in hidden], default=-1) + 1
    for pn, v, of, a in hidden:
        # more or fewer pages than the English: share them out along the whole
        tp = pn if npages == len(pages) else min(len(pages) - 1, pn * len(pages) // max(1, npages))
        by_page.setdefault(tp, []).append((v / of if of else 0.0, a))
    out = []
    for pn, page in enumerate(pages):
        atoms = ATOM.findall(page)
        vis = [k for k, a in enumerate(atoms) if a != "|" and not a.startswith("{D0")]
        ins = {}
        for frac, a in by_page.get(pn, []):
            if not vis:
                at = 0
            elif frac <= 0:
                at = 0
            elif frac >= 1:
                # before the closing marks, as the English has it
                at = len(atoms)
                while at > 0 and atoms[at - 1] in ".!?,\"" or (at > 0 and atoms[at - 1].startswith("{D6")):
                    at -= 1
                if at == 0:
                    at = len(atoms)
            else:
                want = vis[min(len(vis) - 1, int(frac * len(vis)))]
                # the nearest start of a word
                best = None
                for k in range(len(atoms) + 1):
                    if k == 0 or k == len(atoms) or atoms[k - 1] in (" ", "|"):
                        if best is None or abs(k - want) < abs(best - want):
                            best = k
                at = best
            ins.setdefault(at, []).append(a)
        res = []
        for k in range(len(atoms) + 1):
            res += ins.get(k, [])
            if k < len(atoms):
                res.append(atoms[k])
        out.append("".join(res))
    return "^".join(out)


def read_work(disc, src, tables, prefix="scenes", fixed_width=True):
    """the translations by (entry, index), ready to encode"""
    import glob
    u = list(unique(disc, tables).items())
    tr = {}
    bad = 0
    for fn in sorted(glob.glob(os.path.join(src, prefix + "*.txt"))):
        for line in open(fn, encoding="utf-8"):
            t = line.rstrip("\n").split("\t")
            if len(t) < 2 or not t[0].isdigit() or not t[1]:
                continue
            c, (toks, hidden, places) = u[int(t[0])]
            have = [int(x) for x in re.findall(r"<(\d+)>", t[1])]
            if any(x > len(toks) for x in have) or any(x not in have for x in range(1, len(toks) + 1)) \
                    or t[1].count("[M]") != c.count("[M]"):
                print("scene line %s: its commands do not match the English: %s\n   %s" % (t[0], t[1], c))
                bad += 1
                continue
            width = P.WIDTH
            if not fixed_width and not any(h[3].startswith("{D3") for h in hidden):
                # no face talks: a label or a panel, as wide as its English needs,
                # and a label of one line stays in one line
                width = max(P.vis(l) for pg in P.expand(c, toks, 99, 99).split("^") for l in pg.split("|"))
                width = max(width, 12) if "|" in c or "^" in c else 31
            done = {}
            for k, o0, i, ptoks, phidden in places:
                key = (tuple(ptoks), tuple(phidden))
                if key not in done:
                    if len(ptoks) != len(toks):
                        raise SystemExit("scene line %s: its places differ in commands" % t[0])
                    if any(x.startswith("{D6") for x in ptoks):
                        last = t[1].rfind("^") + 1
                        text = P.expand(t[1][:last], ptoks, width) + P.expand(t[1][last:], ptoks, P.CHOICE)
                    else:
                        text = P.expand(t[1], ptoks, width, P.rows_of(c))
                    done[key] = put_back(text, phidden)
                tr[(k, o0, i)] = done[key]
    if bad:
        raise SystemExit("%d scene lines to fix" % bad)
    return tr


def build(disc, src, put, rom_add):
    build_set(disc, src, put, rom_add, scene_tables(disc), "scenes", True)
    build_set(disc, src, put, rom_add, more_tables(disc), "more", False, True)
    build_book(disc, src, put, rom_add, len(MORE))


BOOK = 634          # what the game says of each kind of monster
BOOK_WIDTH = 16     # its panel: lines of 16, five at most
BOOK_LINES = 5


def book_dump(disc, path):
    b = disc.entry_data(BOOK)
    n = struct.unpack_from("<I", b, 0)[0]
    offs = struct.unpack_from("<%dI" % n, b, 8)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        for i, o in enumerate(offs):
            lines = []
            while b[o] != 0xFF:
                e = b.index(b"\xFF", o)
                lines.append(P.to_text(b[o:e]))
                o = e + 1
            f.write("%d\t%s\n" % (i, " ".join(lines).replace("- ", "-")))


def build_book(disc, src, put, rom_add, slot):
    """the descriptions: a table of offsets at 8, each one its lines and an empty line"""
    import glob
    b = bytearray(disc.entry_data(BOOK))
    lba, size = disc.entry(BOOK)
    n = struct.unpack_from("<I", b, 0)[0]
    home = SLOT_BASE + slot * SLOT_SIZE
    tr = {}
    bad = 0
    for fn in sorted(glob.glob(os.path.join(src, "book*.txt"))):
        for line in open(fn, encoding="utf-8"):
            t = line.rstrip("\n").split("\t")
            if len(t) < 2 or not t[0].isdigit() or not t[1]:
                continue
            lines = P.wrap(t[1], BOOK_WIDTH, 99).split("|")
            if len(lines) > BOOK_LINES or any(len(l) > BOOK_WIDTH for l in lines):
                print("book line %s: %d lines, the longest of %d: %s" % (t[0], len(lines), max(map(len, lines)), t[1]))
                bad += 1
            tr[int(t[0])] = b"".join(P.to_bytes(l) + b"\xFF" for l in lines) + b"\xFF"
    if bad:
        raise SystemExit("%d descriptions to shorten" % bad)
    if not tr:
        return
    # the first entry marks the table for the runtime, as in build_set
    o = struct.unpack_from("<I", b, 8)[0]
    e = o
    while b[e] != 0xFF:
        e = b.index(b"\xFF", e) + 1
    first = tr.pop(0, bytes(b[o:e + 1]))
    struct.pack_into("<I", b, 8, home + rom_add(bytes([0xA5, 0x5A, slot, 0xFF]) + first) + 4)
    for i, raw in tr.items():
        struct.pack_into("<I", b, 8 + i * 4, home + rom_add(raw))
    s1 = (8 + n * 4 - 1) // 2048
    put(lba, bytes(b[:(s1 + 1) * 2048]))
    print("book: %d of %d descriptions" % (len(tr), n - 1))


SLOT_BASE = 0x81000000      # as in the runtime's rt.h: a slot of addresses per table
SLOT_SIZE = 0x00400000


def build_set(disc, src, put, rom_add, tables, prefix, fixed_width, slots=False):
    tr = read_work(disc, src, tables, prefix, fixed_width)
    done = 0
    images = {}
    for slot, (k, o0, n, b) in enumerate(tables):
        b = images.setdefault(k, bytearray(b))
        # code of its own adds the table's address to these entries
        home = SLOT_BASE + slot * SLOT_SIZE if slots else P.ROM
        lba, size = disc.entry(k)
        offs = struct.unpack_from("<%dI" % n, b, o0)
        first = {}
        for i, a in enumerate(offs):
            first.setdefault(a, i)
        hit = False
        if slots and any(tr.get((k, o0, first[a])) is not None for a in offs):
            # the runtime finds the table in RAM by its first entry: that one
            # always goes to the ROM, after four bytes that mark it
            t = tr.get((k, o0, 0))
            raw = P.to_bytes(t) if t is not None else bytes(b[o0 + offs[0]:b.index(b"\xFF", o0 + offs[0])])
            at = rom_add(bytes([0xA5, 0x5A, slot, 0xFF]) + raw + b"\xFF") + 4
            for i, a in enumerate(offs):
                if a == offs[0]:
                    struct.pack_into("<I", b, o0 + i * 4, home + at)
            hit = True
        for i, a in enumerate(offs):
            t = tr.get((k, o0, first[a]))
            if t is None or (slots and a == offs[0]):
                continue
            struct.pack_into("<I", b, o0 + i * 4, home + rom_add(P.to_bytes(t) + b"\xFF"))
            hit = True
        if hit:
            done += 1
            s0, s1 = o0 // 2048, (o0 + n * 4 - 1) // 2048
            put(lba + s0, bytes(b[s0 * 2048:(s1 + 1) * 2048]).ljust((s1 + 1 - s0) * 2048, b"\0"))
    print("%s: %d strings in %d of %d tables" % (prefix, len(set(tr.values())), done, len(tables)))
