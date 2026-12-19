#!/bin/bash
#
# Build MLNX_OFED 4.9 LTS and MFT for Debian 12 (bookworm), for ConnectX-3
# and ConnectX-3 Pro (mlx4), in one step. Needs only docker.
#
# Usage:
#   ./build.sh
#   NO_COLOR=1 ./build.sh       plain output, no colors
#
# Inputs (in inputs/, all unmodified):
#   MLNX_OFED_LINUX-4.9-7.1.0.0-debian10.0-x86_64.tgz   NVIDIA; has every source package
#   mft-4.15.1-9-x86_64-deb.tgz                         NVIDIA; the MFT release for OFED 4.9-7.1.0.0
#   firmware-nic-*.deb                                  optional, vendor firmware; copied to out/ as is
#
# Outputs (in out/):
#   mft-4.15.1-9-bookworm-x86_64-deb.tgz              tar -xzf, cd into it, ./install.sh
#   MLNX_OFED_LINUX-4.9-7.1.0.0-bookworm-x86_64.iso   mount -o ro,loop, ./mlnxofedinstall --force
#   firmware-nic-*.deb                                only if given as input
#   SHA256SUMS
#

set -euo pipefail

OFED_TGZ=MLNX_OFED_LINUX-4.9-7.1.0.0-debian10.0-x86_64.tgz
MFT_TGZ=mft-4.15.1-9-x86_64-deb.tgz
IMAGE=ofed49-bookworm
PLATFORM=linux/amd64 # x86_64 packages; on Apple silicon this runs under emulation

# Print the absolute path of the directory that holds this script.
script_directory() {
    if ! cd "$(dirname "$0")"; then
        exit 1
    fi
    pwd
}

repo_dir=$(script_directory)
inputs_dir=$repo_dir/inputs
out_dir=$repo_dir/out

# --- output helpers ---------------------------------------------------------

# Colors only on a terminal, and never when NO_COLOR is set.
color=0
if [ -t 1 ] && [ -z "${NO_COLOR:-}" ]; then
    color=1
fi

if [ "$color" = 1 ]; then
    bold=$'\e[1m'
    red=$'\e[31m'
    cyan=$'\e[36m'
    reset=$'\e[0m'
else
    bold=
    red=
    cyan=
    reset=
fi

# Print a step heading.
say() {
    echo
    echo "${bold}${cyan}==>${reset}${bold} $*${reset}"
}

# Print an error and stop.
die() {
    echo "${bold}${red}error:${reset} $*" >&2
    exit 1
}

# --- steps ------------------------------------------------------------------

# Stop if the input file $1 is not in inputs/.
require_input() {
    if [ ! -f "$inputs_dir/$1" ]; then
        die "missing inputs/$1"
    fi
}

# Set firmware_debs to the optional firmware packages, as paths inside the container.
find_firmware() {
    local deb
    firmware_debs=()
    for deb in "$inputs_dir"/firmware-nic-*.deb; do
        if [ -f "$deb" ]; then
            firmware_debs+=("/r/inputs/$(basename "$deb")")
        fi
    done
}

# Build the docker image that has the build tools.
build_image() {
    say "build image $IMAGE ($PLATFORM)"
    docker build \
        --quiet \
        --platform "$PLATFORM" \
        --tag "$IMAGE" \
        "$repo_dir/build" \
        >/dev/null
}

# Run build/inner-build.sh in the image, with the repo mounted at /r.
run_build() {
    rm -rf "$out_dir"

    # ${firmware_debs[@]+...}: an empty array is "unbound" under set -u in macOS's bash 3.2
    docker run --rm \
        --platform "$PLATFORM" \
        --user "$(id -u):$(id -g)" \
        --env HOME=/tmp \
        --env COLOR="$color" \
        --volume "$repo_dir":/r \
        --workdir /r \
        "$IMAGE" \
        /r/build/inner-build.sh \
        "/r/inputs/$OFED_TGZ" \
        "/r/inputs/$MFT_TGZ" \
        /r/out \
        ${firmware_debs[@]+"${firmware_debs[@]}"}
}

# --- main -------------------------------------------------------------------

require_input "$OFED_TGZ"
require_input "$MFT_TGZ"
find_firmware
build_image
run_build
