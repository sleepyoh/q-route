# Sets GAME to the Grim Dawn folder (argument, or found through Steam's library list).
find_game() {
  GAME="${1:-}"
  if [ -z "$GAME" ]; then
    local vdf lib
    for vdf in "$HOME/.local/share/Steam" "$HOME/.steam/steam" "$HOME/.var/app/com.valvesoftware.Steam/.local/share/Steam"; do
      [ -f "$vdf/steamapps/libraryfolders.vdf" ] || continue
      while read -r lib; do
        if [ -f "$lib/steamapps/common/Grim Dawn/x64/Game.dll" ]; then GAME="$lib/steamapps/common/Grim Dawn"; break 2; fi
      done < <(sed -n 's/.*"path"[[:space:]]*"\(.*\)".*/\1/p' "$vdf/steamapps/libraryfolders.vdf")
    done
  fi
  [ -f "$GAME/x64/Game.dll" ] || { echo "Grim Dawn not found; pass its folder as an argument" >&2; exit 1; }
}
game_running() { pgrep -f 'Grim Dawn\.exe' >/dev/null; }
is_ours() { grep -qaF 'qroute.idx' "$1"; }
