#!/bin/sh
# Builds a Blood site: build.sh ENTRY OUT_FOLDER, such as `build.sh hello.site /var/www/html`.
# Put the resulting site.wasm at the top of any web host, and blood://that.host/ shows it.
# Needs wasm-ld (package `lld`) on PATH, or BLOOD_WASM_LD.
set -eu
[ $# = 2 ] || { sed -n 2,4p "$0"; exit 2; }
mkdir -p "$2"
# Platelet's sandbox has no SIMD.
BLOOD_CPU=-mno-simd128 blood build "$1" --target wasm32-unknown-unknown --emit cdylib --opt s -o "$2/site.wasm"
