#!/bin/sh
# Packs Platelet into one file: appimage.sh BROWSER ENGINE_FOLDER WGPU_LIBRARY APPIMAGETOOL RUNTIME OUT
# ENGINE_FOLDER is what engine/build.sh made, with `usr` naming the relocated WebKit tree.
# Media plugins and other libraries come from that tree if pack/webkit.sh filled it, the rest from this system,
# so the result needs a glibc at least as new as this system's.
set -eu
browser=$(readlink -f "$1") engine=$(readlink -f "$2") wgpu=$(readlink -f "$3")
tool=$(readlink -f "$4") runtime=$(readlink -f "$5") out=$(readlink -f "$6")
src=$(dirname "$(readlink -f "$0")")
arch=x86_64-linux-gnu
sys=/usr/lib/$arch
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
app=$dir/Platelet.AppDir
root=$app/engine/usr
libs=$root/lib/$arch
mkdir -p "$app/lib" "$libs/gstreamer-1.0" "$libs/gio/modules" "$root/share/glib-2.0/schemas" "$root/libexec"

cp "$browser" "$app/platelet"
cp "$wgpu" "$app/lib/libwgpu_native.so"
cp "$src/AppRun" "$src/platelet.desktop" "$src/platelet.svg" "$app/"
for f in run.sh platelet-webkit platelet-vault platelet-push platelet-key platelet-cage ext.js modules-all.js dark-all.js sponsor.js tube.js store.js tools.js ads.js typed.js gpu.js pip.js pip-page.js film.js sharp.js glow.js resume.js song.js song-page.js motion.js keys.js keyrelay.js guard.js fonts.sh push.sh default.sh; do cp "$engine/$f" "$app/engine/"; done
# The engine for ordinary pages is a program of its own under the GPL. Its source goes along with every release.
if [ -x "$engine/hemo" ]; then
    cp "$engine/hemo" "$src/../engine/swift.sh" "$app/engine/"
    mkdir -p "$app/licences/hemoglobin"
    cp "$engine/hemoglobin/"* "$app/licences/hemoglobin/"
else echo "no Hemoglobin here: ordinary pages open in the full engine" >&2; fi
mkdir -p "$app/engine/media"
cp /usr/bin/xdg-dbus-proxy "$app/engine/"
cp "$engine/media/main.js" "$engine/media/push.js" "$engine/media/where.js" "$engine/media/speller.js" "$engine/media/page.js" "$engine/media/caret.js" "$engine/media/passkeys.js" "$engine/media/guard.js" "$engine/media/guard-page.js" "$engine/media/package.json" "$engine/media/run.sh" "$app/engine/media/"

from=$engine/usr/lib/$arch
# Plugins have to be of the same make as the GStreamer that loads them.
media=$sys; [ -d "$from/gstreamer-1.0" ] && media=$from
cp -L "$from/libwebkit2gtk-4.1.so.0" "$from/libjavascriptcoregtk-4.1.so.0" "$libs/"
mkdir -p "$libs/webkit2gtk-4.1/injected-bundle"
cp "$from/webkit2gtk-4.1/WebKitNetworkProcess" "$from/webkit2gtk-4.1/WebKitWebProcess" "$from/webkit2gtk-4.1/WebKitWebProcess.page" "$from/webkit2gtk-4.1/films.so" "$from/webkit2gtk-4.1/WebKitGPUProcess" "$libs/webkit2gtk-4.1/"
mkdir -p "$libs/webkit2gtk-4.1/platelet" "$libs/enchant-2"
# Spell checking. The dictionaries are those of the system.
cp -L "$from/libenchant-2.so.2" "$libs/"
cp "$from/enchant-2/enchant_hunspell.so" "$libs/enchant-2/"
cp "$from/webkit2gtk-4.1/platelet/page.so" "$libs/webkit2gtk-4.1/platelet/"
cp "$from/webkit2gtk-4.1/injected-bundle/"*.so "$libs/webkit2gtk-4.1/injected-bundle/"

