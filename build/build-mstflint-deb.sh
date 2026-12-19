#!/bin/bash
#
# Build OFED 4.9's mstflint 4.14 deb again on bookworm. The stock deb links
# libssl1.1, which bookworm does not have. The version stays the same, so the
# OFED metapackages still accept it.
#
# Usage:
#   build-mstflint-deb.sh <MLNX_OFED_SRC SOURCES dir> <out-dir>
#
# Inputs:
#   <SOURCES dir>   has mstflint_4.14.0.orig.tar.gz
#
# Outputs:
#   <out-dir>/mstflint_*.deb
#

set -euo pipefail

sources_dir=$(realpath "$1")
out_dir=$(realpath -m "$2")
work_dir=$(mktemp -d)

# Unpack the source; it has its own debian/ directory.
unpack_source() {
    tar -xzf "$sources_dir"/mstflint_4.14.0.orig.tar.gz -C "$work_dir"
    cd "$work_dir"/mstflint-4.14.0
    ls -d debian >/dev/null
}

# Build the binary packages; show the end of the log if the build fails.
build_packages() {
    local log_file=$work_dir/build.log
    if ! dpkg-buildpackage -b -us -uc -d >"$log_file" 2>&1; then
        tail -60 "$log_file"
        exit 1
    fi
}

# Copy the mstflint deb to the output directory and list it.
copy_debs() {
    mkdir -p "$out_dir"
    cp "$work_dir"/mstflint_*.deb "$out_dir"/
    ls -la "$out_dir"/mstflint_*.deb
}

unpack_source
build_packages
copy_debs
