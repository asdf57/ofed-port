#!/bin/bash
#
# Runs inside the ofed49-bookworm container (started by ../build.sh).
# The repo is mounted at /r; all paths are paths inside the container.
#
# Usage:
#   inner-build.sh <stock OFED tgz> <stock MFT tgz> <out dir> [firmware deb...]
#

set -euo pipefail

ofed_tgz=$1
mft_tgz=$2
out=$3
shift 3
firmware=("$@")

SUFFIX=bookworm1                                  # appended to rebuilt package versions
BUNDLE=MLNX_OFED_LINUX-4.9-7.1.0.0-bookworm-x86_64
scripts=/r/build
work=$(mktemp -d)
debs=$work/debs

mkdir -p "$out" "$debs" "$work/pristine"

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

section() {
    echo
    echo "${bold}${cyan}==>${reset}${bold} $*${reset}"
}

fail() {
    echo "${bold}${red}error:${reset} $*" >&2
    exit 1
}

# Run a command with its output in a log; show the log's end only if it fails.
run_logged() {
    local log=$1
    shift
    if ! "$@" > "$log" 2>&1; then
        tail -40 "$log"
        fail "$(basename "$1") failed (end of its log above)"
    fi
}

# --- sources ----------------------------------------------------------------

section "unpack the stock bundle and its source tarball"
tar -xzf "$ofed_tgz" -C "$work"
tar -xzf "$(ls "$work"/MLNX_OFED_LINUX-*/src/MLNX_OFED_SRC-*.tgz)" -C "$work"
sources=$(ls -d "$work"/MLNX_OFED_SRC-*/SOURCES)
tar -xzf "$sources/mlnx-ofed-kernel_4.9.orig.tar.gz" -C "$work/pristine"

# --- packages ---------------------------------------------------------------

section "mlnx-ofed-kernel-dkms, mlnx-ofed-kernel-utils (patches/mlnx-ofed-kernel-4.9-7.1.0.0)"
run_logged "$work/kernel.log" \
    "$scripts/build-dkms-deb.sh" "$work/pristine/mlnx-ofed-kernel-4.9" "$debs" "$SUFFIX"

# Every other patches/<name>-<version>/ directory is one source package.
for patch_dir in /r/patches/*/; do
    pkg=$(basename "$patch_dir")
    case "$pkg" in
        mlnx-ofed-kernel-*|installer)
            continue
            ;;
    esac
    name=${pkg%-*}
    version=${pkg##*-}

    section "$name $version (patches/$pkg)"
    "$scripts/build-src-deb.sh" "$sources/${name}_${version}.orig.tar.gz" "$patch_dir" "$debs" "$SUFFIX"
done

section "mstflint (rebuilt unchanged for OpenSSL 3)"
run_logged "$work/mstflint.log" \
    "$scripts/build-mstflint-deb.sh" "$sources" "$debs"

rm -f "$debs"/*-dbgsym_*.deb

# --- OFED ISO ---------------------------------------------------------------

section "OFED ISO"
"$scripts/make-bundle.sh" "$ofed_tgz" "$debs" "$work/bundle"
genisoimage -quiet -r -J -V MLNX_OFED_4.9_BOOKWORM \
    -o "$out/$BUNDLE.iso" "$work/bundle/$BUNDLE"

# --- MFT tgz ----------------------------------------------------------------

section "MFT tgz (stock MFT with the patched kernel-mft-dkms)"
mkdir -p "$work/mft"
tar -xzf "$mft_tgz" -C "$work/mft"
mft_dir=$(ls -d "$work"/mft/mft-*-x86_64-deb)
mft_name=$(basename "$mft_dir" -x86_64-deb)-bookworm-x86_64-deb    # mft-4.15.1-9-bookworm-x86_64-deb

# install.sh looks the deb up by its exact file name: keep the name, swap the content.
stock_kernel_deb=$(ls "$mft_dir"/SDEBS/kernel-mft-dkms_*_all.deb)
cp "$debs"/kernel-mft-dkms_*.deb "$stock_kernel_deb"

mv "$mft_dir" "$work/mft/$mft_name"
tar -czf "$out/$mft_name.tgz" -C "$work/mft" "$mft_name"

# --- firmware passthrough ---------------------------------------------------

for deb in ${firmware[@]+"${firmware[@]}"}; do
    section "firmware passthrough: $(basename "$deb")"
    cp "$deb" "$out/"
done

# --- checksums --------------------------------------------------------------

(
    cd "$out"
    sha256sum -- * > SHA256SUMS
)
rm -rf "$work"

echo
echo "${bold}${green}==> done.${reset} Outputs in out/:"
echo
ls -lh "$out" | tail -n +2 | awk '{ printf "    %6s  %s\n", $5, $9 }'
echo
