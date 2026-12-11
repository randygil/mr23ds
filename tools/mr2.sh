#!/usr/bin/env bash
# Monster Rancher 2 on the PC test host.  tools/mr2.sh [frames]
cd "$(dirname "$0")/.."
tools/gen.sh > build/recomp.log || exit 1
grep -a warning build/recomp.log
exec tools/pc.sh build/gen ${PCOBJ:-build/pc} "disc/Monster Rancher 2.cue" run "${1:-300}"
