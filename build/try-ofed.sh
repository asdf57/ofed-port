#!/bin/bash
# Trial-build the MLNX_OFED 4.9 kernel stack against a prepared kernel tree.
# Usage: try-ofed.sh <pristine-ofed-dir> <kernel-dir> <out-dir> [jobs]
set -uo pipefail
src=$1; kdir=$2; out=$3; jobs=${4:-5}
rm -rf "$out"; cp -a "$src" "$out"; cd "$out"
kver=${KVER:-$(make -s -C "$kdir" kernelrelease)}
opts=${OFED_OPTS:-$(./ofed_scripts/dkms_ofed "$kver" "$kdir" get-config)}
echo "kver=$kver opts=$opts"
./configure --kernel-version="$kver" --kernel-sources="$kdir" $opts --with-njobs="$jobs" > configure.log 2>&1
echo "configure exit=$?"
make -k -j"$jobs" > make.log 2>&1
echo "make exit=$?"
echo "errors=$(grep -c ' error: ' make.log)"
find . -name '*.ko' | sort > built-modules.txt
echo "modules=$(wc -l < built-modules.txt)"
