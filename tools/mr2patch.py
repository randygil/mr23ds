#!/usr/bin/env python3
"""Language patch for Monster Rancher 2 (US): lang.pat, which the runtime
applies to the disc as it reads it (runtime/src/disc.c).

    mr2patch.py extract <disc.bin> <dir>          the English text, one .tsv a file
    mr2patch.py dump <disc.bin> <file>            the dialogue once each, for translating
    mr2patch.py scenes <disc.bin> <file>          the same for the scene files (mr2scene.py)
    mr2patch.py more <disc.bin> <file>            and for the text inside other files (expeditions, tournaments)
    mr2patch.py book <disc.bin> <file>            what the game says of each kind of monster
    mr2patch.py build <disc.bin> <dir> <lang.pat> the patch from <dir>: dialog*.txt, scenes*.txt, more*.txt,
                                                  book*.txt, fixed.txt, labels.txt and .tsv files

<dir>/dialog.txt holds  number <TAB> translation  for the lines of dump; its
lines are wrapped here, so "|" is only for a forced new line.

A .tsv line is  key <TAB> English <TAB> translation ; a line without the third
column keeps the English. In the text "|" is a new line, "^" ends a page (the
box waits for a button) and {..} are the game's commands as hex bytes, to be
kept as they are: {D8 00} is the monster's name, {D0 r g b} a colour,
{DA} {DC} {DD} {D4 a b} numbers, {D3 ..} goes with the voice.

Text files (a table of offsets, then the strings): the strings of the
translation go to the text ROM and the table points at them, so their length
is free. The offsets are relative to where the game loads the file.
"""
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mr2text  # noqa: E402

ROM = 0x80800000
# glyphs added to the font, in the cells the game leaves empty (mr2font.py); no room for more
EXTRA = "áéíóúñü¿¡Ñ"
EXTRA_BASE = 98
ARGS = {0xD0: 3, 0xD1: 1, 0xD3: 3, 0xD4: 2, 0xD5: 1, 0xD6: 2, 0xD8: 1}

# archive entry -> (name, address the game loads it at)
TEXT_FILES = {98: ("ranch", 0x801CE000), 159: ("ranch2", 0x801CE000), 308: ("misc308", None)}


