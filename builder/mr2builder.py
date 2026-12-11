#!/usr/bin/env python3
"""Monster Rancher 2 for the 3DS: builds the files for the SD card from your own disc.

    mr2builder.py                                   the window
    mr2builder.py --cli <disc.bin|.cue> <out dir> [--dx <DX folder>] [--no-spanish] [--no-disc]
"""
import json
import os
import queue
import sys
import threading
import traceback

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import core  # noqa: E402

TEXT = {
    "es": {
        "title": "Monster Rancher 2 para 3DS",
        "intro": "Crea los archivos para la tarjeta SD a partir de la imagen de tu propio disco "
                 "(versión de EE. UU., SLUS-00917). Este programa no incluye nada del juego.",
        "disc": "Imagen de tu disco (.bin o .cue)",
        "dx": "Carpeta de Monster Rancher 1 & 2 DX (opcional)",
        "dx_hint": "Añade los 7 monstruos que el disco de EE. UU. no trae.",
        "out": "Carpeta de salida (puede ser la tarjeta SD)",
        "browse": "Examinar…",
        "spanish": "Traducción al español",
        "copydisc": "Copiar también la imagen del disco (430 MB)",
        "build": "Construir",
        "cancel": "Cancelar",
        "open": "Abrir carpeta",
        "lang": "Idioma",
        "first": "La primera vez se descarga el compilador devkitARM de devkitpro.org (unos 96 MB).",
        "s_disc": "Comprobar el disco",
        "s_toolchain": "Compilador (devkitARM)",
        "s_recomp": "Traducir el código del juego a C",
        "s_compile": "Compilar",
        "s_cia": "Empaquetar el CIA",
        "s_patches": "Traducción y monstruos del DX",
        "s_copy": "Copiar el disco",
        "need_disc": "Elige la imagen de tu disco.",
        "need_out": "Elige la carpeta de salida.",
        "done": "Listo. Copia el contenido de la carpeta de salida a la raíz de la tarjeta SD "
                "e instala cias/mr2.cia con FBI.",
        "done_sd": "Listo. Instala cias/mr2.cia con FBI.",
        "cancelled": "Cancelado.",
        "working": "Trabajando…",
        "cue_nofile": "El archivo .cue no nombra ninguna imagen.",
        "disc_missing": "No se encuentra la imagen del disco.",
        "disc_notraw": "La imagen no es una copia completa del CD (.bin de 2352 bytes por sector). "
                       "Los formatos .iso, .chd, .pbp o .ecm hay que convertirlos a .bin/.cue.",
        "disc_other": "La imagen no es Monster Rancher 2 de EE. UU. (SLUS-00917). "
                      "Las versiones japonesa y europea no sirven.",
        "download_failed": "No se pudo descargar: %s\nRevisa la conexión a internet y vuelve a intentarlo.",
        "tool_failed": "Falló un paso (%s). El detalle está en el registro de abajo.",
        "path_ascii": "La carpeta de salida tiene letras con tilde o símbolos que el compilador no admite. Elige otra.",
        "unexpected": "Error inesperado. El detalle está en el registro de abajo.",
        "log": "Registro",
    },
    "en": {
        "title": "Monster Rancher 2 for 3DS",
        "intro": "Makes the files for the SD card from the image of your own disc "
                 "(US version, SLUS-00917). Nothing of the game comes with this program.",
        "disc": "Image of your disc (.bin or .cue)",
        "dx": "Folder of Monster Rancher 1 & 2 DX (optional)",
        "dx_hint": "Adds the 7 monsters the US disc does not have.",
        "out": "Output folder (it can be the SD card)",
        "browse": "Browse…",
        "spanish": "Spanish translation",
        "copydisc": "Copy the disc image too (430 MB)",
        "build": "Build",
        "cancel": "Cancel",
        "open": "Open folder",
        "lang": "Language",
        "first": "The first time, the devkitARM compiler is downloaded from devkitpro.org (about 96 MB).",
        "s_disc": "Check the disc",
        "s_toolchain": "Compiler (devkitARM)",
        "s_recomp": "Translate the game's code to C",
        "s_compile": "Compile",
        "s_cia": "Pack the CIA",
        "s_patches": "Translation and DX monsters",
        "s_copy": "Copy the disc",
        "need_disc": "Choose the image of your disc.",
        "need_out": "Choose the output folder.",
        "done": "Done. Copy what is in the output folder to the root of the SD card "
                "and install cias/mr2.cia with FBI.",
        "done_sd": "Done. Install cias/mr2.cia with FBI.",
        "cancelled": "Cancelled.",
        "working": "Working…",
        "cue_nofile": "The .cue file names no image.",
        "disc_missing": "The disc image is not there.",
        "disc_notraw": "The image is not a full copy of the CD (.bin with 2352 bytes a sector). "
                       "Convert .iso, .chd, .pbp or .ecm to .bin/.cue first.",
        "disc_other": "The image is not Monster Rancher 2, US version (SLUS-00917). "
                      "The Japanese and European versions do not work.",
        "download_failed": "Could not download: %s\nCheck the internet connection and try again.",
        "tool_failed": "A step failed (%s). The log below has the detail.",
        "path_ascii": "The output folder has letters the compiler cannot open. Choose another.",
        "unexpected": "Unexpected error. The log below has the detail.",
        "log": "Log",
    },
}


