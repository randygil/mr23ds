#!/usr/bin/env bash
# run the new-game script with some units interpreted and show a frame: tools/try.sh <units> <frames> <frame to show>
cd "$(dirname "$0")/.."
rm -f run/frames/*.bmp
RT_NOUNIT="$1" RT_INPUT="$(python tools/inp.py $(cat tools/mr2_newgame.inp))" RT_DUMP=100 tools/pc.sh build/gen build/pc "disc/Monster Rancher 2.cue" run $2 | grep -a "FATAL"
python tools/sheet.py run/frames build/try_$3.png $3 1 4 > /dev/null
