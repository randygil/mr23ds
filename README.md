# Monster Rancher 2 for Nintendo 3DS (original model)

A port of Monster Rancher 2 (PlayStation, NTSC-U) to the original 3DS (ARM11 at
268 MHz, 64 MB) by static recompilation: the game's MIPS code is translated to C
and linked with a runtime written for it (high-level BIOS, GPU, SPU, CD-ROM,
MDEC, memory card). The console's GPU (PICA200) does the drawing, with an exact
software rasterizer as the alternative. It adds fast-forward, a panel on the
touch screen and, at the Shrine, a list of discs to make monsters without
swapping CDs.

No game data is distributed: you need the image of your own disc.

*[Léeme en español](README.es.md)*

## Getting it: the builder

Since the program is made from the code on your disc, there is no `mr2.cia` to
download: the **builder** (`mr2builder`, 64-bit Windows) makes it on your PC,
and needs nothing else installed.

1. Download `mr2builder-win64.zip` from the releases page, unzip it and open
   `mr2builder.exe`.
2. Choose the image of your disc (`.bin` or `.cue`, US version, SLUS-00917).
3. Optional: the folder of your Monster Rancher 1 & 2 DX, to add the seven
   monsters the US disc does not have.
4. Choose the output folder (it can be the SD card) and press **Build**.

The first time it downloads the devkitARM compiler, libctru and citro3d from
devkitPro's package server (about 96 MB); after that a build takes around a
minute. The result is laid out as it goes on the card:

```
cias/mr2.cia                           install it with FBI
3ds/mr2/Monster Rancher 2.cue
3ds/mr2/Monster Rancher 2.bin
3ds/mr2/lang.pat                       Spanish translation (optional)
3ds/mr2/dxmon.pat                      DX monsters (optional)
```

The icon and the HOME banner of the CIA are drawn with the title screen of your
disc (`builder/art.py`); the repository only has plain ones.

The image has to be a full copy of the CD (2352 bytes a sector). Convert `.iso`,
`.chd`, `.pbp` or `.ecm` to `.bin/.cue` first. The compiler and the intermediate
files are kept in `%LOCALAPPDATA%\mr23ds` (about 200 MB); delete it when you no
longer need it.

It also runs without the window:

```
mr2builder.exe --cli <disc.bin|.cue> <output folder> [--dx <DX folder>] [--no-spanish] [--no-disc]
```

The game saves to `sdmc:/3ds/mr2/carda.sav` (a PlayStation memory card, 128 KB).
The log is `sdmc:/3ds/mr2/log.txt`.

## Controls

| 3DS | PlayStation |
| --- | --- |
| D-pad / Circle Pad | D-pad |
| B, A, X, Y | ✕, ○, △, □ |
| L, R | L1, R1 |
| START, SELECT | START, SELECT |

| Combination | What it does |
| --- | --- |
| SELECT + R | Fast-forward on / off |
| SELECT + L | Fast-forward speed |
| SELECT + START | Fps counter |
| SELECT + X | Drawing: the 3DS GPU (default) / software |
| SELECT + Y | Software only, detail of 3D textures: fast / full |

If `sdmc:/3ds/mr2/sw.txt` exists the game starts with software drawing.

## Touch screen

The bottom screen shows a panel that changes with what the game asks for:

- **While playing**: fast-forward and its speed, the fps counter and wide
  screen. The box below explains what you touch.
  - *Fast-forward*: the game runs ahead, with its music.
  - *Fps*: shows frames per second at the top right of the panel.
  - *Wide*: 3D is projected for 400 columns and the image is stretched to that
    width, smoothed, when shown. Remembered in `wide.txt` in the data folder.
- **The monster** (the head icon): two tabs read from the game's memory.
  "Status" shows stress, fatigue and how many extra weeks of life it loses each
  week (fatigue + 2 × stress; above 70 there is wear). "Techniques" lists the
  ones it knows with how many times it has used them.
- **At the Shrine**, when the game asks for a CD: the disc list. Drag to scroll
  (or use the bar on the right), search by artist or album with the on-screen
  keyboard, or ask for a random one. Touch a disc and then "Use disc" and
  the game reads it as if the CD had been swapped; the panel also answers the
  prompt to put the Monster Rancher 2 disc back. "Cancel" is △. If you press ✕
  instead of choosing, the game reads its own disc, as on a PlayStation.

