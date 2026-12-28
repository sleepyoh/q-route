#!/usr/bin/env bash
# Load test and file test with Proton's Wine: no game, no window, a throwaway prefix. Usage: tests/wine.sh [GAME_DIR]
set -euo pipefail
cd "$(dirname "$0")/.."
source ./common.sh
find_game "${1:-}"
wine=""; for w in "$GAME"/../Proton*/files/bin/wine64 "$GAME"/../Proton*/files/bin/wine; do [ -x "$w" ] && wine="$w"; done
[ -n "$wine" ] || { echo "no Proton found next to the game" >&2; exit 1; }
work="$(mktemp -d)"
export WINEPREFIX="$work/prefix" WINEDEBUG=-all WINEDLLOVERRIDES="mscoree,mshtml,winemenubuilder.exe=d"
unset DISPLAY WAYLAND_DISPLAY
trap '"$(dirname "$wine")/wineserver" -k 2>/dev/null || true; sleep 1; rm -rf "$work"' EXIT
mkdir -p "$work/x64" "$work/link"
for f in "$GAME"/x64/*.dll build/qroute.nav; do ln -s "$(realpath "$f")" "$work/x64/"; done
rm "$work/x64/libogg.dll"; [ -e "$work/x64/libogg_real.dll" ] || ln -s "$(realpath "$GAME/x64/libogg.dll")" "$work/x64/libogg_real.dll"
cp build/libogg.dll build/loadtest.exe build/qroute.idx "$work/x64/"; cp build/linktest.exe build/qroute.idx "$work/link/"
rc=0
"$wine" wineboot -i >/dev/null 2>&1 || true
(cd "$work/link" && timeout 60 "$wine" ./linktest.exe) > "$work/link.txt" 2>&1 & link=$!
(cd "$work/x64" && timeout 60 "$wine" ./loadtest.exe) > "$work/load.txt" 2>&1 & load=$!
wait $link || rc=1; wait $load || rc=1
grep -hE '^(PASS|FAIL|vorbisfile)' "$work/link.txt" "$work/load.txt" || rc=1
cat "$work/x64/qroute.log" || rc=1
grep -q 'hooks installed' "$work/x64/qroute.log" || rc=1
exit $rc
