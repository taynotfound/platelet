#!/bin/sh
# Fetches the source of every library an AppImage carries, as their licences ask of whoever passes it on.
# sources.sh LIST OUT_FOLDER   LIST is licences/SOURCES.txt from the package. Needs `deb-src` lines for apt.
# What came from Debian by pack/webkit.sh is fetched there.
set -eu
here=$(dirname "$(readlink -f "$0")")
list=$(readlink -f "$1"); mkdir -p "$2"; cd "$2"
missing=0
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
debian=$("$here/debian.sh" "$work")
while IFS= read -r one; do
    [ -n "$one" ] || continue
    # Without --download-only it would unpack and patch each of them.
    apt-get source --download-only -qq "$one" 2>/dev/null ||
        APT_CONFIG=$debian apt-get source --download-only -qq "$one" || { echo "no source for $one" >&2; missing=$((missing + 1)); }
done < "$list"
echo "$(find . -name '*.dsc' | wc -l) sources, $missing missing"
[ "$missing" = 0 ]
