#!/usr/bin/env python3
"""Packs the builder as a Windows program that needs no Python: dist/mr2builder/.

    pip install pyinstaller zstandard
    python builder/package.py

makerom.exe (3DSGuy/Project_CTR, MIT) has to be in tools/bin; it goes into the package.
"""
import os
import sys

import PyInstaller.__main__

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TOOLS = ["recomp.py", "mr2_overlays.py", "iso.py", "mr2patch.py", "mr2text.py", "mr2scene.py", "mr2font.py", "mr2labels.py",
         "mkdxpat.py", "dxzip.py", "mr2_seeds.txt", "mr2_extra_seeds.txt", "mr2_hints.txt", "mr2_modules.txt"]


def main():
    mk = os.path.join(ROOT, "tools", "bin", "makerom.exe")
    if not os.path.isfile(mk):
        sys.exit("tools/bin/makerom.exe is missing: https://github.com/3DSGuy/Project_CTR/releases")
    data = [(mk, "bin"), (os.path.join(ROOT, "builder", "THIRD_PARTY.txt"), "."), (os.path.join(ROOT, "LICENSE"), ".")]
    data += [(os.path.join(ROOT, "tools", t), "tools") for t in TOOLS]
    for d in ("runtime/src", "runtime/include", "runtime/host", "assets", "lang/es"):
        data.append((os.path.join(ROOT, *d.split("/")), d))
    for f in ("app.rsf", "icon.smdh", "banner.bnr"):
        data.append((os.path.join(ROOT, "cia", f), "cia"))
    args = [os.path.join(ROOT, "builder", "mr2builder.py"), "--name", "mr2builder", "--windowed", "--noconfirm", "--clean",
            "--distpath", os.path.join(ROOT, "dist"), "--workpath", os.path.join(ROOT, "build", "pyi"),
            "--specpath", os.path.join(ROOT, "build", "pyi"), "--paths", os.path.join(ROOT, "builder"),
            "--hidden-import", "zstandard", "--icon", os.path.join(ROOT, "builder", "icon.ico")]
    for src, dst in data:
        if os.path.exists(src):
            args += ["--add-data", src + os.pathsep + dst]
    PyInstaller.__main__.run(args)


main()
