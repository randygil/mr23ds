#!/usr/bin/env bash
# tools/bisb.sh <lo> <hi> : narrows the range of functions that must be interpreted for the tourney test not to crash
cd "$(dirname "$0")/.."
EXTRA=-DRT_BISECT tools/pc.sh build/gen build/pcbis "disc/Monster Rancher 2.cue" run 5 > /dev/null
t() {
    cp test/carda_battle.sav run/carda.sav
    RT_HEADLESS=1 RT_VCLOCK=1 RT_NO_GPU_THREAD=1 RT_FRAMES=12000 RT_IRANGE="$1" RT_SCRIPT="$(cat tools/battle.tok) x4000:60:250" \
    RT_INPUT="$(python tools/inp.py 400:start+20 800:start+20 1010:x 1300:x 1600:x 1900:x 2200:x)" \
    build/pcbis/game_pc.exe "disc/Monster Rancher 2.cue" run 2>&1 | grep -a -c FATAL
}
lo=$((0x$1)); hi=$((0x$2))
while [ $((hi - lo)) -gt 16 ]; do
    mid=$(( (lo + hi) / 2 & ~3 ))
    a=$(t "$(printf %X-%X $lo $mid)")
    if [ "$a" = 0 ]; then hi=$mid; printf "left ok  %X-%X\n" $lo $hi; continue; fi
    b=$(t "$(printf %X-%X $mid $hi)")
    if [ "$b" = 0 ]; then lo=$mid; printf "right ok %X-%X\n" $lo $hi; continue; fi
    printf "both halves needed: %X-%X (mid %X)\n" $lo $hi $mid; break
done
printf "result %X-%X\n" $lo $hi
