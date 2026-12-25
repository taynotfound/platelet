#!/bin/sh
# Fetches the source of every library an AppImage carries, as their licences ask of whoever passes it on.
# sources.sh LIST OUT_FOLDER   LIST is licences/SOURCES.txt from the package. Needs `deb-src` lines for apt.
set -eu
list=$(readlink -f "$1"); mkdir -p "$2"; cd "$2"
missing=0
while IFS= read -r one; do
    [ -n "$one" ] || continue
    # Without --download-only it would unpack and patch each of them.
    apt-get source --download-only -qq "$one" || { echo "no source for $one" >&2; missing=$((missing + 1)); }
done < "$list"
echo "$(find . -name '*.dsc' | wc -l) sources, $missing missing"
[ "$missing" = 0 ]
