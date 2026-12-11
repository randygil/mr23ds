"""The icon and the HOME banner of the CIA, drawn with the title screen of your own disc.

The repository has a plain icon and banner (cia/icon.smdh, cia/banner.bnr). The
builder replaces their pictures with the game's title art, which it reads from
the disc image: nothing of it is stored here.

The title screen is file 4 of MF2_DATA.IMG, TIM images one after another: the
background in two (256 + 64 columns) and the logo cut in pieces, which the game
puts together with the quads listed in LOGO.
"""
import struct

# x, y on the screen (as the game draws them, centre at 0,0), u, v, width, height in the logo's image
LOGO = [(-144, -132, 56, 104, 8, 24), (-144, -108, 64, 104, 8, 24), (-136, -140, 0, 0, 72, 96),
        (-64, -148, 72, 0, 56, 128), (-8, -148, 0, 96, 56, 128), (48, -132, 56, 128, 8, 96),
        (56, -140, 64, 128, 56, 96), (111, -140, 0, 224, 24, 24), (111, -116, 24, 224, 24, 24),
        (111, -92, 48, 224, 24, 24), (111, -68, 72, 224, 24, 24)]
LOGO_AT = (160, 164)        # where 0,0 is on the 320x240 screen once the logo has come down
TITLE_FILE = 4


def tims(d):
    """the 8-bit TIM images of a file: [(width, height, rows of palette indices, palette of (r, g, b, a))]"""
    out = []
    o = 0
    while o + 8 <= len(d):
        magic, flags = struct.unpack_from("<II", d, o)
        if magic != 0x10:
            break
        p = o + 8
        pal = None
        if flags & 8:
            ln, _, _, cw, ch = struct.unpack_from("<IHHHH", d, p)
            pal = [((c & 31) << 3 | (c & 31) >> 2, (c >> 5 & 31) << 3 | (c >> 5 & 31) >> 2, (c >> 10 & 31) << 3 | (c >> 10 & 31) >> 2,
                    0 if c == 0 else 255) for c in struct.unpack_from("<%dH" % (cw * ch), d, p + 12)]
            p += ln
        ln, _, _, w, h = struct.unpack_from("<IHHHH", d, p)
        if flags & 3 == 1 and pal:
            out.append((w * 2, h, d[p + 12:p + 12 + w * 2 * h], pal))
        else:
            out.append(None)
        o = p + ln
    return out


def title(disc):
    """the title screen, 320x240: rows of (r, g, b, a) tuples; None when the disc does not have it as expected"""
    from iso import Iso
    iso = Iso(disc)
    try:
        files = {p.upper(): (l, s) for p, l, s in iso.walk()}
        obj = iso.read(*files["DATA/MF2_DATA.OBJ"])
        sec, x = struct.unpack_from("<II", obj, 8 * TITLE_FILE)
        t = tims(iso.read(files["DATA/MF2_DATA.OBJ"][0] + sec, x & 0xFFFFFF))
    finally:
        iso.f.close()
    if len(t) < 3 or not all(t[:3]) or (t[0][0], t[1][0], t[2][0], t[2][1]) != (256, 64, 128, 256) or t[0][1] < 240 or t[1][1] < 240:
        return None
    img = []
    for y in range(240):
        row = [t[0][3][i] for i in t[0][2][y * 256:y * 256 + 256]] + [t[1][3][i] for i in t[1][2][y * 64:y * 64 + 64]]
        img.append([(r, g, b, 255) for r, g, b, a in row])
    w, h, pix, pal = t[2]
    for x, y, u, v, pw, ph in LOGO:
        for j in range(ph):
            sy = y + j + LOGO_AT[1]
            if not 0 <= sy < 240:
                continue
            for i in range(pw):
                c = pal[pix[(v + j) * w + u + i]]
                sx = x + i + LOGO_AT[0]
                if c[3] and 0 <= sx < 320:
                    img[sy][sx] = c
    return img


def scale(img, x0, y0, w, h, ow, oh):
    """the rectangle x0, y0, w, h of img as ow x oh, each pixel the mean of what it covers"""
    out = []
    for oy in range(oh):
        ya, yb = y0 + oy * h / oh, y0 + (oy + 1) * h / oh
        row = []
        for ox in range(ow):
            xa, xb = x0 + ox * w / ow, x0 + (ox + 1) * w / ow
            acc = [0.0, 0.0, 0.0, 0.0]
            y = int(ya)
            while y < yb:
                wy = min(yb, y + 1) - max(ya, y)
                x = int(xa)
                while x < xb:
                    k = wy * (min(xb, x + 1) - max(xa, x))
                    p = img[min(max(y, 0), len(img) - 1)][min(max(x, 0), len(img[0]) - 1)]
                    acc[0] += p[0] * k
                    acc[1] += p[1] * k
                    acc[2] += p[2] * k
                    acc[3] += k
                    x += 1
                y += 1
            row.append((int(acc[0] / acc[3] + 0.5), int(acc[1] / acc[3] + 0.5), int(acc[2] / acc[3] + 0.5), 255))
        out.append(row)
    return out


