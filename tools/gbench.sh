#!/usr/bin/env bash
# rasterizer benchmark in Azahar: replays test/gpucap_*.bin (see RT_GPUCAP).  tools/gbench.sh [extra CFLAGS]
cd "$(dirname "$0")/.."
SD="$APPDATA/Azahar/sdmc/3ds"
(export PATH=/c/msys64/usr/bin:$PATH
 make -j16 OBJ=build/3dsbench EXTRA="-DRT_GPUBENCH $*" TMP="$(cygpath -m "$PWD/build/tmp")" 2>&1 | grep -E "error|undefined") && exit 1
cp build/3dsbench/mr2.3dsx "$SD/mr2bench.3dsx" || exit 1
rm -f "$SD/mr2/benchlog.txt"
("/c/Program Files/Azahar/azahar.exe" -w "$(cygpath -w "$SD/mr2bench.3dsx")" > build/azahar.out 2>&1 &)
for i in $(seq 1 90); do sleep 2; grep -a -q "bench\] end" "$SD/mr2/benchlog.txt" 2>/dev/null && break; done
taskkill //IM azahar.exe //F > /dev/null 2>&1
grep -a "bench\]" "$SD/mr2/benchlog.txt"
