#!/bin/bash
# Rebuild one MLNX_OFED source package (from the bundle's MLNX_OFED_SRC .../SOURCES) with our patches.
# Usage: build-src-deb.sh <pkg_ver.orig.tar.gz> <patch-dir> <out-dir> [local-version-suffix]
set -euo pipefail
orig=$(realpath "$1"); pdir=$(realpath "$2"); out=$(realpath -m "$3"); suffix=${4:-bookworm1}
work=$(mktemp -d)
mkdir "$work/src"
tar -xzf "$orig" -C "$work/src" --strip-components=1
cd "$work/src"
for p in "$pdir"/*.patch; do
  patch -p1 --no-backup-if-mismatch < "$p"
done
ver=$(dpkg-parsechangelog -S Version)
DEBEMAIL="ofed-lab@localhost" DEBFULLNAME="ofed-lab" dch -b -v "${ver}.${suffix}" -D unstable \
  "Bookworm patches: $(ls "$pdir" | tr '\n' ' ')"
dpkg-buildpackage -b -us -uc -d > "$work/build.log" 2>&1 || { tail -40 "$work/build.log"; exit 1; }
mkdir -p "$out"
cp "$work"/*.deb "$out"/
ls "$work"/*.deb | xargs -n1 basename
