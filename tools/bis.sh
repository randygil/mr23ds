#!/usr/bin/env bash
# tools/bis.sh <lo-hi> : run the new-game script with functions in the range interpreted; prints STUCK/OK
cd "$(dirname "$0")/.."
rm -f run/frames/*.bmp
export RT_HEADLESS=1 RT_VCLOCK=1 RT_NO_GPU_THREAD=1 RT_FRAMES=20600 RT_DUMP=100 RT_IRANGE="$1"
RT_INPUT="$(python tools/inp.py $(cat tools/mr2_newgame.inp))" build/pcbis/game_pc.exe "disc/Monster Rancher 2.cue" run 2>&1 | grep -a "FATAL"
echo "$1 $(python tools/stuck.py run/frames 19900 20200 20500)"
