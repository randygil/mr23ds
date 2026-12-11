"""The steps of the builder: from the image of your own disc to the files for the SD card.

Nothing of the game is in this program. It reads the disc image, translates its
code to C (tools/recomp.py), compiles it with devkitARM and packs the CIA. The
compiler comes from devkitPro's own package server the first time.
"""
import argparse  # noqa: F401  (the tools run inside this program when it is frozen)
import collections  # noqa: F401
import concurrent.futures
import glob  # noqa: F401
import gzip
import hashlib
import io
import os
import re  # noqa: F401
import runpy
import shutil
import subprocess
import sys
import tarfile
import threading
import urllib.request
import zlib  # noqa: F401

FROZEN = getattr(sys, "frozen", False)
ROOT = sys._MEIPASS if FROZEN else os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TOOLS = os.path.join(ROOT, "tools")
sys.path.insert(0, TOOLS)

EXE_NAME = "SLUS_009.17"
EXE_SHA1 = "8131586feafd57a4e489ee500af863b4576eb891"
DKP = "https://pkg.devkitpro.org/packages"
# (folder of the repository, its database, the package)
PACKAGES = [("windows/x86_64/", "dkp-windows", "devkitarm-gcc"),
            ("windows/x86_64/", "dkp-windows", "devkitarm-binutils"),
            ("", "dkp-libs", "devkitarm-newlib"),
            ("", "dkp-libs", "devkitarm-crtls"),
            ("", "dkp-libs", "libctru"),
            ("", "dkp-libs", "citro3d")]
# parts of the compiler a C program for the 3DS never uses
SKIP = ("cc1plus", "cc1obj", "lto1", "lto-dump", "/share/doc/", "/share/man/", "/share/info/", "/include/c++/",
        "libstdc++", "libsupc++", "-gdb", "/thumb/", "g++", "c++.exe", "gfortran", "/examples/")
NOWIN = 0x08000000 if os.name == "nt" else 0
STEPS = ["disc", "toolchain", "recomp", "compile", "cia", "patches", "copy"]


class Stop(Exception):
    """a step failed in a way the person can act on; the text is what to tell them"""


class Cancelled(Exception):
    pass


def default_work():
    base = os.environ.get("LOCALAPPDATA") or os.path.expanduser("~")
    try:
        base.encode("ascii")
    except UnicodeEncodeError:        # the compiler does not open paths outside ASCII
        base = os.environ.get("ProgramData", "C:\\")
    return os.path.join(base, "mr23ds")


def bin_of(path):
    """the .bin of an image given as .bin or .cue"""
    if path.lower().endswith(".cue"):
        for line in open(path, encoding="latin-1"):
            t = line.strip()
            if t.upper().startswith("FILE"):
                name = t.split('"')[1] if '"' in t else t.split()[1]
                return os.path.join(os.path.dirname(path), name)
        raise Stop("cue_nofile")
    return path


def check_disc(path):
    """the image is the US disc: returns (bin, executable bytes)"""
    from iso import Iso
    b = bin_of(path)
    if not os.path.isfile(b):
        raise Stop("disc_missing")
    with open(b, "rb") as f:
        head = f.read(16)
    if os.path.getsize(b) % 2352 or head[:12] != b"\x00" + b"\xff" * 10 + b"\x00":
        raise Stop("disc_notraw")
    iso = Iso(b)
    try:
        files = {p.upper(): (l, s) for p, l, s in iso.walk()}
        exe = iso.read(*files[EXE_NAME]) if EXE_NAME in files else b""
    except Exception:
        raise Stop("disc_notraw")
    finally:
        iso.f.close()
    if hashlib.sha1(exe).hexdigest() != EXE_SHA1:
        raise Stop("disc_other")
    return b, exe


