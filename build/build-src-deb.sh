#!/bin/bash
#
# Build one MLNX_OFED source package again, with our patches. The source
# tarballs are in the bundle's MLNX_OFED_SRC-*/SOURCES directory.
#
# Usage:
#   build-src-deb.sh <pkg_ver.orig.tar.gz> <patch-dir> <out-dir> [local-version-suffix]
#
# Inputs:
#   <pkg_ver.orig.tar.gz>    the stock source tarball
#   <patch-dir>              *.patch, applied in name order with patch -p1
#   [local-version-suffix]   added to the package version, default: bookworm1
#
# Outputs:
#   <out-dir>/*.deb, and their file names on stdout
#

set -euo pipefail

orig_tarball=$(realpath "$1")
patch_dir=$(realpath "$2")
out_dir=$(realpath -m "$3")
version_suffix=${4:-bookworm1}
work_dir=$(mktemp -d)
tree_dir=$work_dir/src

# Unpack the source and apply the patches.
prepare_tree() {
    local patch_file
    mkdir "$tree_dir"
    tar -xzf "$orig_tarball" -C "$tree_dir" --strip-components=1
    cd "$tree_dir"
    for patch_file in "$patch_dir"/*.patch; do
        patch -p1 --no-backup-if-mismatch <"$patch_file"
    done
}

# Print the names of the files in the patch directory, each followed by a space.
patch_names() {
    local patch_file
    for patch_file in "$patch_dir"/*; do
        printf '%s ' "$(basename "$patch_file")"
    done
}

# Add a changelog entry with the new package version.
add_changelog_entry() {
    local version
    version=$(dpkg-parsechangelog -S Version)
    DEBEMAIL="ofed-lab@localhost" DEBFULLNAME="ofed-lab" \
        dch -b \
        -v "${version}.${version_suffix}" \
        -D unstable \
        "Bookworm patches: $(patch_names)"
}

# Build the binary packages; show the end of the log if the build fails.
build_packages() {
    local log_file=$work_dir/build.log
    if ! dpkg-buildpackage -b -us -uc -d >"$log_file" 2>&1; then
        tail -40 "$log_file"
        exit 1
    fi
}

# Copy the debs to the output directory and print their names.
copy_debs() {
    local deb
    mkdir -p "$out_dir"
    cp "$work_dir"/*.deb "$out_dir"/
    for deb in "$work_dir"/*.deb; do
        basename "$deb"
    done
}

prepare_tree
add_changelog_entry
build_packages
copy_debs
