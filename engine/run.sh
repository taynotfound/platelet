#!/bin/sh
# Starts the WebKit helper for the browser, or with `vault` as first word the Bitwarden one, or with `push` the one for web push. WEBKIT_ROOT names a bundled `usr` tree whose
# libwebkit2gtk was made relocatable by relocate.py; without it the system's WebKit is used.
here=$(dirname "$(readlink -f "$0")")
helper=${PLATELET_HELPER:-$here/platelet-webkit}
[ -z "${WEBKIT_ROOT:-}" ] && [ -d "$here/usr" ] && WEBKIT_ROOT=$here/usr
# PLATELET_COPY=1 takes all pictures through plain memory, for a card whose buffers make trouble. See direct.c.
# Wayland keeps the clipboard from programs without a focused window; X11 does not.
[ -n "${DISPLAY:-}" ] && export GDK_BACKEND=x11
[ "${PLATELET_COPY:-}" = 1 ] && export WEBKIT_DMABUF_RENDERER_FORCE_SHM=1
# File and print dialogs are the desktop's own.
export GTK_USE_PORTAL=1
if [ -n "${WEBKIT_ROOT:-}" ]; then
    export WEBKIT_ROOT
    export LD_LIBRARY_PATH="$WEBKIT_ROOT/lib/x86_64-linux-gnu"
    # A packed Platelet brings its own media plugins, and the module that lets GLib speak TLS.
    if [ -d "$LD_LIBRARY_PATH/gstreamer-1.0" ]; then
        export GST_PLUGIN_SYSTEM_PATH_1_0="$LD_LIBRARY_PATH/gstreamer-1.0"
        export GST_PLUGIN_SCANNER_1_0="$WEBKIT_ROOT/libexec/gst-plugin-scanner"
        export GST_REGISTRY_1_0="${XDG_CACHE_HOME:-$HOME/.cache}/platelet/media-plugins.bin"
        export GIO_MODULE_DIR="$LD_LIBRARY_PATH/gio/modules"
        export XDG_DATA_DIRS="${XDG_DATA_DIRS:-/usr/local/share:/usr/share}:$WEBKIT_ROOT/share"
    fi
    # Films on the graphics card, if the reader wants it: its driver then reads what a site sends, so it is off
    # by itself, and the plugin lies apart where it is not even looked at.
    card=$LD_LIBRARY_PATH/gstreamer-1.0-card
    # The plugin needs a libva that is not older than 2.21, and would end the page's process with another.
    if [ -d "$card" ] && grep -qx 'card 1' "${XDG_CONFIG_HOME:-$HOME/.config}/platelet${PLATELET_PROFILE:+-$PLATELET_PROFILE}/settings" 2>/dev/null &&
        grep -qs vaMapBuffer2 /usr/lib/x86_64-linux-gnu/libva.so.2 /usr/lib64/libva.so.2 /usr/lib/libva.so.2; then
        export GST_PLUGIN_SYSTEM_PATH_1_0="$GST_PLUGIN_SYSTEM_PATH_1_0:$card"
        export GST_PLUGIN_FEATURE_RANK=vah264dec:MAX,vavp8dec:MAX,vavp9dec:MAX,vaav1dec:MAX
    fi
    cd "$WEBKIT_ROOT" || exit 1
fi
PLATELET_PROXY=$(sed -n 's/^proxy //p' "${XDG_CONFIG_HOME:-$HOME/.config}/platelet${PLATELET_PROFILE:+-$PLATELET_PROFILE}/settings" 2>/dev/null)
PLATELET_DNS=$(sed -n 's/^dns //p' "${XDG_CONFIG_HOME:-$HOME/.config}/platelet${PLATELET_PROFILE:+-$PLATELET_PROFILE}/settings" 2>/dev/null)
export PLATELET_PROXY PLATELET_DNS
. "$here/fonts.sh"
if [ "${1:-}" = vault ]; then exec "$here/platelet-vault"; fi
if [ "${1:-}" = push ]; then exec "$here/platelet-push" "$2"; fi
if [ "${1:-}" = sync ]; then exec "$here/platelet-vault" "$@"; fi
exec "$helper" "$@"
