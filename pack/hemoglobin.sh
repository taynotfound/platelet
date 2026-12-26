#!/bin/sh
# Builds Hemoglobin, the engine for ordinary pages, from the commit in engine/hemoglobin.commit.
#   hemoglobin.sh OUT            the program, and its licences in OUT/hemoglobin
#   hemoglobin.sh --source OUT   its source, as one archive
# It is a program of its own under the GPL. Nothing of it goes into Platelet's code. Needs 9 GB of memory.
set -eu
from=https://github.com/taynotfound/Hemoglobin
commit=$(cat "$(dirname "$(readlink -f "$0")")/../engine/hemoglobin.commit")
only=; [ "$1" = --source ] && { only=1; shift; }
mkdir -p "$1"; out=$(readlink -f "$1")
dir=$(mktemp -d); trap 'rm -rf "$dir"' EXIT
cd "$dir"
git init -q .
git fetch -q --depth 1 "$from" "$commit"
git checkout -q FETCH_HEAD
if [ -n "$only" ]; then git archive --prefix="hemoglobin-$commit/" -o "$out/hemoglobin-$commit.tar.gz" HEAD; exit; fi
blood pkg fetch
blood build hemo.main --lto=thin -o "$out/hemo"
mkdir -p "$out/hemoglobin"
cp LICENSE *LICENSE.txt PLATELET.md "$out/hemoglobin/"
echo "$from/tree/$commit" > "$out/hemoglobin/SOURCE"
