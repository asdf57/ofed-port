#!/bin/bash
#
# Do a trial build of the MLNX_OFED 4.9 kernel stack against a prepared
# kernel tree. The build continues after errors (make -k), so that one run
# shows all the errors.
#
# Usage:
#   try-ofed.sh <ofed-src-dir> <kernel-dir> <out-dir> [jobs]
#
# Inputs:
#   <ofed-src-dir>   the OFED kernel tree (copied, not changed)
#   [jobs]           parallel make jobs, default: 5
#   KVER             kernel release; default: from <kernel-dir>
#   OFED_OPTS        configure options; default: from ofed_scripts/dkms_ofed
#
# Outputs (in <out-dir>, which is deleted first):
#   configure.log, make.log, built-modules.txt; a summary on stdout
#

# No -e: the summary is printed also when configure or make fails.
set -uo pipefail

src_dir=$1
kernel_dir=$2
out_dir=$3
jobs=${4:-5}

rm -rf "$out_dir"
cp -a "$src_dir" "$out_dir"
if ! cd "$out_dir"; then
    exit 1
fi

kernel_version=${KVER:-$(make -s -C "$kernel_dir" kernelrelease)}
ofed_options=${OFED_OPTS:-$(./ofed_scripts/dkms_ofed "$kernel_version" "$kernel_dir" get-config)}
echo "kver=$kernel_version opts=$ofed_options"

# The options are one string of words separated by spaces.
read -r -a configure_options <<<"$ofed_options"

./configure \
    --kernel-version="$kernel_version" \
    --kernel-sources="$kernel_dir" \
    ${configure_options[@]+"${configure_options[@]}"} \
    --with-njobs="$jobs" \
    >configure.log 2>&1
echo "configure exit=$?"

make -k -j"$jobs" >make.log 2>&1
echo "make exit=$?"

echo "errors=$(grep -c ' error: ' make.log)"
find . -name '*.ko' | sort >built-modules.txt
echo "modules=$(wc -l <built-modules.txt)"
