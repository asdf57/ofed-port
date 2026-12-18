#!/bin/bash
# Make a bookworm MLNX_OFED 4.9 bundle: the stock debian10 bundle with our patched
# mlnx-ofed-kernel-{dkms,utils} debs swapped in. mlnxofedinstall finds packages by file
# name in DEBS/<set>/ and installs them with dpkg -i, so a file swap is enough.
# Also swaps in mstflint rebuilt for OpenSSL 3 and applies patches/installer/*.patch.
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
for set in COMMON MLNX_LIBS UPSTREAM_LIBS; do
  rm -f DEBS/$set/mlnx-ofed-kernel-dkms_*.deb DEBS/$set/mlnx-ofed-kernel-utils_*.deb DEBS/$set/mstflint_*.deb
  cp "$debs"/mlnx-ofed-kernel-dkms_*.deb "$debs"/mlnx-ofed-kernel-utils_*.deb "$debs"/mstflint_*.deb DEBS/$set/
done
for p in "$here"/../patches/installer/*.patch; do
  patch -p1 --no-backup-if-mismatch < "$p"
done
echo bookworm > distro
echo "bundle at $out/$name"
