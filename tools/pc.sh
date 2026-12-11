#!/usr/bin/env bash
# build + run the PC test host:  tools/pc.sh <gen dir> <obj dir> <cue> <data dir> [frames]
# extra RT_* variables pass through the environment
cd "$(dirname "$0")/.."
mkdir -p build/tmp "$4"
(export PATH=/c/msys64/mingw64/bin:/c/msys64/usr/bin:$PATH
 make -f Makefile.pc -j16 GEN="$1" OBJ="$2" EXTRA="$EXTRA" TMP="$(cygpath -m "$PWD/build/tmp")" 2>&1 | grep -E "error|undefined") && exit 1
[ -n "$5" ] && export RT_FRAMES="$5"
export RT_HEADLESS=${RT_HEADLESS-1} RT_VCLOCK=1 RT_NO_GPU_THREAD=1
exec "$2/game_pc.exe" "$3" "$4" 2>&1
