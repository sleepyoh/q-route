#!/bin/sh
# Add Grim Dawn Q-Route to the app menu, or take it away again. Usage: ./menu.sh [remove]
# The menu starts the program from this folder, so run it again only after moving the folder.
set -eu
dir="$(dirname "$(readlink -f "$0")")"; data="${XDG_DATA_HOME:-$HOME/.local/share}"
entry="$data/applications/qroute.desktop"; icon="$data/icons/hicolor/scalable/apps/qroute.svg"
if [ "${1:-}" = remove ]; then rm -f "$entry" "$icon"; echo "Grim Dawn Q-Route is out of the menu"; exit; fi
# As an argument on the Exec line: quoted, with the characters escaped that mean something there.
quote() { printf '"%s"' "$(printf %s "$1" | sed 's/[\\"`$]/\\&/g; s/%/%%/g; s/\\/\\\\/g')"; }
mkdir -p "$(dirname "$entry")" "$(dirname "$icon")"
cp "$dir/qroute.svg" "$icon"
cat > "$entry" <<END
[Desktop Entry]
Type=Application
Name=Grim Dawn Q-Route
Comment=Record farm routes and choose which ones the game shows
Exec=$(quote "$dir/qroute-app")
Icon=qroute
Terminal=false
Categories=Game;
StartupWMClass=qroute
END
touch "$data/icons/hicolor" # so that a running desktop notices the new icon
echo "Grim Dawn Q-Route is in the menu"
