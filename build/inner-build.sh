#!/bin/bash
# Runs inside the ofed49-bookworm container (see ../build.sh). Repo is mounted at /r.
# Usage: inner-build.sh <stock OFED tgz> <stock MFT tgz> <out-dir> [firmware deb...]   (paths under /r)
set -euo pipefail
in=$1; mft=$2; out=$3; shift 3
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

echo "== OFED ISO"
"$b"/make-bundle.sh "$in" "$work/debs" "$work/bundle"
name=MLNX_OFED_LINUX-4.9-7.1.0.0-bookworm-x86_64
genisoimage -quiet -r -J -V MLNX_OFED_4.9_BOOKWORM -o "$out/$name.iso" "$work/bundle/$name"

echo "== MFT tgz (stock MFT with the patched kernel-mft-dkms)"
mkdir -p "$work/mft"
tar -xzf "$mft" -C "$work/mft"
md=$(ls -d "$work"/mft/mft-*-x86_64-deb)
mver=$(basename "$md" -x86_64-deb)            # mft-4.15.1-9
stock_kdeb=$(ls "$md"/SDEBS/kernel-mft-dkms_*_all.deb)
# install.sh looks the deb up by this exact file name, so keep the name, swap the content
cp "$work"/debs/kernel-mft-dkms_*.deb "$stock_kdeb"
mname=${mver}-bookworm-x86_64-deb
mv "$md" "$work/mft/$mname"
( cd "$work/mft" && tar -czf "$out/$mname.tgz" "$mname" )

for fw in "$@"; do
  echo "== firmware passthrough: $(basename "$fw")"
  cp "$fw" "$out/"
done

( cd "$out" && sha256sum * > SHA256SUMS )
rm -rf "$work"
echo "== done"; ls -la "$out"
