#!/usr/bin/env bash
# regenerates build/gen from the disc in disc/
cd "$(dirname "$0")/.."
DISC="disc/Monster Rancher 2.bin"
mkdir -p build
[ -f disc/SLUS_009.17 ] || python tools/iso.py "$DISC" get SLUS_009.17 disc/SLUS_009.17 || exit 1
if [ ! -s build/ovl_args.txt ] || [ tools/mr2_modules.txt -nt build/ovl_args.txt ] || [ tools/mr2_overlays.py -nt build/ovl_args.txt ]; then
    python tools/mr2_overlays.py "$DISC" build/ovl > build/ovl_args.txt 2> build/ovl_list.txt || exit 1
fi
python tools/recomp.py --exe disc/SLUS_009.17 --out build/gen --seeds tools/mr2_seeds.txt --seeds tools/mr2_extra_seeds.txt --hints tools/mr2_hints.txt $(cat build/ovl_args.txt) "$@"
