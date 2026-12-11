"""Draws cia/banner.png (256x128) and cia/banner.wav (a short chime) for the CIA."""
import math, struct, sys, wave
from PIL import Image, ImageDraw, ImageFont

out = sys.argv[1]
S = 4
im = Image.new("RGBA", (256 * S, 128 * S), (14, 12, 22, 255))
d = ImageDraw.Draw(im)
d.rounded_rectangle((2 * S, 2 * S, 254 * S - 1, 126 * S - 1), radius=8 * S, outline=(70, 60, 40, 255), width=S)
cx, cy, r = 62 * S, 64 * S, 44 * S
d.ellipse((cx - r, cy - r, cx + r, cy + r), fill=(236, 164, 28, 255), outline=(255, 214, 120, 255), width=2 * S)
d.ellipse((cx - r * 0.62, cy - r * 0.62, cx + r * 0.62, cy + r * 0.62), outline=(250, 196, 84, 255), width=S)
d.ellipse((cx - 13 * S, cy - 13 * S, cx + 13 * S, cy + 13 * S), fill=(250, 240, 220, 255))
d.ellipse((cx - 6 * S, cy - 6 * S, cx + 6 * S, cy + 6 * S), fill=(14, 12, 22, 255))
big = ImageFont.truetype("C:/Windows/Fonts/georgiab.ttf", 21 * S)
small = ImageFont.truetype("C:/Windows/Fonts/georgia.ttf", 12 * S)
d.text((120 * S, 30 * S), "Monster", font=big, fill=(240, 224, 190, 255))
d.text((120 * S, 54 * S), "Rancher 2", font=big, fill=(240, 224, 190, 255))
d.text((121 * S, 84 * S), "3DS port", font=small, fill=(170, 150, 210, 255))
im.resize((256, 128), Image.LANCZOS).save(out + "/banner.png")

rate, notes = 22050, [(659.25, 0.0), (783.99, 0.18), (1046.5, 0.36)]
n = int(rate * 1.6)
pcm = bytearray()
for i in range(n):
    t = i / rate
    v = 0.0
    for f, at in notes:
        if t >= at:
            u = t - at
            v += math.sin(2 * math.pi * f * u) * math.exp(-u * 3.5) * min(1.0, u * 200)
    pcm += struct.pack("<h", int(max(-1.0, min(1.0, v * 0.25)) * 32767))
with wave.open(out + "/banner.wav", "wb") as w:
    w.setnchannels(1); w.setsampwidth(2); w.setframerate(rate); w.writeframes(bytes(pcm))
