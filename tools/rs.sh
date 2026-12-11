#!/usr/bin/env bash
# reactive new-game script up to the town menu (see RT_SCRIPT in runtime/host/host_pc.c), then "$@"
#   tools/rs.sh <frames> <dump every> <more script tokens...>
cd "$(dirname "$0")/.."
F=$1; D=$2; shift 2
N="400:start+20 800:start+20 950:up 1010:x 1200:x*88/75"
S="w7900 r4000:60:200,136,606060,88 lmenu r40:25:200,136,101010,20 lnomore w10 p4000 u258,176,303030,24 w20 p4000 lyes x4000:60:110 lmarket R4000+1000:90:22,18,887850,20 ltown w60"
rm -f run/frames/*.bmp run/interp_calls.txt run/miss_*.bin
RT_SCRIPT="$S $*" RT_INPUT="$(python tools/inp.py $N)" RT_DUMP=$D tools/mr2.sh $F | grep -a "dispatch\] overlay ovl_[^01]\|FATAL\|unimpl\|\[bios\]\|\[mem\]\|\[cd\]\|warning\|error\|script\]\|card"
python tools/learn.py run/interp_calls.txt tools/mr2_extra_seeds.txt | cut -c1-150
python tools/learnmod.py run "disc/Monster Rancher 2.cue" 2>/dev/null || python tools/learnmod.py run "disc/Monster Rancher 2.bin"