# What web video and sound need, and no more. H.264 comes from OpenH264, which is
# small; FFmpeg would add far more. AAC comes from Fraunhofer's decoder: FAAD is under the GPL, which does not go
# with Platelet's licence.
for p in alsa aom app audioconvert audiofx audioparsers audioresample autodetect coreelements \
    gio id3demux interleave isomp4 matroska mpg123 ogg opengl openh264 opus opusparse pbtypes playback \
    pulseaudio typefindfunctions videoconvertscale videofilter videoparsersbad volume vorbis vpx wavparse; do
    if [ -e "$media/gstreamer-1.0/libgst$p.so" ]; then cp "$media/gstreamer-1.0/libgst$p.so" "$libs/gstreamer-1.0/"
    else echo "no media plugin called $p here" >&2; fi
done
# Decoding on the graphics card, which the reader has to switch on. libva stays the system's, as it has to be as new
# as the drivers it loads. Where it is missing, the processor decodes.
if [ -e "$from/gstreamer-1.0-card/libgstva.so" ]; then cp -r "$from/gstreamer-1.0-card" "$libs/"; fi
# From the packages gstreamer1.0-fdkaac and libfdk-aac2: installed, or unpacked into FDKAAC_ROOT.
fdk=${FDKAAC_ROOT:-/usr}/lib/$arch
[ -e "$from/gstreamer-1.0/libgstfdkaac.so" ] && fdk=$from
cp "$fdk/gstreamer-1.0/libgstfdkaac.so" "$libs/gstreamer-1.0/"
cp -L "$fdk/libfdk-aac.so.2" "$libs/"
cp "$media/gstreamer1.0/gstreamer-1.0/gst-plugin-scanner" "$root/libexec/"
tls=$sys; [ -e "$from/gio/modules/libgiognutls.so" ] && tls=$from
cp "$tls/gio/modules/libgiognutls.so" "$libs/gio/modules/"
cp /usr/share/glib-2.0/schemas/org.gtk.Settings.*.xml "$root/share/glib-2.0/schemas/"
glib-compile-schemas "$root/share/glib-2.0/schemas"

# WebKit opens this one by name while it runs, so ldd does not list it, and aborts without it. A clean Ubuntu has none.
cp -L "$sys/libGLESv2.so.2" "$libs/"
# Belongs to the system it runs on: the C library, graphics drivers, and what those load themselves.
skip='^(ld-linux.*|libc|libm|libdl|libpthread|librt|libresolv|libutil|libanl|libstdc\+\+|libgcc_s|libGL|libGLX|libGLdispatch|libOpenGL|libEGL|libGLESv2|libgbm|libdrm|libva|libva-drm|libvulkan|libX11|libX11-xcb|libxcb|libxcb-dri3|libxcb-dri2|libwayland-client|libfontconfig|libfreetype|libharfbuzz|libexpat|libz|libasound|libcom_err)\.so'
gather() {
    into=$1; shift
    for f in "$@"; do LD_LIBRARY_PATH="$libs:$app/lib:$from" ldd "$f"; done | awk '$2 == "=>" && $3 ~ /^\// { print $3 }' | sort -u | while read -r lib; do
        name=$(basename "$lib")
        echo "$name" | grep -qE "$skip" && continue
        [ -e "$into/$name" ] || cp -L "$lib" "$into/$name"
    done
}
gather "$app/lib" "$app/platelet" "$app/lib/libwgpu_native.so"
gather "$libs" "$app/engine/platelet-webkit" "$app/engine/platelet-vault" "$app/engine/platelet-key" "$libs"/*.so* "$libs/webkit2gtk-4.1/"WebKit* "$libs/gstreamer-1.0"*/*.so "$libs/gio/modules/"*.so "$libs/enchant-2/"*.so "$root/libexec/gst-plugin-scanner"

