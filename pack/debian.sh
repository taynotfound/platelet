#!/bin/sh
# Sets up an apt of its own for Debian's packages in FOLDER and prints what APT_CONFIG has to be. The system's
# own apt is neither read nor changed, and no root is needed.
set -eu
mkdir -p "$1"; at=$(readlink -f "$1")
mkdir -p "$at/state/lists/partial" "$at/cache/archives/partial" "$at/etc/none" "$at/keys"
: > "$at/state/status"
# apt checks every package against these two keys, which are pinned here.
key() {
    [ -s "$at/keys/$1" ] || curl -fsSL -o "$at/keys/$1" "https://ftp-master.debian.org/keys/$1"
    echo "$2  $at/keys/$1" | sha256sum -c --quiet >&2
}
key archive-key-13.asc 6f1d277429dd7ffedcc6f8688a7ad9a458859b1139ffa026d1eeaadcbffb0da7
key archive-key-13-security.asc 844c07d242db37f283afab9d5531270a0550841e90f9f1a9c3bd599722b808b7
cat > "$at/etc/sources.list" <<END
deb [signed-by=$at/keys/archive-key-13.asc] https://deb.debian.org/debian trixie main contrib non-free
deb-src [signed-by=$at/keys/archive-key-13.asc] https://deb.debian.org/debian trixie main contrib non-free
deb [signed-by=$at/keys/archive-key-13-security.asc] https://deb.debian.org/debian-security trixie-security main
deb-src [signed-by=$at/keys/archive-key-13-security.asc] https://deb.debian.org/debian-security trixie-security main
END
cat > "$at/apt.conf" <<END
APT::Architecture "amd64";
APT::Architectures { "amd64"; };
APT::Install-Recommends "false";
Dir::State "$at/state";
Dir::State::status "$at/state/status";
Dir::Cache "$at/cache";
Dir::Etc::sourcelist "$at/etc/sources.list";
Dir::Etc::sourceparts "$at/etc/none";
Dir::Etc::preferences "$at/etc/preferences";
Dir::Etc::preferencesparts "$at/etc/none";
Dir::Etc::trustedparts "$at/etc/none";
END
APT_CONFIG=$at/apt.conf apt-get update -qq >&2
echo "$at/apt.conf"
