#!/usr/bin/env bash
# Builds everything on Linux with llvm-mingw; run the result with Wine.
#   ./build.sh            launcher and game (the game is only compiled where something changed)
#   ./build.sh launcher   only Launcher.exe
# Players do not need this: Launcher.exe alone extracts, translates and compiles the game from their own disc image.
set -euo pipefail
cd "$(dirname "$0")"
bin=$(echo toolchain/llvm-mingw-*-x86_64/bin)
cxx=$bin/x86_64-w64-mingw32-clang++
[ -x "$cxx" ] || { echo "extract llvm-mingw (ucrt, x86_64) into toolchain/ first"; exit 1; }
out=../Game data=../Game/game/DATA tmp=build/launcher  # everything in build/ can be made again
mkdir -p "$out/game/nand" "$tmp" build/generated

# The launcher carries its pictures and the runtime's source code inside.
{
    echo 'ICON ICON "launcher/assets/icon.ico"'
    for p in logo strip fog; do echo "${p^^} PICTURE \"launcher/assets/$p.png\""; done
    for f in runtime/*.cpp runtime/*.h tools/hooks.txt; do echo "$(basename "$f") SOURCE \"$f\""; done
} > "$tmp/launcher.rc"
"$bin/x86_64-w64-mingw32-windres" "$tmp/launcher.rc" -O coff -o "$tmp/launcher.res.o"
pids=()
for f in ui draw build disc recomp files; do
    "$cxx" -std=c++17 -O2 -mavx2 -maes -municode -Wall -c -o "$tmp/$f.o" "launcher/$f.cpp" & pids+=($!)
done
for p in "${pids[@]}"; do wait "$p"; done
"$cxx" -municode -mwindows -static -s -o "$tmp/Launcher.exe" "$tmp"/{ui,draw,build,disc,recomp,files}.o "$tmp/launcher.res.o" \
    -lole32 -luuid -lwindowscodecs -lcomdlg32 -lshell32 -lwinhttp -lgdi32
cp "$tmp/Launcher.exe" "$out/"
[ "${1:-}" != launcher ] || exit 0

if [ ! -f "$data/sys/main.dol" ]; then
    dump=$(find "$out" -maxdepth 1 \( -iname '*.rvz' -o -iname '*.iso' -o -iname '*.wbfs' \) | head -n 1)
    [ -n "$dump" ] || { echo "put your own disc image into the Game folder"; exit 1; }
    WINEDEBUG=-all wine "$out/Launcher.exe" --install "$dump" | cat
    exit "${PIPESTATUS[0]}"
fi
WINEDEBUG=-all wine "$tmp/Launcher.exe" --translate "$data/sys/main.dol" build/generated | cat
[ -f build/build.ninja ] || cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_SYSTEM_NAME=Windows -DCMAKE_CXX_COMPILER="$PWD/$cxx"
cmake --build build -j "${JOBS:-$(($(nproc) - 2))}" -- -k 0
cp build/darkside.exe "$out/"
echo "ready: wine \"$out/Launcher.exe\""