def rounded(img, r):
    """the corners cut round, with a soft edge"""
    h, w = len(img), len(img[0])
    for y in range(h):
        for x in range(w):
            cx = r - 0.5 if x < r else w - r - 0.5 if x >= w - r else None
            cy = r - 0.5 if y < r else h - r - 0.5 if y >= h - r else None
            if cx is None or cy is None:
                continue
            d = ((x - cx) ** 2 + (y - cy) ** 2) ** 0.5
            a = min(1.0, max(0.0, r - d))
            p = img[y][x]
            img[y][x] = (p[0], p[1], p[2], int(255 * a))
    return img


def _morton(w, h):
    order = []
    for ty in range(0, h, 8):
        for tx in range(0, w, 8):
            for i in range(64):
                x = (i & 1) | (i >> 1 & 2) | (i >> 2 & 4)
                y = (i >> 1 & 1) | (i >> 2 & 2) | (i >> 3 & 4)
                order.append((tx + x, ty + y))
    return order


def rgb565(img):
    return b"".join(struct.pack("<H", (p[0] >> 3) << 11 | (p[1] >> 2) << 5 | p[2] >> 3)
                    for p in (img[y][x] for x, y in _morton(len(img[0]), len(img))))


def rgba4444(img):
    return b"".join(struct.pack("<H", (p[0] >> 4) << 12 | (p[1] >> 4) << 8 | (p[2] >> 4) << 4 | p[3] >> 4)
                    for p in (img[y][x] for x, y in _morton(len(img[0]), len(img))))


def unlz11(c):
    n = c[1] | c[2] << 8 | c[3] << 16
    o = bytearray()
    p = 4
    while len(o) < n:
        fl = c[p]
        p += 1
        for b in range(8):
            if len(o) >= n:
                break
            if fl & (0x80 >> b):
                t = c[p] >> 4
                if t == 0:
                    ln, ds, p = ((c[p] & 15) << 4 | c[p + 1] >> 4) + 0x11, ((c[p + 1] & 15) << 8 | c[p + 2]) + 1, p + 3
                elif t == 1:
                    ln, ds, p = ((c[p] & 15) << 12 | c[p + 1] << 4 | c[p + 2] >> 4) + 0x111, ((c[p + 2] & 15) << 8 | c[p + 3]) + 1, p + 4
                else:
                    ln, ds, p = t + 1, ((c[p] & 15) << 8 | c[p + 1]) + 1, p + 2
                for _ in range(ln):
                    o.append(o[-ds])
            else:
                o.append(c[p])
                p += 1
    return bytes(o)


def lz11(d):
    """LZ11 with a simple search: the last place the next three bytes were seen"""
    out = bytearray([0x11, len(d) & 255, len(d) >> 8 & 255, len(d) >> 16 & 255])
    last = {}
    i = 0
    n = len(d)
    while i < n:
        flag_at = len(out)
        out.append(0)
        for b in range(8):
            if i >= n:
                break
            k = d[i:i + 3]
            j = last.get(k, -1)
            ln = 0
            if len(k) == 3 and j >= 0 and i - j <= 0x1000:
                ln = 3
                while ln < 0x110 and i + ln < n and d[j + ln] == d[i + ln]:
                    ln += 1
            if ln >= 3:
                ds = i - j - 1
                if ln <= 0x10:
                    out += bytes([(ln - 1) << 4 | ds >> 8, ds & 255])
                else:
                    v = ln - 0x11
                    out += bytes([v >> 4, (v & 15) << 4 | ds >> 8, ds & 255])
                out[flag_at] |= 0x80 >> b
            else:
                ln = 1
                out.append(d[i])
            for q in range(i, min(i + ln, n - 2)):
                last[d[q:q + 3]] = q
            i += ln
    out += bytes(-len(out) % 4)
    return bytes(out)


def make(disc, smdh_in, banner_in, smdh_out, banner_out):
    """writes the icon and the banner with the title art; False when the disc does not have it as expected"""
    t = title(disc)
    if t is None:
        return False
    # the icon: the logo's eye and its 2 over the town
    s = bytearray(open(smdh_in, "rb").read())
    if s[:4] != b"SMDH" or len(s) != 0x36C0:
        return False
    big = scale(t, 166, 14, 132, 132, 48, 48)
    small = scale(t, 166, 14, 132, 132, 24, 24)
    s[0x2040:0x24C0] = rgb565(small)
    s[0x24C0:0x36C0] = rgb565(big)
    # the banner: the top of the title screen, two to one
    b = open(banner_in, "rb").read()
    cg, cw = struct.unpack_from("<I", b, 8)[0], struct.unpack_from("<I", b, 0x84)[0]
    if b[:4] != b"CBMD" or b[cg] != 0x11:
        return False
    g = bytearray(unlz11(b[cg:cw]))
    tex = rgba4444(rounded(scale(t, 0, 2, 320, 160, 256, 128), 10))
    if g[:4] != b"CGFX" or len(g) < len(tex):
        return False
    g[-len(tex):] = tex
    c = lz11(bytes(g))
    if unlz11(c) != bytes(g):
        return False
    head = bytearray(b[:cg])
    struct.pack_into("<I", head, 0x84, cg + len(c))
    with open(smdh_out, "wb") as f:
        f.write(s)
    with open(banner_out, "wb") as f:
        f.write(bytes(head) + c + b[cw:])
    return True
