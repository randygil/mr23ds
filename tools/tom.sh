#!/usr/bin/env bash
# test vehicle: Tom and Jerry in House Trap.  tools/tom.sh [frames]
cd "$(dirname "$0")/.."
T=../tom/tomjerry-0.2.4-windows-x64
python tools/recomp.py --exe "$T/disc/SLES_031.81" --out build/gen_tom --seeds "$T/seeds/ghidra_funcs.txt" $TOM_SEEDS > /dev/null
exec tools/pc.sh build/gen_tom build/pc_tom "$T/disc/Tom and Jerry in House Trap (E) (En,Fr,De,Es,It,Nl,Da).cue" run_tom "${1:-300}"
