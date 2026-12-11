#!/usr/bin/env bash
# start from test/carda_battle.sav (ranch, 2wk Apr, grade D tourney this week), enter the tourney and fight
#   tools/battle.sh <frames> <dump every> [more script tokens]
cd "$(dirname "$0")/.."
F=$1; D=$2; shift 2
cp test/carda_battle.sav run/carda.sav
rm -f run/frames/*.bmp run/interp_calls.txt run/miss_*.bin
RT_SCRIPT="$(cat tools/battle.tok) ${*:-x4000:60:250}" RT_INPUT="$(python tools/inp.py 400:start+20 800:start+20 1010:x 1300:x 1600:x 1900:x 2200:x)" RT_DUMP=$D tools/mr2.sh $F | grep -a "FATAL\|unimpl\|\[bios\]\|\[mem\]\|error\|overlay ovl_1[67]"
python tools/learn.py run/interp_calls.txt tools/mr2_extra_seeds.txt | cut -c1-200
python tools/learnmod.py run "disc/Monster Rancher 2.bin"
