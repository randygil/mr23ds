#!/usr/bin/env bash
# replay the captured frames on the PC with the 3DS pixel paths: per-path statistics, the image
# (build/bench_<name>.png) and the number of pixels that differ from the reference (build/ref_<name>.vram,
# made by the first run; delete it to take a new one).   tools/pcbench.sh [extra CFLAGS]
cd "$(dirname "$0")/.."
EXTRA="-DRT_GPU_STATS -DRT_GPUBENCH -DRT_FAST_NO_DITHER=1 $*" tools/pc.sh build/gen build/pcbench "disc/Monster Rancher 2.cue" run 1 2>&1 | grep -a "error"
for n in ranch battle panel; do
    RT_GPUBENCH="$(cygpath -m "$PWD/test/gpucap_$n.bin")" RT_HEADLESS=1 RT_NO_GPU_THREAD=1 build/pcbench/game_pc.exe "disc/Monster Rancher 2.cue" run 2>&1 | grep -a "bench\]" | grep -v "ms per frame\|step:" | grep "${PCB_SHOW:-triangles}"
    python tools/vram2png.py run/bench_vram.bin build/bench_$n.png 0 0 320 480
    [ -f build/ref_$n.vram ] || cp run/bench_vram.bin build/ref_$n.vram
    python - "$n" <<'PY'
import sys
a = open("run/bench_vram.bin", "rb").read(); b = open("build/ref_%s.vram" % sys.argv[1], "rb").read()
d = sum(1 for i in range(0, len(a), 2) if a[i:i+2] != b[i:i+2])
big = sum(1 for i in range(0, len(a), 2) if a[i:i+2] != b[i:i+2] and max(abs(((a[i] | a[i+1] << 8) >> s & 31) - ((b[i] | b[i+1] << 8) >> s & 31)) for s in (0, 5, 10)) > 2)
print("%s: %d pixels differ from the reference (%d by more than 2 levels)" % (sys.argv[1], d, big))
PY
done
