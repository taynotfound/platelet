#!/bin/sh
# Fetches the current WebKitGTK with the libraries and media plugins that go with it: webkit.sh TREE WORK_FOLDER
#
# Ubuntu 24.04 stays on the 2.52 line, which lacks the fixes of the advisories WSA-2026-0006 to 0008. Debian 13
# follows the line that WebKit's makers still mend. Its build asks for glibc 2.38, less than Ubuntu 24.04 has, so
# the package goes on running wherever it did. What is newer than Ubuntu's comes along in the tree.
set -eu
here=$(dirname "$(readlink -f "$0")")
mkdir -p "$1" "$2"; tree=$(readlink -f "$1") work=$(readlink -f "$2")
arch=x86_64-linux-gnu
APT_CONFIG=$("$here/debian.sh" "$work/apt"); export APT_CONFIG
# apt picks what these need, as if for an empty system.
apt-get install -qq --download-only -y libwebkit2gtk-4.1-0 enchant-2 glib-networking gstreamer1.0-plugins-base \
    gstreamer1.0-plugins-good gstreamer1.0-plugins-bad gstreamer1.0-alsa gstreamer1.0-pulseaudio \
    gstreamer1.0-gl gstreamer1.0-fdkaac >&2
rm -rf "$work/all" "$work/owners"; mkdir -p "$work/all"
for deb in "$work"/apt/cache/archives/*.deb; do
    # The C and C++ libraries and the graphics drivers belong to the system it runs on.
    case ${deb##*/} in
        libc6_*|libstdc++6_*|libgcc-s1_*|gcc-*|libc-*|mesa-*|libgl1*|libgl[ev]*|libglx*|libopengl*|libegl*|libgbm*|libdrm*|libva2_*|libva-*|libvulkan*|libllvm*|libx11*|libxcb*|libwayland*) continue ;;
    esac
    dpkg-deb -x "$deb" "$work/all"
    # Which package each library is from, for the licences: only a part of all this is packed.
    name=${deb##*/}; name=${name%%_*}
    dpkg-deb -c "$deb" | awk -v p="$name" '$6 ~ /\.so[.0-9]*$/ { n = split($6, a, "/"); print a[n], p }' >> "$work/owners"
done
mkdir -p "$tree/lib/$arch" "$tree/share/doc" "$tree/libexec"
cp -a "$work/all/usr/lib/$arch/." "$tree/lib/$arch/"
# PulseAudio's inner library lies in a folder that only the system's loader knows.
cp -a "$work/all/usr/lib/$arch/pulseaudio/"libpulsecommon-*.so "$tree/lib/$arch/"
# Lies apart, see engine/run.sh.
mkdir -p "$tree/lib/$arch/gstreamer-1.0-card"
mv "$tree/lib/$arch/gstreamer-1.0/libgstva.so" "$tree/lib/$arch/gstreamer-1.0-card/"
cp -a "$work/all/usr/share/doc/." "$tree/share/doc/"
cp "$work/owners" "$tree/share/doc/owners"
cp "$tree/lib/$arch/gstreamer1.0/gstreamer-1.0/gst-plugin-scanner" "$tree/libexec/"
for lib in libwebkit2gtk-4.1 libjavascriptcoregtk-4.1; do ln -sf "$lib.so.0" "$tree/lib/$arch/$lib.so"; done
python3 "$here/../engine/relocate.py" "$tree/lib/$arch/libwebkit2gtk-4.1.so.0"
python3 "$here/../engine/relocate.py" "$tree/lib/$arch/libenchant-2.so.2"
rm -rf "$work/all"
echo "WebKitGTK $(zcat "$tree/share/doc/libwebkit2gtk-4.1-0/changelog.Debian.gz" | sed -n '1s/.*(\(.*\)).*/\1/p')"
