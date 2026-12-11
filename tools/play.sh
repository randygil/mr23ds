#!/usr/bin/env bash
# scripted run on the PC host, then learn from it: functions it had to
# interpret become seeds, unknown code becomes module pieces
#   tools/play.sh <frames> <dump every> <input spec...>     (see tools/inp.py)
cd "$(dirname "$0")/.."
F=$1; D=$2; shift 2
rm -f run/frames/*.bmp run/interp_calls.txt run/miss_*.bin
RT_INPUT="$(python tools/inp.py "$@")" RT_DUMP=$D tools/mr2.sh $F | grep -a "dispatch\|FATAL\|unimpl\|\[bios\]\|\[mem\]\|\[cd\]\|warning\|error"
python tools/learn.py run/interp_calls.txt tools/mr2_extra_seeds.txt | cut -c1-150
python tools/learnmod.py run "disc/Monster Rancher 2.bin"
