#!/usr/bin/env bash
# Remove Q-Route and restore the game's own file. Usage: ./uninstall.sh [GAME_DIR]
set -euo pipefail
cd "$(dirname "$0")"
source ./common.sh
find_game "${1:-}"
if game_running; then echo "Close Grim Dawn first." >&2; exit 1; fi
x="$GAME/x64"
if is_ours "$x/libogg.dll"; then mv "$x/libogg_real.dll" "$x/libogg.dll"; else rm -f "$x/libogg_real.dll"; fi
rm -f "$x/qroute.idx" "$x/qroute.nav" "$x/qroute.ini" "$x/qroute.log" "$x"/qroute.[1-5].log
rm -f "$x"/qroute-{trail,trail.1,status,cmd,route,run}.txt "$x"/qroute-routes/*.route
rmdir "$x/qroute-routes" 2>/dev/null || true
echo "Removed from $x"
