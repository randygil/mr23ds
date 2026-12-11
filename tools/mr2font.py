"""The Spanish glyphs for Monster Rancher 2's font, drawn from the game's own.

The font is a 4-bit image, 256 pixels wide, in archive entry 2. Its first 48
rows are the text font: cells of 8x12, 32 a row, a character's code being its
cell, for the codes below 108 (from 108 on the game takes 12x16 cells further
down, the Japanese set). Pixel values: 1 full, 2 medium, 3 light. Cells 98 to
107 are empty on the disc and take, in this order, mr2patch.EXTRA.
"""

FONT_ENTRY = 2
IMAGE_AT = 0x120        # the image's first row inside the entry
FIRST = 98
W, H = 8, 12


def patch(disc, put):
    lba, size = disc.entry(FONT_ENTRY)
    data = bytearray(disc.entry_data(FONT_ENTRY))

    def at(x, y):
        return IMAGE_AT + y * 128 + x // 2

    def get(x, y):
        return (data[at(x, y)] >> ((x % 2) * 4)) & 15

    def setp(x, y, v):
        o = at(x, y)
        s = (x % 2) * 4
        data[o] = (data[o] & ~(15 << s)) | (v << s)

    def cell(code):
        return [[get((code & 31) * W + x, (code >> 5) * H + y) for x in range(W)] for y in range(H)]

    def store(code, g):
        for y in range(H):
            for x in range(W):
                setp((code & 31) * W + x, (code >> 5) * H + y, g[y][x])

    def code_of(ch):
        if "A" <= ch <= "Z":
            return 11 + ord(ch) - 65
        if "a" <= ch <= "z":
            return 37 + ord(ch) - 97
        return {"!": 65, "?": 66}[ch]

    def marks(g, rows):
        for y, row in enumerate(rows):
            g[y] = [" #+.".index(ch) for ch in row.ljust(W)]

    def lower(ch, rows):
        g = cell(code_of(ch))
        for y in range(4):                  # the dot of the i goes too
            g[y] = [0] * W
        marks(g, rows)
        return g

    def flipped(ch):
        g = cell(code_of(ch))
        used = [y for y in range(H) if any(g[y])]
        top, bot = used[0], used[-1]
        out = [[0] * W for _ in range(H)]
        drop = min(1, H - 1 - bot)          # lower: it hangs below the line
        cols = [x for x in range(W) if any(g[y][x] for y in range(H))]
        left, right = cols[0], cols[-1]
        for y in range(top, bot + 1):       # turned half round: upside down and mirrored
            row = [0] * W
            for x in range(left, right + 1):
                row[left + right - x] = g[y][x]
            out[top + drop + (bot - y)] = row
        return out

    def upper_n():
        g = cell(code_of("N"))
        rows = [g[y] for y in range(1, 11) if y not in (4, 7)]     # ten rows of letter in eight
        out = [[0] * W for _ in range(H)]
        for k, row in enumerate(rows):
            out[3 + k] = row
        marks(out, ["  +#. # ", " #. +#. "])
        return out

    acute = ["", "    +#", "   +#"]
    glyphs = [lower("a", acute), lower("e", acute), lower("i", ["", "   +#", "  +#"]), lower("o", acute),
              lower("u", acute), lower("n", ["", "  +#. #", " #. +#."]), lower("u", ["", "", "  #  #"]),
              flipped("?"), flipped("!"), upper_n()]
    for k, g in enumerate(glyphs):
        store(FIRST + k, g)
    a = (at(0, 3 * H) // 2048) * 2048
    b = (at(255, 4 * H - 1) // 2048 + 1) * 2048
    put(lba + a // 2048, bytes(data[a:b]))
    return glyphs
