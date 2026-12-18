#!/bin/bash
# Rebuild OFED 4.9's mstflint 4.14 deb on bookworm (the stock one links libssl1.1,
# which bookworm does not have). Same version, so the OFED metapackages still accept it.
# Usage: build-mstflint-deb.sh <MLNX_OFED_SRC SOURCES dir> <out-dir>
set -euo pipefail
src=$(realpath "$1"); out=$(realpath -m "$2")
work=$(mktemp -d)
tar -xzf "$src"/mstflint_4.14.0.orig.tar.gz -C "$work"
cd "$work"/mstflint-4.14.0
ls -d debian >/dev/null
dpkg-buildpackage -b -us -uc -d > "$work/build.log" 2>&1 || { tail -60 "$work/build.log"; exit 1; }
mkdir -p "$out"
cp "$work"/mstflint_*.deb "$out"/
ls -la "$out"/mstflint_*.deb