class Builder:
    """say(text) gets the log, at(step, fraction or None) the progress"""

    def __init__(self, say=print, at=lambda step, frac: None, work=None):
        self.say, self.at = say, at
        self.work = work or default_work()
        self.tc = os.path.join(self.work, "toolchain")
        self.cancel = threading.Event()
        self.procs = set()
        self.lock = threading.Lock()

    # ---- helpers
    def check(self):
        if self.cancel.is_set():
            raise Cancelled()

    def stop(self):
        self.cancel.set()
        with self.lock:
            for p in list(self.procs):
                try:
                    p.kill()
                except OSError:
                    pass

    def env(self):
        e = dict(os.environ)
        tmp = os.path.join(self.work, "tmp")
        os.makedirs(tmp, exist_ok=True)
        e.update(TMP=tmp, TEMP=tmp, TMPDIR=tmp, DEVKITPRO=self.tc, DEVKITARM=os.path.join(self.tc, "devkitARM"))
        e["PATH"] = os.path.join(self.tc, "devkitARM", "bin") + os.pathsep + e.get("PATH", "")
        return e

    def run(self, cmd, cwd=None, quiet=False, name=None):
        """runs a program; returns its output, raises Stop with its last lines when it fails"""
        self.check()
        p = subprocess.Popen(cmd, cwd=cwd, env=self.env(), stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                             stdin=subprocess.DEVNULL, creationflags=NOWIN)
        with self.lock:
            self.procs.add(p)
        out = p.communicate()[0].decode("utf-8", "replace")
        with self.lock:
            self.procs.discard(p)
        self.check()
        if p.returncode:
            self.say(out[-3000:])
            raise Stop("tool_failed:" + (name or os.path.basename(cmd[0])))
        if not quiet and out.strip():
            self.say(out.rstrip()[-1500:])
        return out

    def tool(self, name, *args, cwd=None, quiet=False):
        script = os.path.join(TOOLS, name)
        cmd = [sys.executable, "--tool", script] if FROZEN else [sys.executable, script]
        return self.run(cmd + list(args), cwd=cwd, quiet=quiet, name=name)

    # ---- the compiler
    def gcc(self):
        return os.path.join(self.tc, "devkitARM", "bin", "arm-none-eabi-gcc.exe" if os.name == "nt" else "arm-none-eabi-gcc")

    def have_toolchain(self):
        return (os.path.isfile(os.path.join(self.tc, "installed.txt")) and os.path.isfile(self.gcc())
                and os.path.isfile(os.path.join(self.tc, "libctru", "lib", "libctru.a")))

    def fetch(self, url, to=None, frac=None):
        self.check()
        req = urllib.request.Request(url, headers={"User-Agent": "mr23ds-builder"})
        try:
            with urllib.request.urlopen(req, timeout=60) as r:
                total = int(r.headers.get("Content-Length") or 0)
                buf = io.BytesIO() if to is None else open(to + ".part", "wb")
                got = 0
                while True:
                    self.check()
                    d = r.read(1 << 16)
                    if not d:
                        break
                    buf.write(d)
                    got += len(d)
                    if frac and total:
                        frac(got / total)
                if to is None:
                    return buf.getvalue()
                buf.close()
                os.replace(to + ".part", to)
        except Cancelled:
            raise
        except Exception as e:
            self.say(str(e))
            raise Stop("download_failed:" + url)

    def toolchain(self):
        if self.have_toolchain():
            self.say("toolchain: " + self.tc)
            return
        import zstandard
        pk = os.path.join(self.work, "packages")
        os.makedirs(pk, exist_ok=True)
        dbs = {}
        want = []
        for folder, db, name in PACKAGES:
            if db not in dbs:
                raw = gzip.decompress(self.fetch("%s/%s%s.db" % (DKP, folder, db)))
                info = {}
                with tarfile.open(fileobj=io.BytesIO(raw)) as t:
                    for m in t:
                        if m.name.endswith("/desc"):
                            f = [b.split("\n") for b in t.extractfile(m).read().decode().split("\n\n") if b.strip()]
                            d = {b[0]: b[1:] for b in f}
                            info[d["%NAME%"][0]] = (d["%FILENAME%"][0], d["%SHA256SUM%"][0], int(d["%CSIZE%"][0]))
                dbs[db] = info
            if name not in dbs[db]:
                raise Stop("download_failed:" + name)
            want.append((folder,) + dbs[db][name])
        total = sum(w[3] for w in want)
        done = 0
        if os.path.isdir(self.tc):
            shutil.rmtree(self.tc, ignore_errors=True)
        for folder, fn, sha, size in want:
            path = os.path.join(pk, fn)
            if not (os.path.isfile(path) and sha256(path) == sha):
                self.say("%s (%.1f MB)" % (fn, size / 1e6))
                self.fetch("%s/%s%s" % (DKP, folder, fn), path, lambda f, d=done, s=size: self.at("toolchain", 0.9 * (d + f * s) / total))
                if sha256(path) != sha:
                    os.remove(path)
                    raise Stop("download_failed:" + fn)
            done += size
            self.at("toolchain", 0.9 * done / total)
        for i, (folder, fn, sha, size) in enumerate(want):
            self.say("-> " + fn)
            self.unpack(os.path.join(pk, fn), zstandard)
            self.at("toolchain", 0.9 + 0.1 * (i + 1) / len(want))
        if not os.path.isfile(self.gcc()):
            raise Stop("download_failed:devkitARM")
        with open(os.path.join(self.tc, "installed.txt"), "w") as f:
            f.write("\n".join(w[1] for w in want) + "\n")
        shutil.rmtree(pk, ignore_errors=True)

    def unpack(self, path, zstandard):
        """a pacman package: what is under opt/devkitpro goes to the toolchain folder"""
        links = []
        with open(path, "rb") as f, zstandard.ZstdDecompressor().stream_reader(f) as z, tarfile.open(fileobj=z, mode="r|") as t:
            for m in t:
                self.check()
                n = m.name.replace("\\", "/")
                if not n.startswith("opt/devkitpro/") or ".." in n.split("/") or any(s in n for s in SKIP):
                    continue
                dst = os.path.join(self.tc, *n.split("/")[2:])
                if m.isdir():
                    os.makedirs(dst, exist_ok=True)
                elif m.isfile():
                    os.makedirs(os.path.dirname(dst), exist_ok=True)
                    with open(dst, "wb") as o:
                        shutil.copyfileobj(t.extractfile(m), o, 1 << 20)
                elif m.islnk() or m.issym():
                    ln = m.linkname.replace("\\", "/")
                    src = ln if m.islnk() else os.path.normpath(os.path.join(os.path.dirname(n), ln)).replace("\\", "/")
                    if src.startswith("opt/devkitpro/") and ".." not in src.split("/"):
                        links.append((os.path.join(self.tc, *src.split("/")[2:]), dst))
        for src, dst in links:
            if os.path.isfile(src):
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                shutil.copyfile(src, dst)

    # ---- the game's code
    def recomp(self, disc, exe):
        b = os.path.join(self.work, "build")
        gen = os.path.join(b, "gen")
        os.makedirs(b, exist_ok=True)
        key = EXE_SHA1 + " " + stamp([TOOLS])
        mark = os.path.join(gen, "done.txt")
        if os.path.isfile(mark) and open(mark).read() == key:
            self.say("gen: " + gen)
            return gen
        shutil.rmtree(gen, ignore_errors=True)
        with open(os.path.join(b, EXE_NAME), "wb") as f:
            f.write(exe)
        self.at("recomp", None)
        args = self.tool("mr2_overlays.py", disc, "ovl", cwd=b, quiet=True)
        args = [l for l in args.splitlines() if l.startswith("--overlay")][-1].split()
        self.tool("recomp.py", "--exe", EXE_NAME, "--out", "gen",
                  "--seeds", os.path.join(TOOLS, "mr2_seeds.txt"), "--seeds", os.path.join(TOOLS, "mr2_extra_seeds.txt"),
                  "--hints", os.path.join(TOOLS, "mr2_hints.txt"), *args, cwd=b)
        with open(mark, "w") as f:
            f.write(key)
        return gen

    def compile(self, gen):
        obj = os.path.join(self.work, "build", "obj")
        os.makedirs(obj, exist_ok=True)
        cc = self.gcc()
        arch = ["-march=armv6k", "-mtune=mpcore", "-mfloat-abi=hard", "-mtp=soft", "-marm"]
        base = arch + ["-O2", "-std=gnu11", "-mword-relocations", "-ffunction-sections", "-fomit-frame-pointer",
                       "-fno-strict-aliasing", "-I" + os.path.join(ROOT, "runtime", "include")]
        rt = base + ["-D__3DS__", "-DRT_FAST_NO_DITHER=1", "-DRT_RELEASE", "-I" + os.path.join(self.tc, "libctru", "include"), "-w"]
        jobs = []
        for s in sorted(os.listdir(os.path.join(ROOT, "runtime", "src"))):
            if s.endswith(".c"):
                jobs.append((os.path.join(ROOT, "runtime", "src", s), os.path.join(obj, "rt_" + s[:-2] + ".o"), rt))
        for s in sorted(os.listdir(gen)):
            if s.endswith(".c"):
                jobs.append((os.path.join(gen, s), os.path.join(obj, "gen_" + s[:-2] + ".o"), base + ["-w"]))
        for s in ("host_3ds", "hw3ds"):
            jobs.append((os.path.join(ROOT, "runtime", "host", s + ".c"), os.path.join(obj, s + ".o"), rt))
        # the vertex shader, already assembled (runtime/host/psx.v.pica -> psx.shbin)
        sh = os.path.join(obj, "psx_shbin.s")
        text = ('.section .rodata.psx_shbin, "a"\n.balign 4\n.global psx_shbin\npsx_shbin:\n.incbin "%s"\n'
                '.global psx_shbin_end\npsx_shbin_end:\n.balign 4\n.global psx_shbin_size\npsx_shbin_size:\n'
                '.int psx_shbin_end - psx_shbin\n' % os.path.join(ROOT, "runtime", "host", "psx.shbin").replace("\\", "/"))
        if not os.path.isfile(sh) or open(sh).read() != text:
            with open(sh, "w") as f:
                f.write(text)
        jobs.append((sh, os.path.join(obj, "psx_shbin.o"), arch))
        newest = stamp([os.path.join(ROOT, "runtime"), os.path.join(ROOT, "assets")], raw=True)
        todo = [j for j in jobs if not (os.path.isfile(j[1]) and os.path.getmtime(j[1]) > max(newest, os.path.getmtime(j[0])))]
        self.say("compile: %d of %d files" % (len(todo), len(jobs)))
        done = [0]
        self.at("compile", 0.0)

        def one(j):
            src, o, flags = j
            if src.startswith(ROOT + os.sep):       # as the Makefile names them: the path is in the program's messages
                src = src[len(ROOT) + 1:].replace(os.sep, "/")
            self.run([cc] + flags + ["-c", src, "-o", o], cwd=ROOT, quiet=True)
            with self.lock:
                done[0] += 1
                self.at("compile", 0.95 * done[0] / max(1, len(todo)))

        with concurrent.futures.ThreadPoolExecutor(max(1, (os.cpu_count() or 2))) as ex:
            fs = [ex.submit(one, j) for j in todo]
            err = None
            for f in concurrent.futures.as_completed(fs):
                e = f.exception()
                if e and not err:
                    err = e
                    self.cancel.set()
            if err:
                if not isinstance(err, Cancelled):
                    self.cancel.clear()
                raise err
        elf = os.path.join(self.work, "build", "mr2.elf")
        rsp = os.path.join(obj, "link.rsp")
        with open(rsp, "w") as f:
            f.write("\n".join('"%s"' % j[1].replace("\\", "/") for j in jobs))
        self.run([cc, "-specs=3dsx.specs", "-g"] + arch + ["-Wl,--gc-sections", "-L" + os.path.join(self.tc, "libctru", "lib"),
                 "-o", elf, "@" + rsp, "-lcitro3d", "-lctru", "-lm"], cwd=ROOT, quiet=True)
        self.at("compile", 1.0)
        return elf

    def cia(self, elf, out, disc):
        mk = os.path.join(ROOT, "bin", "makerom.exe")
        if not os.path.isfile(mk):
            mk = os.path.join(TOOLS, "bin", "makerom.exe")
        c = os.path.join(ROOT, "cia")
        os.makedirs(os.path.dirname(out), exist_ok=True)
        icon, banner = os.path.join(c, "icon.smdh"), os.path.join(c, "banner.bnr")
        # the title screen of the disc on the icon and the HOME banner; the plain ones if it is not where expected
        import art
        b = os.path.join(self.work, "build")
        try:
            if art.make(disc, icon, banner, os.path.join(b, "icon.smdh"), os.path.join(b, "banner.bnr")):
                icon, banner = os.path.join(b, "icon.smdh"), os.path.join(b, "banner.bnr")
        except Exception as e:
            self.say("art: " + repr(e))
        self.run([mk, "-f", "cia", "-o", out, "-elf", elf, "-rsf", os.path.join(c, "app.rsf"), "-icon", icon,
                  "-banner", banner, "-exefslogo", "-target", "t"], quiet=True)
        if not os.path.isfile(out):
            raise Stop("tool_failed:makerom")

    def copy(self, src, dst, step):
        if os.path.isfile(dst) and os.path.getsize(dst) == os.path.getsize(src):
            return
        total = os.path.getsize(src)
        got = 0
        with open(src, "rb") as i, open(dst + ".part", "wb") as o:
            while True:
                self.check()
                d = i.read(1 << 22)
                if not d:
                    break
                o.write(d)
                got += len(d)
                self.at(step, got / total)
        os.replace(dst + ".part", dst)

    # ---- everything
    def build(self, disc, out, dx=None, spanish=True, copy_disc=True):
        """the files for the SD card, under <out> as they go on the card"""
        disc, out, dx = os.path.abspath(disc), os.path.abspath(out), os.path.abspath(dx) if dx else None
        try:
            return self._build(disc, out, dx, spanish, copy_disc)
        finally:
            for r, _, fs in os.walk(out) if os.path.isdir(out) else ():
                for f in fs:
                    if f.endswith(".part"):
                        os.remove(os.path.join(r, f))

    def _build(self, disc, out, dx, spanish, copy_disc):
        try:
            (self.work + out).encode("ascii")
        except UnicodeEncodeError:
            raise Stop("path_ascii")
        self.at("disc", None)
        b, exe = check_disc(disc)
        self.at("disc", 1.0)
        self.at("toolchain", None)
        self.toolchain()
        self.at("toolchain", 1.0)
        gen = self.recomp(b, exe)
        self.at("recomp", 1.0)
        elf = self.compile(gen)
        self.at("cia", None)
        data = os.path.join(out, "3ds", "mr2")
        os.makedirs(data, exist_ok=True)
        self.cia(elf, os.path.join(out, "cias", "mr2.cia"), b)
        self.at("cia", 1.0)
        self.at("patches", None)
        made = ["cias/mr2.cia"]
        if spanish:
            self.tool("mr2patch.py", "build", b, os.path.join(ROOT, "lang", "es"), os.path.join(data, "lang.pat"), quiet=True)
            made.append("3ds/mr2/lang.pat")
        if dx:
            self.tool("mkdxpat.py", dx, b, os.path.join(data, "dxmon.pat"), quiet=True)
            made.append("3ds/mr2/dxmon.pat")
        self.at("patches", 1.0)
        if copy_disc:
            self.at("copy", 0.0)
            self.copy(b, os.path.join(data, "Monster Rancher 2.bin"), "copy")
            with open(os.path.join(data, "Monster Rancher 2.cue"), "w", newline="\r\n") as f:
                f.write('FILE "Monster Rancher 2.bin" BINARY\n  TRACK 01 MODE2/2352\n    INDEX 01 00:00:00\n')
            made += ["3ds/mr2/Monster Rancher 2.bin", "3ds/mr2/Monster Rancher 2.cue"]
            self.at("copy", 1.0)
        return made


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for d in iter(lambda: f.read(1 << 20), b""):
            h.update(d)
    return h.hexdigest()


def stamp(dirs, raw=False):
    """the newest change under the folders"""
    t = 0
    for d in dirs:
        for r, ds, fs in os.walk(d):
            ds[:] = [x for x in ds if x != "__pycache__"]
            for f in fs:
                t = max(t, os.path.getmtime(os.path.join(r, f)))
    return t if raw else "%d" % t


def run_tool(argv):
    """--tool <script> args...: one of the scripts in tools/, inside this program"""
    sys.argv = argv
    sys.path.insert(0, os.path.dirname(argv[0]))
    for s in (sys.stdout, sys.stderr):
        if s and hasattr(s, "reconfigure"):
            s.reconfigure(encoding="utf-8", errors="replace")
    runpy.run_path(argv[0], run_name="__main__")
