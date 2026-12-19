#!/bin/bash
#
# Build the bookworm OFED ISO and MFT tgz. Runs inside the ofed49-bookworm
# container, started by ../build.sh. The repo is mounted at /r; all paths are
# paths inside the container.
#
# Usage:
#   inner-build.sh <stock OFED tgz> <stock MFT tgz> <out dir> [firmware deb...]
#
# Inputs:
#   COLOR=1 in the environment turns on colored output.
#
# Outputs (in <out dir>):
#   MLNX_OFED_LINUX-4.9-7.1.0.0-bookworm-x86_64.iso
#   mft-4.15.1-9-bookworm-x86_64-deb.tgz
#   the firmware debs, copied as they are
#   SHA256SUMS
#

set -euo pipefail

ofed_tgz=$1
mft_tgz=$2
out_dir=$3
shift 3
firmware_debs=("$@")

SUFFIX=bookworm1 # added to the versions of the packages that are built again
BUNDLE=MLNX_OFED_LINUX-4.9-7.1.0.0-bookworm-x86_64
scripts_dir=$(dirname "$(realpath "$0")")
patches_dir=$(dirname "$scripts_dir")/patches
work_dir=$(mktemp -d)
debs_dir=$work_dir/debs

# --- output helpers ---------------------------------------------------------

if [ "${COLOR:-0}" = 1 ]; then
    bold=$'\e[1m'
    red=$'\e[31m'
    green=$'\e[32m'
    cyan=$'\e[36m'
    reset=$'\e[0m'
else
    bold=
    red=
    green=
    cyan=
    reset=
fi

# Print a step heading.
section() {
    echo
    echo "${bold}${cyan}==>${reset}${bold} $*${reset}"
}

# Print an error and stop.
fail() {
    echo "${bold}${red}error:${reset} $*" >&2
    exit 1
}

# Run a command with its output in a log; show the end of the log only if it fails.
run_logged() {
    local log_file=$1
    shift
    if ! "$@" >"$log_file" 2>&1; then
        tail -40 "$log_file"
        fail "$(basename "$1") failed (end of its log above)"
    fi
}

# --- steps ------------------------------------------------------------------

# Unpack the stock bundle, its source tarball and the pristine kernel source.
# Sets sources_dir to the MLNX_OFED_SRC-*/SOURCES directory.
unpack_sources() {
    local src_tgz
    section "unpack the stock bundle and its source tarball"
    tar -xzf "$ofed_tgz" -C "$work_dir"
    src_tgz=$(ls "$work_dir"/MLNX_OFED_LINUX-*/src/MLNX_OFED_SRC-*.tgz)
    tar -xzf "$src_tgz" -C "$work_dir"
    sources_dir=$(ls -d "$work_dir"/MLNX_OFED_SRC-*/SOURCES)
    tar -xzf "$sources_dir/mlnx-ofed-kernel_4.9.orig.tar.gz" -C "$work_dir/pristine"
}

# Build the patched mlnx-ofed-kernel debs.
build_kernel_debs() {
    section "mlnx-ofed-kernel-dkms, mlnx-ofed-kernel-utils (patches/mlnx-ofed-kernel-4.9-7.1.0.0)"
    run_logged "$work_dir/kernel.log" \
        "$scripts_dir/build-dkms-deb.sh" \
        "$work_dir/pristine/mlnx-ofed-kernel-4.9" \
        "$debs_dir" \
        "$SUFFIX"
}

# Build one deb for each other patches/<name>-<version>/ directory.
build_other_debs() {
    local patch_dir dir_name name version
    for patch_dir in "$patches_dir"/*/; do
        dir_name=$(basename "$patch_dir")
        case "$dir_name" in
            mlnx-ofed-kernel-* | installer)
                continue
                ;;
        esac
        name=${dir_name%-*}
        version=${dir_name##*-}

        section "$name $version (patches/$dir_name)"
        "$scripts_dir/build-src-deb.sh" \
            "$sources_dir/${name}_${version}.orig.tar.gz" \
            "$patch_dir" \
            "$debs_dir" \
            "$SUFFIX"
    done
}

# Build mstflint again, without changes, so that it links OpenSSL 3.
build_mstflint_deb() {
    section "mstflint (rebuilt unchanged for OpenSSL 3)"
    run_logged "$work_dir/mstflint.log" \
        "$scripts_dir/build-mstflint-deb.sh" "$sources_dir" "$debs_dir"
}

# Make the OFED bundle with the new debs and write it as an ISO image.
make_ofed_iso() {
    section "OFED ISO"
    "$scripts_dir/make-bundle.sh" "$ofed_tgz" "$debs_dir" "$work_dir/bundle"
    genisoimage \
        -quiet \
        -r \
        -J \
        -V MLNX_OFED_4.9_BOOKWORM \
        -o "$out_dir/$BUNDLE.iso" \
        "$work_dir/bundle/$BUNDLE"
}

# Make the MFT tgz: the stock MFT with the patched kernel-mft-dkms deb.
make_mft_tgz() {
    local mft_dir mft_name stock_kernel_deb
    section "MFT tgz (stock MFT with the patched kernel-mft-dkms)"
    mkdir -p "$work_dir/mft"
    tar -xzf "$mft_tgz" -C "$work_dir/mft"
    mft_dir=$(ls -d "$work_dir"/mft/mft-*-x86_64-deb)
    # For example: mft-4.15.1-9-bookworm-x86_64-deb
    mft_name=$(basename "$mft_dir" -x86_64-deb)-bookworm-x86_64-deb

    # install.sh finds the deb by its exact file name: keep the name, replace the content.
    stock_kernel_deb=$(ls "$mft_dir"/SDEBS/kernel-mft-dkms_*_all.deb)
    cp "$debs_dir"/kernel-mft-dkms_*.deb "$stock_kernel_deb"

    mv "$mft_dir" "$work_dir/mft/$mft_name"
    tar -czf "$out_dir/$mft_name.tgz" -C "$work_dir/mft" "$mft_name"
}

# Copy the firmware debs to the output directory as they are.
copy_firmware() {
    local deb
    for deb in ${firmware_debs[@]+"${firmware_debs[@]}"}; do
        section "firmware passthrough: $(basename "$deb")"
        cp "$deb" "$out_dir/"
    done
}

# Write SHA256SUMS for all the outputs.
write_checksums() {
    (
        cd "$out_dir"
        sha256sum -- * >SHA256SUMS
    )
}

# Print the outputs with their sizes.
print_outputs() {
    echo
    echo "${bold}${green}==> done.${reset} Outputs in out/:"
    echo
    # shellcheck disable=SC2012 # ls -lh gives the sizes in human-readable form; the names are known
    ls -lh "$out_dir" | tail -n +2 | awk '{ printf "    %6s  %s\n", $5, $9 }'
    echo
}

# --- main -------------------------------------------------------------------

mkdir -p "$out_dir" "$debs_dir" "$work_dir/pristine"
unpack_sources
build_kernel_debs
build_other_debs
build_mstflint_deb
rm -f "$debs_dir"/*-dbgsym_*.deb
make_ofed_iso
make_mft_tgz
copy_firmware
write_checksums
rm -rf "$work_dir"
print_outputs
