#!/usr/bin/env bash
# Checks the launcher's own translator and disc reader against known results. usage: tools/dev/check_launcher.sh   (after ./build.sh)
set -euo pipefail
cd "$(dirname "$0")/../.."
data=../Game/game/DATA exe=$PWD/build/launcher/Launcher.exe t=$(mktemp -d)
export WINEDEBUG=-all
wine "$exe" --translate $data/sys/main.dol "Z:$t/cpp"
python3 tools/recomp.py $data/sys/main.dol "$t/py" > /dev/null
diff -r "$t/cpp" "$t/py" && echo "translator: same as tools/recomp.py"
python3 tools/dev/make_test_disc.py $data "$t/discs"
run() { wine "$exe" --extract "Z:$t/discs/$1" "Z:$t/$3" "Z:$t/discs/$2" | tr -d '\r' | tail -1 || true; }  # a refusal is an answer here, not a failure
run test.iso key.bin iso; run test.wbfs key.txt wbfs; run split.wbfs key.bin split
diff -r "$t/iso" "$t/wbfs"; diff -r "$t/iso" "$t/split"; cmp "$t/iso/sys/main.dol" $data/sys/main.dol && echo "ISO, WBFS, split WBFS: same files"
run test.iso wrong.bin bad | grep -q encrypted && echo "wrong key: refused"
run damaged.iso key.bin bad | grep -q damaged && echo "damaged disc: noticed"
