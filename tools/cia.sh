#!/bin/bash
# build/cia/mr2.cia from build/3ds/mr2.elf (run make first).
# makerom (3DSGuy/Project_CTR) and bannertool (Epicpkmn11/bannertool) are in tools/bin.
cd "$(dirname "$0")/.." || exit 1
B=tools/bin
mkdir -p build/cia
[ -f cia/banner.png ] || python tools/mkbanner.py cia || exit 1
$B/bannertool makebanner -i cia/banner.png -a cia/banner.wav -o build/cia/banner.bnr || exit 1
$B/bannertool makesmdh -s "Monster Rancher 2" -l "Monster Rancher 2" -p "mr23ds" -i assets/icon.png \
    -f visible,nosavebackups -r regionfree -o build/cia/icon.smdh || exit 1
$B/makerom -f cia -o build/cia/mr2.cia -elf build/3ds/mr2.elf -rsf cia/app.rsf \
    -icon build/cia/icon.smdh -banner build/cia/banner.bnr -exefslogo -target t || exit 1
ls -l build/cia/mr2.cia

# the two test packages, when their binaries exist: their own icon and name (tools/mkicons.py)
python tools/mkicons.py assets/icon.png build/cia || exit 1
for v in prof bench; do
    [ -f build/3ds$v/mr2.elf ] && [ -f build/cia/$v.rsf ] || continue
    N=$(echo $v | tr a-z A-Z)
    $B/bannertool makesmdh -s "MR2 $N" -l "Monster Rancher 2 - $N" -p "mr23ds" -i build/cia/icon_$v.png \
        -f visible,nosavebackups -r regionfree -o build/cia/$v.smdh > /dev/null || exit 1
    $B/makerom -f cia -o build/cia/mr2$v.cia -elf build/3ds$v/mr2.elf -rsf build/cia/$v.rsf \
        -icon build/cia/$v.smdh -banner build/cia/banner.bnr -exefslogo -target t || exit 1
done
ls -l build/cia/*.cia
