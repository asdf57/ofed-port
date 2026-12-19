#!/bin/bash
#
# Build the patched mlnx-ofed-kernel-dkms and mlnx-ofed-kernel-utils debs
# from the pristine source and the patch series.
#
# Usage:
#   build-dkms-deb.sh <pristine-src-dir> <out-dir> [local-version-suffix]
#
# Inputs:
#   <pristine-src-dir>       unpacked mlnx-ofed-kernel_4.9.orig.tar.gz (not changed)
#   [local-version-suffix]   added to the package version, default: bookworm1
#
# Outputs:
#   <out-dir>/*.deb
#

set -euo pipefail

src_dir=$(realpath "$1")
out_dir=$(realpath -m "$2")
version_suffix=${3:-bookworm1}
script_dir=$(dirname "$(realpath "$0")")
work_dir=$(mktemp -d)
tree_dir=$work_dir/mlnx-ofed-kernel-4.9

# Copy the source and apply the patch series.
prepare_tree() {
    cp -a "$src_dir" "$tree_dir"
    cd "$tree_dir"
    "$script_dir/apply-patches.sh" .
    rm -rf compat/autom4te.cache
}

# Add a changelog entry with the new package version.
add_changelog_entry() {
    local version
    version=$(dpkg-parsechangelog -S Version)
    DEBEMAIL="ofed-lab@localhost" DEBFULLNAME="ofed-lab" \
        dch -b \
        -v "${version}.${version_suffix}" \
        -D unstable \
        "Bookworm / kernel 5.15 patch series (pre-configure 0001-0006, backports 0300-0304)."
}

# Build the binary packages; show the end of the log if the build fails.
build_packages() {
    local log_file=$work_dir/build.log
    if ! dpkg-buildpackage -b -us -uc -d >"$log_file" 2>&1; then
        tail -40 "$log_file"
        exit 1
    fi
}

# Copy the debs to the output directory and list them.
copy_debs() {
    mkdir -p "$out_dir"
    cp "$work_dir"/*.deb "$out_dir"/
    ls -la "$out_dir"
}

prepare_tree
add_changelog_entry
build_packages
copy_debs
