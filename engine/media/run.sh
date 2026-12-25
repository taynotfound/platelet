#!/bin/sh
# Starts the engine for calls and protected video. It is fetched when first wanted, so it lives
# among the reader's data; `$1` is the folder with the browser's socket.
here=$(dirname "$(readlink -f "$0")")
home=${PLATELET_MEDIA:-${XDG_DATA_HOME:-$HOME/.local/share}/platelet/media-engine}
[ -x "$home/electron" ] || exit 1
PLATELET_PROXY=$(sed -n 's/^proxy //p' "${XDG_CONFIG_HOME:-$HOME/.config}/platelet${PLATELET_PROFILE:+-$PLATELET_PROFILE}/settings" 2>/dev/null)
PLATELET_DNS=$(sed -n 's/^dns //p' "${XDG_CONFIG_HOME:-$HOME/.config}/platelet${PLATELET_PROFILE:+-$PLATELET_PROFILE}/settings" 2>/dev/null)
# An extension handles the connection. The browser says where its relay is; until then nothing is to go out.
if [ -z "$PLATELET_PROXY" ] && [ -f "$1/way" ]; then PLATELET_PROXY=$(cat "$1/way"); fi
export PLATELET_PROXY PLATELET_DNS
. "$here/../fonts.sh"
# Chromium keeps pages in a sandbox made of user namespaces. Some systems, Ubuntu among them, refuse
# those to programs they do not know, and then it would not start at all. A cage around the whole
# engine takes its place there: see cage.c.
if unshare --user --map-root-user true 2>/dev/null; then exec "$home/electron" "$here" "$@"; fi
own=${XDG_DATA_HOME:-$HOME/.local/share}/platelet${PLATELET_PROFILE:+-$PLATELET_PROFILE}/media
load=$(xdg-user-dir DOWNLOAD 2>/dev/null)
# Taken before the cache gets another place below.
lists=${XDG_CACHE_HOME:-$HOME/.cache}/platelet${PLATELET_PROFILE:+-$PLATELET_PROFILE}/lists
# Without folders of its own, the system answers with the home folder itself.
[ "${load:-$HOME}" = "$HOME" ] && load=$HOME/Downloads
# Chromium writes to the folder for settings before it hears of any other, and ends where it may not.
mkdir -p "$lists" "$own/tmp" "$own/cache" "$own/config" "$load"
export TMPDIR="$own/tmp" XDG_CACHE_HOME="$own/cache" XDG_CONFIG_HOME="$own/config" MESA_SHADER_CACHE_DIR="$own/cache" PLATELET_DOWNLOADS="$load"
export PLATELET_CAGE_OWN="$own:$load:$1" PLATELET_CAGE_SOCKETS="$1" PLATELET_CAGE_READ="$(readlink -f "$here/.."):$lists"
PLATELET_CAGE_BUS=$(PATH="$here/..:$PATH" command -v xdg-dbus-proxy)
export PLATELET_CAGE_BUS
# It would try a Wayland screen on the session's word alone, even where only X11 is offered.
[ -z "${WAYLAND_DISPLAY:-}" ] && set -- --ozone-platform=x11 "$here" "$@" || set -- "$here" "$@"
# The keyring is out of reach on purpose.
exec "$here/../platelet-cage" --engine "$home/electron" --no-sandbox --password-store=basic "$@"
