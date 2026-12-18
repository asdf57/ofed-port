#!/bin/bash
# Build patched mlnx-ofed-kernel-{dkms,utils} debs from the pristine source + our patch series.
# Usage: build-dkms-deb.sh <pristine-src-dir> <out-dir> [local-version-suffix]
set -euo pipefail
src=$(realpath "$1"); out=$(realpath -m "$2"); suffix=${3:-bookworm1}
here=$(dirname "$(realpath "$0")")
work=$(mktemp -d)
cp -a "$src" "$work/mlnx-ofed-kernel-4.9"
cd "$work/mlnx-ofed-kernel-4.9"
"$here/apply-patches.sh" .
rm -rf compat/autom4te.cache
ver=$(dpkg-parsechangelog -S Version)
DEBEMAIL="ofed-lab@localhost" DEBFULLNAME="ofed-lab" dch -b -v "${ver}.${suffix}" -D unstable \
  "Bookworm / kernel 5.15 patch series (pre-configure 0001-0006, backports 0300-0304)."
dpkg-buildpackage -b -us -uc -d > "$work/build.log" 2>&1 || { tail -40 "$work/build.log"; exit 1; }
mkdir -p "$out"
cp "$work"/*.deb "$out"/
ls -la "$out"
