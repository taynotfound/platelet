#!/bin/sh
# Builds Platelet for Windows on Linux and packs it: windows.sh LLVM_MINGW ELECTRON OUT_FOLDER
# LLVM_MINGW is an unpacked llvm-mingw, ELECTRON the unpacked electron-v*-win32-x64.zip of Electron's own releases.
# Makes OUT_FOLDER/Platelet, which runs from wherever it lies, and OUT_FOLDER/Platelet-windows-x64.zip.
set -eu
src=$(dirname "$(dirname "$(readlink -f "$0")")")
LLVM_MINGW=$(readlink -f "$1") electron=$(readlink -f "$2")
mkdir -p "$3"
out=$(readlink -f "$3")
app=$out/Platelet
export LLVM_MINGW CLANG_NATIVE="${BLOOD_CC:-clang}"
rm -rf "$app" "$out/Platelet-windows-x64.zip"
mkdir -p "$app/engine/media" "$app/licences"

cd "$src"
BLOOD_CC=$src/pack/clang-win blood build platelet.main --target windows-x64 -o "$app/platelet.exe"
"$LLVM_MINGW/bin/x86_64-w64-mingw32-clang" -std=c17 -Wall -Wextra -Werror -Os -s -municode -mwindows engine/win/start.c \
    -o "$app/engine/start.exe" -lcomdlg32 -lshell32 -lole32 -ladvapi32 -luser32
# Without this the browser would open with a console beside it.
python3 -I - "$app/platelet.exe" <<'END'
import struct, sys
with open(sys.argv[1], "r+b") as f:
    f.seek(0x3c); pe = struct.unpack("<I", f.read(4))[0]
    f.seek(pe)
    if f.read(4) != b"PE\0\0": sys.exit("not a program for Windows")
    f.seek(pe + 24 + 68); f.write(struct.pack("<H", 2))
END

# What main.js reads. The rest of engine/ belongs to the engines that only Linux has.
cp engine/media/*.js engine/media/package.json "$app/engine/media/"
# As engine/build.sh puts it together.
{ echo 'globalThis.plateletDark = MutationObserver => {'; cat engine/third_party/darkreader.js; echo '};'; cat engine/dark.js; } > "$app/engine/dark-all.js"
for f in motion.js keys.js keyrelay.js; do cp "engine/$f" "$app/engine/"; done
cp -r "$electron" "$app/engine/electron"

cp LICENSE THIRD_PARTY_NOTICES "$app/"
cp pkg/LICENSE-blood "$app/licences/blood-LICENSE"
cp engine/third_party/LICENSE-darkreader "$app/licences/darkreader-LICENSE"
cp "$electron/LICENSE" "$app/licences/electron-LICENSE"
cp "$electron/LICENSES.chromium.html" "$app/licences/"
cp "$LLVM_MINGW/LICENSE.TXT" "$app/licences/llvm-mingw-LICENSE.txt"

cd "$out"
python3 -I -c 'import shutil; shutil.make_archive("Platelet-windows-x64", "zip", ".", "Platelet")'
ls -l Platelet-windows-x64.zip
