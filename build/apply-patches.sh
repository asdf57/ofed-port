#!/bin/bash
#
# Apply the patch series to a pristine mlnx-ofed-kernel 4.9-7.1.0.0 tree.
#
# Usage:
#   apply-patches.sh <mlnx-ofed-kernel-src-dir> [patch-dir]
#
# Inputs:
#   <mlnx-ofed-kernel-src-dir>   the tree to patch; it is changed in place
#   [patch-dir]                  default: ../patches/mlnx-ofed-kernel-4.9-7.1.0.0
#
# Outputs (in the tree):
#   - pre-configure/*.patch are applied now (build system and compat layer).
#   - backports/*.patch are copied into the tree's backports/, so that OFED's
#     own configure (ofed_patch.sh) applies them after its stock backports.
#   - compat/configure is generated again, because rdma.m4 changed.
#

set -euo pipefail

src_dir=$(realpath "$1")
script_dir=$(dirname "$(realpath "$0")")
patch_dir=${2:-$script_dir/../patches/mlnx-ofed-kernel-4.9-7.1.0.0}

# Apply the pre-configure patches to the tree.
apply_pre_configure_patches() {
    local patch_file
    for patch_file in "$patch_dir"/pre-configure/*.patch; do
        echo "pre-configure: $(basename "$patch_file")"
        patch -p1 --no-backup-if-mismatch -s <"$patch_file"
    done
}

# Copy the backport patches into the tree's backports/ directory.
copy_backport_patches() {
    local patch_file
    for patch_file in "$patch_dir"/backports/*.patch; do
        echo "backport: $(basename "$patch_file")"
        cp "$patch_file" backports/
    done
}

# Generate compat/configure again.
regenerate_configure() {
    (
        cd compat
        ./autogen.sh >/dev/null
    )
}

cd "$src_dir"
apply_pre_configure_patches
copy_backport_patches
regenerate_configure
echo "patched $src_dir"
