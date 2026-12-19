#!/bin/bash
# Make a bookworm MLNX_OFED 4.9 bundle: the stock debian10 bundle with every package found in
# <patched-debs-dir> swapped in (by package name), plus patches/installer/*.patch.
# mlnxofedinstall finds packages by file name in DEBS/<set>/ and installs them with dpkg -i,
# so a file swap is enough.
# Usage: make-bundle.sh <stock-bundle.tgz> <patched-debs-dir> <out-dir>
set -euo pipefail
tgz=$(realpath "$1"); debs=$(realpath "$2"); out=$(realpath -m "$3")
here=$(dirname "$(realpath "$0")")
name=MLNX_OFED_LINUX-4.9-7.1.0.0-bookworm-x86_64
mkdir -p "$out"; rm -rf "${out:?}/$name"
tmp=$(mktemp -d -p "$out")
tar -xzf "$tgz" -C "$tmp"
mv "$tmp"/MLNX_OFED_LINUX-* "$out/$name"; rmdir "$tmp"
cd "$out/$name"
for deb in "$debs"/*.deb; do
  pkg=$(dpkg-deb -f "$deb" Package)
  for set in COMMON MLNX_LIBS UPSTREAM_LIBS; do
    if ls DEBS/$set/${pkg}_*.deb >/dev/null 2>&1; then
      rm -f DEBS/$set/${pkg}_*.deb
      cp "$deb" DEBS/$set/
    fi
  done
  echo "swapped $pkg"
done
for p in "$here"/../patches/installer/*.patch; do
  patch -p1 --no-backup-if-mismatch < "$p"
done
# Built-in installer switch: accept the running distro (the debian12 tweaks live in the patches).
echo skip-distro-check > distro
echo "bundle at $out/$name"
