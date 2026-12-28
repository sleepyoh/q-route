#!/usr/bin/env bash
# Install or refresh Q-Route. Run again after a game update. Usage: ./install.sh [GAME_DIR]
set -euo pipefail
cd "$(dirname "$0")"
source ./common.sh
find_game "${1:-}"
if game_running; then echo "Close Grim Dawn first." >&2; exit 1; fi
x="$GAME/x64"
# Build when there is no DLL yet, or the source is newer than it.
if [ ! -f build/libogg.dll ] || [ -n "$(find src build.sh -newer build/libogg.dll -type f -print -quit)" ]; then ./build.sh "$GAME"; fi
# Real walking distances need a small native tool; without a compiler the mod falls back to straight lines.
if [ ! -x build/walkmap ] || [ tools/walkmap.cpp -nt build/walkmap ]; then
  rm -f build/walkmap
  cxx="$(command -v g++ || command -v clang++ || true)"
  if [ -n "$cxx" ]; then "$cxx" -std=c++20 -O2 tools/walkmap.cpp -o build/walkmap || rm -f build/walkmap; fi
fi
python3 -I tools/build_index.py "$GAME" build/qroute.idx
# Keep the game's own libogg under a new name; ours forwards every call to it.
if ! is_ours "$x/libogg.dll"; then cp -p "$x/libogg.dll" "$x/libogg_real.dll"; fi
[ -f "$x/libogg_real.dll" ] || { echo "libogg_real.dll is missing; verify the game files in Steam, then retry" >&2; exit 1; }
cp build/qroute.idx "$x/qroute.idx"
if [ -f build/qroute.nav ]; then cp build/qroute.nav "$x/qroute.nav"; else rm -f "$x/qroute.nav"; fi
[ -f "$x/qroute.ini" ] || cp qroute.ini "$x/qroute.ini"
# The game gets a copy of the farm routes; the ones in routes/ are the real ones.
mkdir -p "$x/qroute-routes"; rm -f "$x/qroute-routes/"*.route
for r in routes/*.route; do [ -f "$r" ] && cp "$r" "$x/qroute-routes/"; done
cp build/libogg.dll "$x/libogg.dll.new" && mv "$x/libogg.dll.new" "$x/libogg.dll"
echo "Installed in $x"