def message(t, e):
    """the text for a core.Stop"""
    key, _, arg = str(e).partition(":")
    s = t.get(key, t["unexpected"])
    return s % arg if "%s" in s else s


def cli(argv):
    disc, out = argv[0], argv[1]
    dx = argv[argv.index("--dx") + 1] if "--dx" in argv else None
    last = [None]

    def at(step, frac):
        if step != last[0]:
            last[0] = step
            print("== " + TEXT["en"]["s_" + step], flush=True)

    b = core.Builder(say=lambda s: print(s, flush=True), at=at, work=os.environ.get("MR2_WORK"))
    try:
        for f in b.build(disc, out, dx, "--no-spanish" not in argv, "--no-disc" not in argv):
            print("  " + f)
    except core.Stop as e:
        sys.exit(message(TEXT["en"], e))


class App:
    def __init__(self):
        import tkinter as tk
        from tkinter import ttk
        self.tk, self.ttk = tk, ttk
        self.work = core.default_work()
        self.conf = os.path.join(self.work, "settings.json")
        try:
            self.set = json.load(open(self.conf, encoding="utf-8"))
        except Exception:
            self.set = {}
        self.lang = self.set.get("lang") or ("es" if (os.environ.get("LANG", "") + self.locale()).lower().startswith("es") else "en")
        self.q = queue.Queue()
        self.builder = None
        try:                                # sharp text on scaled screens
            import ctypes
            ctypes.windll.shcore.SetProcessDpiAwareness(1)
        except Exception:
            pass
        self.root = tk.Tk()
        k = self.root.winfo_fpixels("1i") / 96.0
        self.root.minsize(int(640 * k), int(660 * k))
        try:
            self.root.iconphoto(True, tk.PhotoImage(file=os.path.join(core.ROOT, "assets", "icon.png")))
        except Exception:
            pass
        ttk.Style().configure("Hint.TLabel", foreground="#666666")
        self.v_disc = tk.StringVar(value=self.set.get("disc", ""))
        self.v_dx = tk.StringVar(value=self.set.get("dx", ""))
        self.v_out = tk.StringVar(value=self.set.get("out", ""))
        self.v_es = tk.BooleanVar(value=self.set.get("spanish", self.lang == "es"))
        self.v_copy = tk.BooleanVar(value=self.set.get("copy", True))
        self.v_status = tk.StringVar()
        self.frame = None
        self.draw()
        self.root.protocol("WM_DELETE_WINDOW", self.close)
        self.root.after(80, self.pump)

    @staticmethod
    def locale():
        try:
            import locale
            return locale.getlocale()[0] or ""
        except Exception:
            return ""

    def draw(self):
        tk, ttk = self.tk, self.ttk
        t = self.t = TEXT[self.lang]
        log = self.log.get("1.0", "end-1c") if self.frame else ""
        if self.frame:
            self.frame.destroy()
        self.root.title(t["title"])
        f = self.frame = ttk.Frame(self.root, padding=14)
        f.pack(fill="both", expand=True)
        f.columnconfigure(0, weight=1)
        top = ttk.Frame(f)
        top.grid(row=0, column=0, columnspan=2, sticky="ew")
        top.columnconfigure(0, weight=1)
        ttk.Label(top, text=t["title"], font=("Segoe UI", 15, "bold")).grid(row=0, column=0, sticky="w")
        ttk.Label(top, text=t["lang"]).grid(row=0, column=1, padx=(0, 6))
        self.c_lang = ttk.Combobox(top, values=["Español", "English"], state="readonly", width=9)
        self.c_lang.current(0 if self.lang == "es" else 1)
        self.c_lang.grid(row=0, column=2)
        self.c_lang.bind("<<ComboboxSelected>>", self.relang)
        self.wrap = [ttk.Label(f, text=t["intro"], justify="left")]
        self.wrap[0].grid(row=1, column=0, columnspan=2, sticky="w", pady=(6, 10))
        self.inputs = []
        r = 2
        for key, var, kind in (("disc", self.v_disc, "file"), ("dx", self.v_dx, "dir"), ("out", self.v_out, "dir")):
            ttk.Label(f, text=t[key]).grid(row=r, column=0, columnspan=2, sticky="w")
            e = ttk.Entry(f, textvariable=var)
            e.grid(row=r + 1, column=0, sticky="ew", pady=(2, 2))
            b = ttk.Button(f, text=t["browse"], command=lambda v=var, k=kind: self.browse(v, k))
            b.grid(row=r + 1, column=1, padx=(6, 0))
            self.inputs += [e, b]
            ttk.Label(f, text=t["dx_hint"] if key == "dx" else "", style="Hint.TLabel").grid(row=r + 2, column=0, columnspan=2, sticky="w", pady=(0, 6))
            r += 3
        for var, key in ((self.v_es, "spanish"), (self.v_copy, "copydisc")):
            c = ttk.Checkbutton(f, text=t[key], variable=var)
            c.grid(row=r, column=0, columnspan=2, sticky="w")
            self.inputs.append(c)
            r += 1
        ttk.Separator(f).grid(row=r, column=0, columnspan=2, sticky="ew", pady=10)
        steps = ttk.Frame(f)
        steps.grid(row=r + 1, column=0, columnspan=2, sticky="ew")
        steps.columnconfigure(1, weight=1)
        self.marks = {}
        for i, s in enumerate(core.STEPS):
            m = ttk.Label(steps, text="○", width=2)
            m.grid(row=i, column=0, sticky="w")
            ttk.Label(steps, text=t["s_" + s]).grid(row=i, column=1, sticky="w")
            self.marks[s] = m
        self.bar = ttk.Progressbar(f, maximum=1000)
        self.bar.grid(row=r + 2, column=0, columnspan=2, sticky="ew", pady=(8, 4))
        self.wrap.append(ttk.Label(f, textvariable=self.v_status, justify="left"))
        self.wrap[1].grid(row=r + 3, column=0, columnspan=2, sticky="w")
        f.bind("<Configure>", lambda e: [w.configure(wraplength=max(200, e.width - 30)) for w in self.wrap])
        if not self.v_status.get():
            self.v_status.set("" if core.Builder(work=self.work).have_toolchain() else t["first"])
        ttk.Label(f, text=t["log"], style="Hint.TLabel").grid(row=r + 4, column=0, columnspan=2, sticky="w", pady=(8, 0))
        box = ttk.Frame(f)
        box.grid(row=r + 5, column=0, columnspan=2, sticky="nsew")
        f.rowconfigure(r + 5, weight=1)
        box.columnconfigure(0, weight=1)
        box.rowconfigure(0, weight=1)
        self.log = tk.Text(box, height=7, wrap="word", font=("Consolas", 9), state="disabled", background="#f6f6f6", relief="flat")
        self.log.grid(row=0, column=0, sticky="nsew")
        sb = ttk.Scrollbar(box, command=self.log.yview)
        sb.grid(row=0, column=1, sticky="ns")
        self.log.configure(yscrollcommand=sb.set)
        if log:
            self.write(log + "\n")
        btn = ttk.Frame(f)
        btn.grid(row=r + 6, column=0, columnspan=2, sticky="e", pady=(10, 0))
        self.b_open = ttk.Button(btn, text=t["open"], command=self.open_out)
        self.b_open.grid(row=0, column=0, padx=(0, 6))
        self.b_go = ttk.Button(btn, text=t["build"], command=self.go)
        self.b_go.grid(row=0, column=1)
        self.b_go.focus_set()

    def relang(self, _=None):
        if self.builder:
            self.c_lang.current(0 if self.lang == "es" else 1)
            return
        self.lang = "es" if self.c_lang.current() == 0 else "en"
        self.v_status.set("")
        self.draw()

    def browse(self, var, kind):
        from tkinter import filedialog
        start = os.path.dirname(var.get()) if var.get() else None
        if kind == "file":
            p = filedialog.askopenfilename(initialdir=start, filetypes=[("CD image", "*.bin *.cue *.img"), ("*", "*.*")])
        else:
            p = filedialog.askdirectory(initialdir=var.get() or None)
        if p:
            var.set(os.path.normpath(p))

    def write(self, s):
        self.log.configure(state="normal")
        self.log.insert("end", s)
        self.log.see("end")
        self.log.configure(state="disabled")

    def save(self):
        self.set = dict(lang=self.lang, disc=self.v_disc.get(), dx=self.v_dx.get(), out=self.v_out.get(),
                        spanish=self.v_es.get(), copy=self.v_copy.get())
        try:
            os.makedirs(self.work, exist_ok=True)
            json.dump(self.set, open(self.conf, "w", encoding="utf-8"))
        except OSError:
            pass

    def busy(self, on):
        for w in self.inputs:
            w.configure(state="disabled" if on else "normal")
        self.b_go.configure(text=self.t["cancel" if on else "build"])

    def go(self):
        if self.builder:
            self.builder.stop()
            return
        disc, out, dx = self.v_disc.get().strip().strip('"'), self.v_out.get().strip().strip('"'), self.v_dx.get().strip().strip('"')
        if not disc or not out:
            self.v_status.set(self.t["need_out" if disc else "need_disc"])
            return
        self.save()
        for m in self.marks.values():
            m.configure(text="○")
        self.bar.configure(mode="determinate", value=0)
        self.v_status.set(self.t["working"])
        self.busy(True)
        b = self.builder = core.Builder(say=lambda s: self.q.put(("log", s)), at=lambda s, fr: self.q.put(("at", s, fr)), work=self.work)
        spanish, copy = self.v_es.get(), self.v_copy.get()

        def work():
            try:
                b.build(disc, out, dx or None, spanish, copy)
                self.q.put(("end", "done_sd" if copy and len(os.path.splitdrive(out)[1]) <= 1 else "done", None))
            except core.Cancelled:
                self.q.put(("end", "cancelled", None))
            except core.Stop as e:
                self.q.put(("end", None, message(self.t, e)))
            except Exception:
                self.q.put(("log", traceback.format_exc()))
                self.q.put(("end", None, self.t["unexpected"]))

        threading.Thread(target=work, daemon=True).start()

    def pump(self):
        try:
            while True:
                m = self.q.get_nowait()
                if m[0] == "log":
                    self.write(m[1].rstrip() + "\n")
                elif m[0] == "at":
                    self.step(m[1], m[2])
                else:
                    self.builder = None
                    self.busy(False)
                    self.bar.stop()
                    ok = m[1] == "done" or m[1] == "done_sd"
                    self.bar.configure(mode="determinate", value=1000 if ok else 0)
                    for s, w in self.marks.items():
                        if w.cget("text") == "●":
                            w.configure(text="✓" if ok else "✗")
                        elif ok and w.cget("text") == "○":
                            w.configure(text="–")
                    self.v_status.set(self.t[m[1]] if m[1] else m[2])
        except queue.Empty:
            pass
        self.root.after(80, self.pump)

    def step(self, name, frac):
        i = core.STEPS.index(name)
        for k, s in enumerate(core.STEPS):
            if k < i or (k == i and frac == 1.0):
                self.marks[s].configure(text="✓")
            elif k == i:
                self.marks[s].configure(text="●")
        if frac is None:
            if str(self.bar.cget("mode")) != "indeterminate":
                self.bar.configure(mode="indeterminate")
                self.bar.start(12)
        else:
            self.bar.stop()
            self.bar.configure(mode="determinate", value=int(1000 * frac))

    def open_out(self):
        p = self.v_out.get().strip()
        if os.path.isdir(p) and hasattr(os, "startfile"):
            os.startfile(p)

    def close(self):
        if self.builder:
            self.builder.stop()
        self.save()
        self.root.destroy()


def main():
    if len(sys.argv) > 2 and sys.argv[1] == "--tool":
        core.run_tool(sys.argv[2:])
    elif len(sys.argv) > 3 and sys.argv[1] == "--cli":
        cli(sys.argv[2:])
    else:
        App().root.mainloop()


if __name__ == "__main__":
    main()
