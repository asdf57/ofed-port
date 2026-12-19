#!/bin/bash
# Runs inside the ofed49-bookworm container (see ../build.sh). Repo is mounted at /r.
# Usage: inner-build.sh <stock-bundle.tgz (path under /r)> <out-dir (under /r)>
set -euo pipefail
in=$1; out=$2
suffix=bookworm1
b=/r/build
work=$(mktemp -d)
mkdir -p "$out"
echo "== unpack stock bundle and its source tarball"
tar -xzf "$in" -C "$work"
srctgz=$(ls "$work"/MLNX_OFED_LINUX-*/src/MLNX_OFED_SRC-*.tgz)
tar -xzf "$srctgz" -C "$work"
S=$(ls -d "$work"/MLNX_OFED_SRC-*/SOURCES)
mkdir -p "$work/pristine" "$work/debs"
tar -xzf "$S"/mlnx-ofed-kernel_4.9.orig.tar.gz -C "$work/pristine"

echo "== mlnx-ofed-kernel-{dkms,utils} (patches/mlnx-ofed-kernel-4.9-7.1.0.0)"
"$b"/build-dkms-deb.sh "$work/pristine/mlnx-ofed-kernel-4.9" "$work/debs" "$suffix" > "$work/kernel.log" 2>&1 \
  || { tail -40 "$work/kernel.log"; exit 1; }

for pd in /r/patches/*/; do
  pkg=$(basename "$pd")
  case "$pkg" in mlnx-ofed-kernel-*|installer) continue;; esac
  name=${pkg%-*}; ver=${pkg##*-}
  echo "== $name $ver (patches/$pkg)"
  "$b"/build-src-deb.sh "$S/${name}_${ver}.orig.tar.gz" "$pd" "$work/debs" "$suffix"
done

echo "== mstflint (rebuilt for OpenSSL 3)"
"$b"/build-mstflint-deb.sh "$S" "$work/debs" > "$work/mstflint.log" 2>&1 || { tail -40 "$work/mstflint.log"; exit 1; }
rm -f "$work"/debs/*-dbgsym_*.deb

echo "== bundle"
"$b"/make-bundle.sh "$in" "$work/debs" "$work/bundle"
name=MLNX_OFED_LINUX-4.9-7.1.0.0-bookworm-x86_64
( cd "$work/bundle" && tar -czf "$out/$name.tgz" "$name" )
genisoimage -quiet -r -J -V MLNX_OFED_4.9_BOOKWORM -o "$out/$name.iso" "$work/bundle/$name"
cp "$work"/debs/*.deb "$out"/ 2>/dev/null || true
mkdir -p "$out/patched-debs" && mv "$out"/*.deb "$out/patched-debs/"
( cd "$out" && sha256sum "$name.tgz" "$name.iso" > SHA256SUMS )
rm -rf "$work"
echo "== done"; ls -la "$out"