The panel is in English, and in Spanish when the Spanish translation
(`lang.pat`) is in place.

### Discs

The game identifies a CD by six bytes of its table of contents: minute and
second of the total length, of the start of the second track and of the start
of the last one. From those it decides breed, sub-breed and stats, so a disc of
the list gives the same monster the real CD would.

The list (`assets/discs.txt`) is made by `tools/mkdiscs.py` from MusicBrainz,
whose disc data is public domain (CC0): the official albums of the artists in
`tools/disc_artists.txt`.

At the top of the list are the **special monsters** of Monster Rancher 2 DX
(`assets/dxmon.txt`, made by `tools/mkdxmon.py` from the table of your own DX):
the Shrine makes them as if they were one of its special discs, so the main
breed has to be unlocked. Expedition bosses and the two of the Legend Cup show
as not yet beaten until you defeat them, and you also need to have beaten one of
the two Legend Cup champions; what you have beaten is kept in `dxseen.bin`, next
to the save.

Seven of them have no files on the US disc: the six Japanese specials the US
version replaced with its own (in Wracky, Golem, Hare, Baku, Kato and Bajarl)
and Proto Messiah (Henger/Gali). Their models and textures come from your own
DX and go in a separate file, `dxmon.pat`:

```
python tools/mkdxpat.py <DX folder> "disc/Monster Rancher 2.bin" build/dxmon.pat
```

(the builder does it when you give it the DX folder), copied to
`sdmc:/3ds/mr2/dxmon.pat`. Without it those seven show as missing and the rest
works the same. The US game keeps its numbering (its special is still number 38
of the breed) and the Japanese ones take the number after the last. Their
English names here are provisional.

To add your own discs, create `sdmc:/3ds/mr2/discs.txt` with one line a disc:
the name, a tab and the six bytes in hexadecimal (BCD, as the drive gives them).
For a CD of 45:30 whose second track starts at 03:20 and the last at 41:10:

```
My favourite disc	453003204110
```

Those lines come first in the list.

## Spanish translation

The game can be shown in Latin American Spanish without changing the disc: the
translated text goes in a separate file, `lang.pat`, which the program applies
as it reads the disc. It is made from your own image of the game:

```
python tools/mr2patch.py build "disc/Monster Rancher 2.bin" lang/es build/lang.pat
```

and copied to `sdmc:/3ds/mr2/lang.pat`. To go back to English without deleting
it, create an empty `lang_off.txt` in the same folder. Without `lang.pat` the
game behaves exactly as before.

Translated: the ranch dialogue, menus, item names and descriptions; town
scenes, events, expeditions and tournaments; the minigame explanations and
memory card messages; the labels of the monster data pages and the drills.

Still in English: the names of monsters, techniques and cups; the stat
abbreviations; text that is an image (screen titles, "Now Loading",
Ready/Fight/K.O., the intro subtitles); and the description of each breed.

The working text is in `lang/es/` (one line a sentence, numbered as the game's
own text), and `tools/mr2patch.py` explains the format. The game's font only has
room for `á é í ó ú ñ ü ¿ ¡ Ñ`.

## Performance

Measured on an original 3DS, drawing with the GPU:

| Scene | Frames per second |
| --- | --- |
| Menus and ranch | steady 30 |
| Battle | steady 30 |

The game runs on one core; drawing (preparing primitives for the GPU) and audio
mixing, on the other. With the software rasterizer battles stay at 25–30.

The game's logic always runs at full speed: when there is no time, whole frames
are not drawn; the game and its sound never slow down.

What the 3DS version does to get there:

- Drawing with the PICA200: the PlayStation's VRAM is a render target, the
  game's textures are converted by blocks into three atlases and almost
  everything is drawn with a single GPU state (about 20 batches a frame in
  battle).
- 32-bit fast paths in the GTE (transform, lighting, matrix product) when the
  values cannot overflow; result and flags identical to the reference.
