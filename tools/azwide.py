#!/usr/bin/env python3
"""Runs the 3DS build in Azahar with the wide picture and the game's own save,
and turns its screenshots into build/azwide.png (a sheet) and crops.

   azwide.py <seconds> <save> [flag ...]     flags: extra empty <flag>.txt files on the card

Azahar is put on its software renderer for the run (the only one whose frames
read back right) and on what it had afterwards; the card's own save and the
test files are restored and removed too."""
import os
import shutil
import struct
import subprocess
import sys
import time

from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
AZ = os.path.join(os.environ["APPDATA"], "Azahar")
SD = os.path.join(AZ, "sdmc", "3ds")
INI = os.path.join(AZ, "config", "qt-config.ini")
EXE = r"C:\Program Files\Azahar\azahar.exe"
SOFT = (("graphics_api\\default=true", "graphics_api\\default=false"), ("graphics_api=1", "graphics_api=0"))


def ini(soft):
    s = open(INI, encoding="utf-8", newline="").read()
    for a, b in SOFT:
        s = s.replace(a, b) if soft else s.replace(b, a)
    open(INI, "w", encoding="utf-8", newline="").write(s)


def load(path):
    px = struct.unpack("<%dH" % (400 * 240), open(path, "rb").read())
    im = Image.new("RGB", (400, 240))
    p = im.load()
    for x in range(400):
        for y in range(240):
            v = px[x * 240 + 239 - y]
            p[x, y] = ((v >> 11) << 3, ((v >> 5) & 63) << 2, (v & 31) << 3)
    return im


def main():
    secs, save, flags = int(sys.argv[1]), sys.argv[2], sys.argv[3:]
    d = os.path.join(SD, "mr2")
    made = ["wide.txt", "shots.txt", "vclock.txt", "autoinput.txt", "lang.pat"] + [f + ".txt" for f in flags]
    keep = os.path.join(ROOT, "build", "azahar_carda_keep.sav")
    shutil.copy(os.path.join(d, "carda.sav"), keep)
    try:
        shutil.copy(save, os.path.join(d, "carda.sav"))
        shutil.copy(os.path.join(ROOT, "build", "release", "lang.pat"), os.path.join(d, "lang.pat"))
        for f in made:
            if f.endswith(".txt") and f != "autoinput.txt":
                open(os.path.join(d, f), "w").write("1\n")
        ev = "400:start+20 800:start+20 1010:x 1300:x 1600:x 1900:x 2200:x 2900:down 2930:down 2990:x 3600:x".split()
        out = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "inp.py")] + ev, capture_output=True, text=True).stdout
        if os.environ.get("AZ_EVENTS"):         # the script as it goes in autoinput.txt, instead
            out = os.environ["AZ_EVENTS"]
        if os.environ.get("AZ_NARROW"):
            os.remove(os.path.join(d, "wide.txt"))
        open(os.path.join(d, "autoinput.txt"), "w").write(out)
        for f in os.listdir(d):
            if f.startswith("shot") and f.endswith(".raw"):
                os.remove(os.path.join(d, f))
        shutil.copy(os.path.join(ROOT, "build", "3ds", "mr2.3dsx"), os.path.join(SD, "mr2.3dsx"))
        ini(True)
        p = subprocess.Popen([EXE, "-w", os.path.join(SD, "mr2.3dsx")], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(secs)
        subprocess.run(["taskkill", "/IM", "azahar.exe", "/F"], capture_output=True)
        p.wait()
        shutil.copy(os.path.join(d, "log.txt"), os.path.join(ROOT, "build", "azahar_log.txt"))
        shots = sorted(f for f in os.listdir(d) if f.startswith("shot") and f.endswith(".raw"))
        ims = [load(os.path.join(d, f)) for f in shots]
        tag = "_".join(flags) or "snap"
        if ims:
            sheet = Image.new("RGB", (1600, 240 * ((len(ims) + 3) // 4)))
            for i, im in enumerate(ims):
                sheet.paste(im, ((i % 4) * 400, (i // 4) * 240))
            sheet.save(os.path.join(ROOT, "build", "azwide_%s.png" % tag))
            for i, im in enumerate(ims):
                im.save(os.path.join(ROOT, "build", "azwide_%s_%02d.png" % (tag, i + 1)))
        print(len(ims), "shots")
    finally:
        ini(False)
        shutil.copy(keep, os.path.join(d, "carda.sav"))
        os.remove(keep)
        for f in made:
            try:
                os.remove(os.path.join(d, f))
            except OSError:
                pass
        for f in os.listdir(d):
            if f.startswith("shot") and f.endswith(".raw"):
                os.remove(os.path.join(d, f))


main()
