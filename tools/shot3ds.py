#!/usr/bin/env python3
"""converts the top-screen dumps the 3DS host writes with shots.txt: shot3ds.py <dir> <out.png>"""
import os, struct, sys
from PIL import Image
d, out = sys.argv[1], sys.argv[2]
names = sorted(n for n in os.listdir(d) if n.startswith("shot") and n.endswith(".raw"))
ims = []
for n in names:
    raw = open(os.path.join(d, n), "rb").read()
    px = struct.unpack("<%dH" % (400 * 240), raw)
    im = Image.new("RGB", (400, 240))
    pix = im.load()
    for x in range(400):
        for y in range(240):
            v = px[x * 240 + 239 - y]
            pix[x, y] = ((v >> 11) << 3, ((v >> 5) & 63) << 2, (v & 31) << 3)
    ims.append(im)
if not ims:
    sys.exit("no shots")
cols = 4
rows = (len(ims) + cols - 1) // cols
sheet = Image.new("RGB", (cols * 400, rows * 240))
for i, im in enumerate(ims):
    sheet.paste(im, ((i % cols) * 400, (i // cols) * 240))
sheet.save(out)
print(names)
