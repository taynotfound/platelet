#!/bin/sh
# Builds platelet-webkit, platelet-vault, platelet-push and platelet-key into the folder given, or next to this script.
# With libwebkit2gtk-4.1-dev, libssl-dev and libgcrypt20-dev installed, pkg-config finds
# everything. Otherwise set WEBKIT_ROOT to a folder holding those packages' extracted `usr` tree.
set -eu
here=$(dirname "$(readlink -f "$0")")
out=${1:-$here}
mkdir -p "$out"
cc=${CC:-clang}
if [ -n "${WEBKIT_ROOT:-}" ]; then
    r=$WEBKIT_ROOT; l=$r/lib/x86_64-linux-gnu
    set -- -isystem "$r/include"
    for d in webkitgtk-4.1 gtk-3.0 pango-1.0 glib-2.0 harfbuzz cairo atk-1.0 gdk-pixbuf-2.0 libsoup-3.0 freetype2; do set -- "$@" -isystem "$r/include/$d"; done
    set -- "$@" -isystem "$l/glib-2.0/include" -L"$l" -Wl,-rpath,"$l" -Wl,--allow-shlib-undefined -Wl,--as-needed \
        -isystem "$r/include/x86_64-linux-gnu" -lcrypto -lgcrypt -lsqlite3 -lsoup-3.0 -lwebkit2gtk-4.1 -ljavascriptcoregtk-4.1 -lgtk-3 -lgdk-3 -lcairo -lgio-2.0 -lgobject-2.0 -lglib-2.0 -lm
else
    # shellcheck disable=SC2046
    set -- $(pkg-config --cflags --libs webkit2gtk-4.1 libcrypto libgcrypt sqlite3) -lm
fi
fault=$here/../pkg/ui/linux
for name in webkit vault push key; do
    more=
    [ $name = webkit ] && more="$here/ext.c $here/fetch.c $here/direct.c $here/song.c $here/move.c $here/signins.c $here/shelf.c $here/borrow.c $here/names.c $here/keys.c $here/keyway.c $here/policy.c $here/pip.c $here/resume.c $here/steer.c $here/guard.c $here/ime.c $here/lists.c -lm"
    [ $name = webkit ] || more="$here/names.c $here/lists.c"
    [ $name = push ] && more="$more $here/where.c $here/spell.c"
    [ $name = vault ] && more="$here/names.c $here/lists.c $here/borrow.c $here/sync.c"
    [ $name = key ] && more="$here/ctap.c $here/usb.c $here/phone.c $here/hybrid.c $here/qr.c $here/names.c $here/lists.c $here/${KEY_DEVICES:-devices.c}"
    case $name in webkit) part="full engine";; vault) part="passwords";; push) part="push messages";; *) part="security keys";; esac
    "$cc" -std=gnu17 -O2 -Wall -Wextra -Wl,--build-id "-DFAULT_PART=\"$part\"" "$here/$name.c" "$fault/fault.c" $more -o "$out/platelet-$name" "$@" &
done
"$cc" -std=gnu17 -O2 -Wall -Wextra -Wl,--build-id -DFAULT_FOLDER_ONLY "$here/cage.c" "$fault/fault.c" -o "$out/platelet-cage" &
"$cc" -std=gnu17 -O2 -Wall -Wextra -shared -fPIC -Wl,--build-id -DFAULT_PIPE '-DFAULT_PART="page"' "$here/films.c" "$fault/fault.c" -o "$out/films.so" &
"$cc" -std=gnu17 -O2 -Wall -Wextra -shared -fPIC "$here/page.c" -o "$out/page.so" "$@" &
wait
# In a bundled tree the cage stands where WebKit looks for its page process, and starts the real one.
if [ -n "${WEBKIT_ROOT:-}" ]; then
    page=$WEBKIT_ROOT/lib/x86_64-linux-gnu/webkit2gtk-4.1/WebKitWebProcess
    [ -e "$page.page" ] || cp "$page" "$page.page"
    cp --remove-destination "$out/platelet-cage" "$page"
    cp --remove-destination "$out/films.so" "${page%/*}/films.so"
    # A folder of its own, as WebKit loads whatever lies there.
    mkdir -p "${page%/*}/platelet"
    cp --remove-destination "$out/page.so" "${page%/*}/platelet/page.so"
fi

# Modules of extensions, see modules.js.
{ echo '((read, list) => {'; sed 's/\bexport \(const\|function\)/\1/g' "$here/third_party/module-lexer.js"; echo ';return ('; cat "$here/modules.js"; echo ')(parse, read, list) })'; } > "$out/modules-all.js"

# Dark mode for pages: the library sleeps in a function until `dark.js` wants it.
{ echo 'globalThis.plateletDark = MutationObserver => {'; cat "$here/third_party/darkreader.js"; echo '};'; cat "$here/dark.js"; } > "$out/dark-all.js"
