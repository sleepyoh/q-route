#!/usr/bin/env bash
# Cross-compile the DLL in a container. Usage: ./build.sh [GAME_DIR]
set -euo pipefail
cd "$(dirname "$0")"
source ./common.sh
find_game "${1:-}"
mkdir -p build
ogg="$GAME/x64/libogg_real.dll"; [ -f "$ogg" ] || ogg="$GAME/x64/libogg.dll"
python3 -I tools/make_def.py "$ogg" build/libogg.def
podman run --rm --network=none --security-opt label=disable -v "$PWD:/w" -w /w docker.io/mstorsjo/llvm-mingw:latest sh -ec '
  cc=x86_64-w64-mingw32-clang; inc="-Isrc/minhook/include"; pids=
  for f in buffer hook trampoline hde/hde64; do $cc -O2 $inc -c src/minhook/src/$f.c -o build/$(basename $f).o & pids="$pids $!"; done
  x86_64-w64-mingw32-clang++ -std=c++20 -O2 -Wall -Wextra -Wno-cast-function-type-mismatch -fms-extensions -DUNICODE -D_UNICODE -DNOMINMAX -DWIN32_LEAN_AND_MEAN $inc -c src/qroute.cpp -o build/qroute.o & pids="$pids $!"
  x86_64-w64-mingw32-clang++ -std=c++20 -O2 -static tests/loadtest.cpp -o build/loadtest.exe & pids="$pids $!"
  x86_64-w64-mingw32-clang++ -std=c++20 -O2 -Wall -static -DUNICODE -D_UNICODE -DNOMINMAX tests/linktest.cpp -o build/linktest.exe & pids="$pids $!"
  for p in $pids; do wait $p; done
  x86_64-w64-mingw32-clang++ -shared -static -s -o build/libogg.dll build/qroute.o build/buffer.o build/hook.o build/trampoline.o build/hde64.o build/libogg.def -luser32
'
echo "built build/libogg.dll"
