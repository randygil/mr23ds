#!/usr/bin/env bash
# build the 3dsx, run it in Azahar for N seconds and show the log.  tools/azahar.sh [seconds]
cd "$(dirname "$0")/.."
SD="$APPDATA/Azahar/sdmc/3ds"
(export PATH=/c/msys64/usr/bin:$PATH
 make -j16 TMP="$(cygpath -m "$PWD/build/tmp")" 2>&1 | grep -E "error|undefined") && exit 1
python tools/check3dsx.py build/3ds/mr2.3dsx || exit 1
cp build/3ds/mr2.3dsx "$SD/mr2.3dsx"
rm -f "$SD/mr2/log.txt" "$SD/mr2"/shot*.raw
("/c/Program Files/Azahar/azahar.exe" -w "$(cygpath -w "$SD/mr2.3dsx")" > build/azahar.out 2>&1 &)
sleep "${1:-60}"
taskkill //IM azahar.exe //F > /dev/null 2>&1
grep -a -v "^\[frame\]" "$SD/mr2/log.txt" | tail -${LINES_OUT:-14}
python tools/shot3ds.py "$SD/mr2" build/shots3ds.png
