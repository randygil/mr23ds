#!/usr/bin/env bash
# start from the saved game in test/carda_town.sav (town menu, monster owned) and run a reactive script
#   tools/load.sh <frames> <dump every> <script tokens...>      (RT_SCRIPT syntax, see runtime/host/host_pc.c)
cd "$(dirname "$0")/.."
F=$1; D=$2; shift 2
cp test/carda_town.sav run/carda.sav
rm -f run/frames/*.bmp run/interp_calls.txt run/miss_*.bin
RT_SCRIPT="w2300 u22,18,887850,20 w90 ltown $*" RT_INPUT="$(python tools/inp.py 400:start+20 800:start+20 1010:x 1300:x 1600:x 1900:x 2200:x)" RT_DUMP=$D tools/mr2.sh $F | grep -a "dispatch\] overlay ovl_[^01]\|FATAL\|unimpl\|\[bios\]\|\[mem\]\|\[cd\]\|warning\|error\|script\]"
python tools/learn.py run/interp_calls.txt tools/mr2_extra_seeds.txt | cut -c1-150
python tools/learnmod.py run "disc/Monster Rancher 2.bin"