- The game's registers in local variables: in the recompiled functions that
  have loops or are long and call little, the CPU registers are loaded on entry
  and stored before each call, instead of read and written in memory at every
  instruction.
- Writes to the sound registers go through a queue: the game does not wait for
  the mixer.
- 3D textures at half horizontal resolution (one texel for two pixels).
  SELECT + Y goes back to the full mode, identical to the PC build.
- Audio mixed at 22 050 Hz with linear interpolation.
- Frequent GTE registers and operations inlined in the recompiled code.
- Colour tables and shaded palettes cached between triangles and frames.
- Overdraw removal: the primitives of each list are kept, walked front to back
  marking what the opaque ones cover, and then only the spans left in view are
  drawn in the game's order. The image is identical to drawing in order.

## Building from source

The builder is `builder/mr2builder.py` (the window) and `builder/core.py` (the
steps); with Python 3 and `pip install zstandard` it runs without packaging.
`python builder/package.py` makes `dist/mr2builder/` with PyInstaller; it needs
`makerom.exe` from [Project_CTR](https://github.com/3DSGuy/Project_CTR) in
`tools/bin/`.

To work on the runtime, use make. It needs devkitARM and libctru, Python 3 and
the disc image in `disc/`.

```
tools/gen.sh            # recompiles the game's code to C (build/gen)
make                    # build/3ds/mr2.3dsx
tools/cia.sh            # build/cia/mr2.cia, to install with FBI (needs bannertool too)
make OBJ=build/3dsrel EXTRA=-DRT_RELEASE   # the build to play: without the periodic measurements in the log
tools/mr2.sh 3000       # test build for PC (MSYS2 mingw64 + SDL2)
```

## Layout

- `builder/`: the builder. Downloads the compiler, calls the tools in `tools/`
  and compiles `runtime/` with the recompiled code.
- `tools/recomp.py`: the MIPS → C recompiler. `tools/mr2_overlays.py` and
  `tools/mr2_modules.txt` describe the modules the game loads from
  `MF2_DATA.IMG`; `tools/mr2_seeds.txt` and `tools/mr2_extra_seeds.txt`, the
  entry points.
- `runtime/src`: core, BIOS, GPU (`gpu_core.inc` is the exact reference,
  `gpu_fast.inc` the fast paths), SPU, GTE, CD-ROM, MDEC, fallback interpreter.
- `runtime/src/ui.c`: the touch panel and the disc list; `cdrom.c` simulates
  the other disc. The panel writes with the game's own font, which it copies
  from VRAM when the game loads it; until then it uses `ui_font.inc`
  (`tools/mkfont.py`, DejaVu Sans).
- `runtime/host`: `host_3ds.c` and `host_pc.c`.

## Tests

- `tools/load.sh` and `tools/battle.sh` load a save in the PC build and follow
  a script (`RT_SCRIPT`) to the town or to a tournament battle.
- `tools/pcbench.sh` replays captured frames with the 3DS paths and compares
  them with a reference; `tools/gbench.sh` measures the same frames in Azahar.
  The captures hold game graphics, so they are not in the repository.
- `RT_NO_DEFER=1` in the PC build draws in order, without overdraw removal, to
  compare frames.
- `tools/cmp_pcm.py` compares half-rate audio with the exact one.
- `tools/azahar.sh [seconds]` builds, installs in Azahar and shows the log.
- In the PC build, `RT_TOUCH=frame:x:y:frames,...` simulates touches on the
  panel, `RT_DUMP_UI=1` saves its images in `run/ui` and `RT_GUEST=<12 hex>`
  puts that disc in the Shrine without going through the panel.

## License and credits

The code of this project is under the [MIT License](LICENSE). The license does not cover
Monster Rancher 2, which belongs to its owners (Tecmo, now Koei Tecmo): nothing
of the game is in this repository or in the releases, and this project is not
affiliated with or endorsed by them.

- devkitARM, libctru and citro3d by [devkitPro](https://devkitpro.org),
  downloaded by the builder.
- makerom from [Project_CTR](https://github.com/3DSGuy/Project_CTR) (MIT),
  included in the builder's package.
- Disc data from [MusicBrainz](https://musicbrainz.org) (CC0).
- The fallback panel font is drawn from DejaVu Sans.
