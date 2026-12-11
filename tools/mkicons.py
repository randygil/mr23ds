"""The icons of the two test packages: the game's icon with a coloured band and
a word across it, so the three can be told apart on the HOME menu.
mkicons.py <icon.png> <out dir>  ->  icon_prof.png, icon_bench.png"""
import os, sys
from PIL import Image, ImageDraw, ImageFont

GLYPHS = {
    'P': ["####", "#  #", "####", "#   ", "#   "], 'R': ["### ", "#  #", "### ", "# # ", "#  #"],
    'O': [" ## ", "#  #", "#  #", "#  #", " ## "], 'F': ["####", "#   ", "### ", "#   ", "#   "],
    'B': ["### ", "#  #", "### ", "#  #", "### "], 'E': ["####", "#   ", "### ", "#   ", "####"],
    'N': ["#  #", "## #", "# ##", "#  #", "#  #"], 'C': [" ###", "#   ", "#   ", "#   ", " ###"],
    'H': ["#  #", "#  #", "####", "#  #", "#  #"],
}


def make(src, dst, word, colour):
    im = Image.open(src).convert("RGB")
    w, h = im.size
    d = ImageDraw.Draw(im)
    k = 2                                   # each dot of a letter is 2x2
    band = 5 * k + 6
    d.rectangle([0, h - band, w - 1, h - 1], fill=colour)
    d.rectangle([0, h - band, w - 1, h - band], fill=(255, 255, 255))
    d.rectangle([0, 0, w - 1, 2], fill=colour)
    width = len(word) * 5 * k - k
    x = (w - width) // 2
    y = h - band + 4
    for ch in word:
        for j, row in enumerate(GLYPHS[ch]):
            for i, c in enumerate(row):
                if c == '#':
                    d.rectangle([x + i * k, y + j * k, x + i * k + k - 1, y + j * k + k - 1], fill=(255, 255, 255))
        x += 5 * k
    im.save(dst)


src, out = sys.argv[1], sys.argv[2]
make(src, os.path.join(out, "icon_prof.png"), "PROF", (200, 40, 40))
make(src, os.path.join(out, "icon_bench.png"), "BENCH", (40, 90, 200))
