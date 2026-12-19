#!/bin/bash
#
# Make a bookworm MLNX_OFED 4.9 bundle: the stock debian10 bundle, with each
# package found in <patched-debs-dir> put in place of the stock one (by
# package name), and with patches/installer/*.patch applied. mlnxofedinstall
# finds packages by file name in DEBS/<set>/ and installs them with dpkg -i,
# so it is sufficient to replace the files.
#
# Usage:
#   make-bundle.sh <stock-bundle.tgz> <patched-debs-dir> <out-dir>
#
# Outputs:
#   <out-dir>/MLNX_OFED_LINUX-4.9-7.1.0.0-bookworm-x86_64/
#

set -euo pipefail

stock_tgz=$(realpath "$1")
debs_dir=$(realpath "$2")
out_dir=$(realpath -m "$3")
script_dir=$(dirname "$(realpath "$0")")
BUNDLE=MLNX_OFED_LINUX-4.9-7.1.0.0-bookworm-x86_64
bundle_dir=$out_dir/$BUNDLE

# Unpack the stock bundle into <out-dir>/$BUNDLE.
unpack_stock_bundle() {
    local tmp_dir
    mkdir -p "$out_dir"
    rm -rf "${bundle_dir:?}"
    tmp_dir=$(mktemp -d -p "$out_dir")
    tar -xzf "$stock_tgz" -C "$tmp_dir"
    mv "$tmp_dir"/MLNX_OFED_LINUX-* "$bundle_dir"
    rmdir "$tmp_dir"
}

# Succeed if at least one file matches the glob pattern $1.
any_file_matches() {
    compgen -G "$1" >/dev/null
}

# In each package set that has the package, put each patched deb in place of the stock one.
replace_debs() {
    local deb package package_set
    for deb in "$debs_dir"/*.deb; do
        package=$(dpkg-deb -f "$deb" Package)
        for package_set in COMMON MLNX_LIBS UPSTREAM_LIBS; do
            if any_file_matches "DEBS/$package_set/${package}_*.deb"; then
                rm -f "DEBS/$package_set/$package"_*.deb
                cp "$deb" "DEBS/$package_set/"
            fi
        done
        echo "swapped $package"
    done
}

# Apply the installer patches.
patch_installer() {
    local patch_file
    for patch_file in "$script_dir"/../patches/installer/*.patch; do
        patch -p1 --no-backup-if-mismatch <"$patch_file"
    done
}

unpack_stock_bundle
cd "$bundle_dir"
replace_debs
patch_installer
# Built-in installer switch: accept the running distribution (the patches have the debian12 changes).
echo skip-distro-check >distro
echo "bundle at $bundle_dir"