class Disc:
    def __init__(self, path):
        self.f = open(path, "rb")
        self.obj_lba, _ = self.locate("MF2_DATA.OBJ")
        self.obj = self.read(self.obj_lba, 3)

    def read(self, lba, n):
        out = bytearray()
        for k in range(n):
            self.f.seek((lba + k) * 2352 + 24)
            out += self.f.read(2048)
        return bytes(out)

    def locate(self, name):
        root = self.read(16, 1)
        lba, size = struct.unpack_from("<I", root, 158)[0], struct.unpack_from("<I", root, 166)[0]

        def walk(lba, size):
            d = self.read(lba, (size + 2047) // 2048)
            i = 0
            while i < len(d):
                n = d[i]
                if n == 0:
                    i = (i // 2048 + 1) * 2048
                    continue
                e_lba, e_size = struct.unpack_from("<I", d, i + 2)[0], struct.unpack_from("<I", d, i + 10)[0]
                nm = d[i + 33:i + 33 + d[i + 32]].decode("ascii", "replace").split(";")[0]
                if d[i + 25] & 2:
                    if nm not in ("\0", "\1"):
                        r = walk(e_lba, e_size)
                        if r:
                            return r
                elif nm == name:
                    return e_lba, e_size
                i += n
            return None
        return walk(lba, size)

    def entry(self, k):
        """(first sector on the disc, size) of an archive entry: its sector counts from the index file"""
        sec, sz = struct.unpack_from("<II", self.obj, k * 8)
        return self.obj_lba + sec, sz & 0xFFFFFF

    def entry_data(self, k):
        lba, size = self.entry(k)
        return self.read(lba, (size + 2047) // 2048)[:size]


def to_text(b):
    out = []
    i = 0
    while i < len(b):
        x = b[i]
        if x == 0xFD:
            out.append("|")
        elif x == 0xFE:
            out.append("^")
        elif x >= 0x70:
            n = ARGS.get(x, 0)
            out.append("{" + " ".join("%02X" % v for v in b[i:i + 1 + n]) + "}")
            i += n
        elif x in mr2text.CH:
            out.append(mr2text.CH[x])
        elif EXTRA_BASE <= x < EXTRA_BASE + len(EXTRA):
            out.append(EXTRA[x - EXTRA_BASE])
        else:
            out.append("{%02X}" % x)
        i += 1
    return "".join(out)


def to_bytes(s):
    out = bytearray()
    i = 0
    while i < len(s):
        ch = s[i]
        if ch == "{":
            j = s.index("}", i)
            out += bytes(int(v, 16) for v in s[i + 1:j].split())
            i = j
        elif ch == "|":
            out.append(0xFD)
        elif ch == "^":
            out.append(0xFE)
        elif ch in mr2text.EN:
            out.append(mr2text.EN[ch])
        elif ch in EXTRA:
            out.append(EXTRA_BASE + EXTRA.index(ch))
        elif ch in "ÁÉÍÓÚÜ":              # capitals go without their accent
            out.append(mr2text.EN["AEIOUU"["ÁÉÍÓÚÜ".index(ch)]])
        else:
            raise ValueError("no glyph for %r in %r" % (ch, s))
        i += 1
    return bytes(out)


def table_strings(b):
    n = struct.unpack_from("<I", b, 0)[0] // 4
    offs = struct.unpack_from("<%dI" % n, b, 0)
    return offs, {a: b[a:b.index(b"\xFF", a)] for a in set(offs)}


def extract(disc, out):
    os.makedirs(out, exist_ok=True)
    for k, (name, _) in TEXT_FILES.items():
        b = disc.entry_data(k)
        offs, strs = table_strings(b)
        seen = set()
        with open(os.path.join(out, "%s.tsv" % name), "w", encoding="utf-8", newline="\n") as f:
            for i, a in enumerate(offs):
                if a in seen:
                    continue
                seen.add(a)
                f.write("%d\t%s\n" % (i, to_text(strs[a])))
        print(name, len(seen), "strings")


# ---- the work file of a translation: the strings once each, the commands short ----
#   [M] the monster's name in its colour, [T] the trainer's name, <1> <2>.. the
#   other commands of that string in their order (dump lists what each one is)
MON = "{D0 80 80 00}{D8 00}{D0 80 80 80}"
WIDTH, LINES, CHOICE = 27, 4, 21


def compact(t):
    import re
    t = t.replace(MON, "[M]").replace("{D8 3D}", "[T]")
    toks = []

    def rep(m):
        if m.group(0) not in toks:
            toks.append(m.group(0))
        return "<%d>" % (toks.index(m.group(0)) + 1)
    return re.sub(r"\{[^}]*\}", rep, t), toks


def unique_strings(disc):
    """compact English -> (commands, [(file, index)...]) in the order of the disc"""
    out = {}
    for k, (name, base) in TEXT_FILES.items():
        if base is None:
            continue
        b = disc.entry_data(k)
        offs, strs = table_strings(b)
        seen = set()
        for i, a in enumerate(offs):
            if a in seen:
                continue
            seen.add(a)
            c, toks = compact(to_text(strs[a]))
            if not c:
                continue
            out.setdefault(c, (toks, []))[1].append((name, i))
    return out


def dump(disc, path):
    u = unique_strings(disc)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        for n, (c, (toks, _)) in enumerate(u.items()):
            f.write("%d\t%s\n" % (n, c))
    print(len(u), "strings,", sum(len(c) for c in u), "characters")


def vis(s):
    import re
    s = s.replace("[M]", "M" * 12).replace("[T]", "T" * 12)
    return len(re.sub(r"<\d+>", "", s))


def wrap(t, width=WIDTH, rows=LINES):
    """lines of width at most, LINES a page; "|" and "^" in the text are kept"""
    pages = []
    for page in t.split("^"):
        lines = []
        for para in page.split("|"):
            if vis(para) <= width:          # as it is: its spaces may line a table up
                lines.append(para)
                continue
            cur = None
            for w in para.split(" "):
                if cur is not None and cur.strip() and vis(cur + " " + w) > width:
                    lines.append(cur)
                    cur = w
                else:
                    cur = w if cur is None else cur + " " + w
            lines.append(cur or "")
        for k in range(0, len(lines), rows):
            pages.append("|".join(lines[k:k + rows]))
    return "^".join(pages)


def rows_of(c):
    """the most lines a page of the English has: its box takes as many"""
    return max(LINES, max(pg.count("|") + 1 for pg in c.split("^")))


def expand(c, toks, width=WIDTH, rows=LINES):
    import re
    c = re.sub(r"<(\d+)>", lambda m: toks[int(m.group(1)) - 1], wrap(c, width, rows))
    return c.replace("[M]", MON).replace("[T]", "{D8 3D}")


def read_work(disc, path):
    """the translation by (file, index)"""
    import glob
    u = list(unique_strings(disc).items())
    tr = {}
    bad = 0
    lines = []
    for fn in sorted(glob.glob(os.path.join(path, "dialog*.txt"))):
        lines += open(fn, encoding="utf-8").read().split("\n")
    for line in lines:
        t = line.rstrip("\n").split("\t")
        if len(t) < 2 or not t[0].isdigit() or not t[1]:
            continue
        c, (toks, places) = u[int(t[0])]
        import re
        need = [x for x in range(1, len(toks) + 1) if not toks[x - 1].startswith("{D3")]
        have = [int(x) for x in re.findall(r"<(\d+)>", t[1])]
        if any(x > len(toks) for x in have) or any(x not in have for x in need) or t[1].count("[M]") != c.count("[M]"):
            print("line %s: its commands do not match the English: %s\n   %s\n   %s" % (t[0], t[1], c, toks))
            bad += 1
            continue
        # the boxes of descriptions are wider than the dialogue's; a name in a list has 12 cells
        longest = max(vis(x) for pg in c.split("^") for x in pg.split("|"))
        if not toks and "|" not in c and len(c) <= 12 and len(t[1]) > 12:
            print("line %s: %r is longer than 12" % (t[0], t[1]))
            bad += 1
        # the box of a question's answers covers the right end of the last page
        if any(x.startswith("{D6") for x in toks):
            last = t[1].rfind("^") + 1
            text = expand(t[1][:last], toks) + expand(t[1][last:], toks, CHOICE)
        else:
            text = expand(t[1], toks, 31 if longest > 28 else WIDTH, rows_of(c))
        for pl in places:
            tr[pl] = text
    if bad:
        sys.exit("%d lines to fix" % bad)
    return tr


def read_tsv(path):
    tr = {}
    if not os.path.exists(path):
        return tr
    for line in open(path, encoding="utf-8"):
        t = line.rstrip("\n").split("\t")
        if len(t) >= 3 and t[2] != "":
            tr[t[0]] = (t[1], t[2])
    return tr


def build(disc, src, out_path):
    rom = bytearray()
    sectors = {}
    placed = {}
    work = read_work(disc, src)

    def rom_add(b):
        """the place of a string in the text ROM, each string once"""
        if b not in placed:
            placed[b] = len(rom)
            rom.extend(b)
        return placed[b]

    def put(lba, data):
        for k in range(0, len(data), 2048):
            sectors[lba + k // 2048] = data[k:k + 2048]

    for k, (name, base) in TEXT_FILES.items():
        tr = read_tsv(os.path.join(src, "%s.tsv" % name))
        for (nm, i), text in work.items():
            if nm == name:
                tr[str(i)] = (None, text)
        if not tr or base is None:
            continue
        lba, size = disc.entry(k)
        b = bytearray(disc.entry_data(k))
        offs, strs = table_strings(b)
        first = {}
        for i, a in enumerate(offs):
            first.setdefault(a, i)
        where = {}
        n = 0
        for a, i in first.items():
            t = tr.get(str(i))
            if not t:
                continue
            if t[0] is not None and to_text(strs[a]) != t[0]:
                sys.exit("%s.tsv %d: the English does not match the disc" % (name, i))
            where[a] = rom_add(to_bytes(t[1]) + b"\xFF")
            n += 1
        for i, a in enumerate(offs):
            if a in where:
                struct.pack_into("<I", b, i * 4, (ROM + where[a] - base) & 0xFFFFFFFF)   # see rt_gate_text
        tbl = len(offs) * 4
        put(lba, bytes(b[:(tbl + 2047) // 2048 * 2048]).ljust((tbl + 2047) // 2048 * 2048, b"\0"))
        print("%s: %d of %d strings" % (name, n, len(first)))

    import mr2scene
    mr2scene.build(disc, src, put, rom_add)
    inplace(disc, src, put)
    import mr2labels
    mr2labels.build(disc, src, put)
    font(disc, put)
    with open(out_path, "wb") as f:
        f.write(b"MR2P" + struct.pack("<III", 1, len(sectors), len(rom)))
        for lba in sorted(sectors):
            f.write(struct.pack("<I", lba) + sectors[lba].ljust(2048, b"\0"))
        f.write(rom)
    print("%s: %d sectors, %d bytes of text" % (out_path, len(sectors), len(rom)))


def inplace(disc, src, put):
    """<src>/fixed.txt: text that stays where it is, in the room the English had.

        @exe                      the executable, or  @entry N  an archive entry
        English <TAB> translation

    Every place of the file that holds the English, ended by FF and not in
    the middle of a word, takes the translation; what is left of the field
    stays FF. A translation that does not fit is reported and left out.
    A third column gives the size of the field when the English sits in a
    fixed one filled with zeros (a table of names of so many bytes each)."""
    path = os.path.join(src, "fixed.txt")
    if not os.path.exists(path):
        return
    lba = data = None
    done = miss = 0
    changed = set()

    def flush():
        if data is not None:
            for k in sorted(changed):
                put(lba + k, bytes(data[k * 2048:(k + 1) * 2048]))

    for line in open(path, encoding="utf-8"):
        line = line.rstrip("\n")
        if not line or line.startswith("#"):
            continue
        if line.startswith("@"):
            flush()
            changed = set()
            w = line[1:].split()
            if w[0] == "exe":
                lba, size = disc.locate("SLUS_009.17")
            else:
                lba, size = disc.entry(int(w[1]))
            data = bytearray(disc.read(lba, (size + 2047) // 2048))
            continue
        t = line.split("\t")
        if len(t) < 2 or not t[1]:
            continue
        en, es = to_bytes(t[0]), to_bytes(t[1])
        a = data.find(en + b"\xFF")
        hits = 0
        while a >= 0:
            if not (a > 0 and 11 <= data[a - 1] <= 62):
                room = len(en)
                while data[a + room + 1] == 0xFF and room < 40:
                    room += 1
                field = int(t[2]) if len(t) > 2 else 0
                if field and not any(data[a + len(en) + 1:a + field]):
                    room = field - 1
                if len(es) <= room:
                    data[a:a + len(es)] = es
                    for k in range(a + len(es), a + max(len(en), len(es)) + 1):
                        data[k] = 0xFF
                    for k in range(a // 2048, (a + len(es)) // 2048 + 1):
                        changed.add(k)
                    hits += 1
                else:
                    print("fixed.txt: %r has room for %d, %r takes %d" % (t[0], room, t[1], len(es)))
                    miss += 1
            a = data.find(en + b"\xFF", a + 1)
        if not hits:
            print("fixed.txt: %r not found or not placed" % t[0])
        done += hits
    flush()
    print("fixed text: %d places, %d left out" % (done, miss))


def font(disc, put):
    """the extra glyphs, drawn into the font image wherever the disc has it"""
    import mr2font
    mr2font.patch(disc, put)


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    d = Disc(sys.argv[2])
    if sys.argv[1] == "extract":
        extract(d, sys.argv[3])
    elif sys.argv[1] == "dump":
        dump(d, sys.argv[3])
    elif sys.argv[1] == "scenes":
        import mr2patch
        import mr2scene
        mr2scene.dump(d, sys.argv[3])
    elif sys.argv[1] == "more":
        import mr2patch
        import mr2scene
        mr2scene.dump(d, sys.argv[3], mr2scene.more_tables(d))
    elif sys.argv[1] == "book":
        import mr2patch
        import mr2scene
        mr2scene.book_dump(d, sys.argv[3])
    else:
        build(d, sys.argv[3], sys.argv[4])
