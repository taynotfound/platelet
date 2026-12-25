#!/bin/sh
# Puts Platelet into the desktop's menu and makes it the program for web links.
here=$(dirname "$(readlink -f "$0")")
# An AppImage is mounted somewhere new on each start, so the entry names the file itself.
program=${APPIMAGE:-$(readlink -f "$here/../platelet")}
data=${XDG_DATA_HOME:-$HOME/.local/share}
mkdir -p "$data/applications" "$data/icons/hicolor/scalable/apps" || exit 1
for icon in "$here/../platelet.svg" "$here/../pack/platelet.svg"; do [ -f "$icon" ] && cp "$icon" "$data/icons/hicolor/scalable/apps/platelet.svg" && break; done
cat > "$data/applications/platelet.desktop" <<X
[Desktop Entry]
Type=Application
Name=Platelet
Comment=A small Material 3 web browser
Exec="$program" %u
Icon=platelet
Categories=Network;WebBrowser;
MimeType=text/html;x-scheme-handler/http;x-scheme-handler/https;
Terminal=false
X
update-desktop-database "$data/applications" 2>/dev/null

# `xdg-settings` gives up on a KDE without qtpaths, and puts the old browser back. GLib's own tool
# writes the same file and asks no other program.
for kind in x-scheme-handler/http x-scheme-handler/https text/html; do
    gio mime "$kind" platelet.desktop >/dev/null 2>&1 || { xdg-settings set default-web-browser platelet.desktop; exit; }
done
gio mime x-scheme-handler/https | grep -q 'platelet.desktop'
