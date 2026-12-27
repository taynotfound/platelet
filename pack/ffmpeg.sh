#!/bin/sh
# Fetches the source of the ffmpeg.dll beside Electron, as its licence (LGPL) asks: ffmpeg.sh OUT_FOLDER
# The commit is `ffmpeg_revision` in the DEPS of the Chromium that Electron 45.8.2 names (156.0.8078.159).
# Look it up again whenever ELECTRON_URL in .github/workflows/windows.yml changes. Git checks it by its hash.
set -eu
commit=9db86ce5b5b454dfc96c435f9f0723012980c37f
mkdir -p "$1"; out=$(readlink -f "$1")
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
git init -q "$work"
git -C "$work" fetch -q --depth 1 https://chromium.googlesource.com/chromium/third_party/ffmpeg "$commit"
git -C "$work" archive --format=tar.gz --prefix=ffmpeg-chromium/ -o "$out/ffmpeg-chromium-$commit.tar.gz" "$commit"