# Only the plugin that decodes films on the graphics card uses libgstva, and run.sh leaves it out where the system
# has no fitting libva. Everything else has to do without.
missing=$(for f in "$app/platelet" "$app/engine/platelet-webkit" "$app/engine/platelet-vault" "$app/engine/platelet-key" "$libs"/*.so* "$libs/webkit2gtk-4.1/"WebKit* "$libs/gstreamer-1.0/"*.so; do
    case $(basename "$f") in libgstva-1.0.so*) continue;; esac
    LD_LIBRARY_PATH="$libs:$app/lib" ldd "$f" | grep 'not found' || true
done | sort -u)
[ -z "$missing" ] || { echo "libraries missing from the package:$missing" >&2; exit 1; }

# Of the packages that make up the tree, those with something in here.
packed=$dir/packed
if [ -f "$engine/usr/share/doc/owners" ]; then
    find "$app" -name '*.so*' -printf '%f\n' | sort -u | awk 'NR == FNR { has[$1]; next } $1 in has { print $2 }' - "$engine/usr/share/doc/owners" | sort -u
else ls "$engine/usr/share/doc"; fi | sed "s|^|$engine/usr/share/doc/|" > "$packed"
[ "$fdk" = "$from" ] || for p in libfdk-aac2 gstreamer1.0-fdkaac; do echo "${FDKAAC_ROOT:-/usr}/share/doc/$p"; done >> "$packed"

# Every program and library here comes with its licence.
mkdir -p "$app/licences"
find "$app" -name '*.so*' -type f | while read -r f; do
    # Those from the tree have theirs beside them.
    [ -e "$from/$(basename "$f")" ] && continue
    real=$(readlink -f "$sys/$(basename "$f")" 2>/dev/null) || continue
    for path in "$real" "/lib/$arch/$(basename "$real")"; do dpkg -S "$path" 2>/dev/null | head -1 | cut -d: -f1; done
done | sort -u | while read -r p; do [ -f "/usr/share/doc/$p/copyright" ] && cp -L "/usr/share/doc/$p/copyright" "$app/licences/$p"; done || true
for d in $(cat "$packed"); do [ -f "$d/copyright" ] && cp "$d/copyright" "$app/licences/$(basename "$d")"; done
cp -r "$src/../engine/third_party" "$app/licences/bundled-scripts"
cp /usr/share/doc/xdg-dbus-proxy/copyright "$app/licences/xdg-dbus-proxy"
cp "$src/licences/"* "$app/licences/"
# The files above point to these texts and do not hold them.
mkdir -p "$app/licences/texts"
for t in GPL-2 GPL-3 LGPL-2 LGPL-2.1 LGPL-3 MPL-1.1 MPL-2.0 Apache-2.0; do cp -L "/usr/share/common-licenses/$t" "$app/licences/texts/"; done
# Which source each library came from, for pack/sources.sh.
for d in "$app/licences/"*; do grep -q "/$(basename "$d")\$" "$packed" || dpkg-query -W -f '${source:Package}=${source:Version}\n' "$(basename "$d")" 2>/dev/null || true; done > "$app/licences/SOURCES.all"
# Packages that were only unpacked, WebKit among them, tell it in the first line of their change log.
for d in $(cat "$packed"); do
    [ -f "$d/changelog.Debian.gz" ] && zcat "$d/changelog.Debian.gz" 2>/dev/null | sed -n '1s/^\([^ ]*\) (\([^)]*\)).*/\1=\2/p'
done >> "$app/licences/SOURCES.all"
sort -u "$app/licences/SOURCES.all" > "$app/licences/SOURCES.txt"
rm "$app/licences/SOURCES.all"
cp "$src/../LICENSE" "$src/../THIRD_PARTY_NOTICES" "$app/licences/"
cp "$src/../pkg/LICENSE-blood" "$app/licences/blood"

# The browser was built with --symbols. The names of our own functions, by which pack/where.py reads crash reports. They leave with the next step.
names=${out%/*}/symbols
rm -rf "$names"; mkdir -p "$names"
for f in "$app/platelet" "$app"/engine/platelet-* "$libs/webkit2gtk-4.1/films.so"; do [ -f "$f" ] && nm -n --defined-only "$f" > "$names/$(basename "$f").txt" 2>/dev/null || true; done
tar -C "${out%/*}" -cJf "${out%/*}/symbols.tar.xz" symbols; rm -rf "$names"

find "$app" -type f \( -name '*.so*' -o -name 'WebKit*' -o -name 'platelet*' \) ! -name '*.svg' ! -name '*.desktop' -exec strip --strip-unneeded {} + 2>/dev/null || true
du -sh "$app" | cut -f1
ARCH=x86_64 "$tool" --appimage-extract-and-run --no-appstream --runtime-file "$runtime" "$app" "$out" 2>&1 | tail -3
