#!/bin/bash
#
# One-step build of MLNX_OFED 4.9 LTS + MFT for Debian 12 (bookworm),
# for ConnectX-3 / ConnectX-3 Pro (mlx4). Needs only docker.
#
# Inputs (put in inputs/, all unmodified):
#   MLNX_OFED_LINUX-4.9-7.1.0.0-debian10.0-x86_64.tgz   NVIDIA; carries every source package
#   mft-4.15.1-9-x86_64-deb.tgz                         NVIDIA; the MFT release for OFED 4.9-7.1.0.0
#   firmware-nic-*.deb                                  optional, vendor firmware; copied to out/ as is
#
# Usage:
#   ./build.sh                  (NO_COLOR=1 ./build.sh for plain output)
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
PLATFORM=linux/amd64        # x86_64 packages; on Apple silicon this runs under emulation

here=$(cd "$(dirname "$0")" && pwd)
inputs=$here/inputs
out=$here/out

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

say() {
    echo
    echo "${bold}${cyan}==>${reset}${bold} $*${reset}"
}

die() {
    echo "${bold}${red}error:${reset} $*" >&2
    exit 1
}

# --- check inputs -----------------------------------------------------------

require_input() {
    if [ ! -f "$inputs/$1" ]; then
        die "missing inputs/$1"
    fi
}

require_input "$OFED_TGZ"
require_input "$MFT_TGZ"

# Optional vendor firmware packages, as paths inside the container.
firmware=()
for f in "$inputs"/firmware-nic-*.deb; do
    if [ -f "$f" ]; then
        firmware+=("/r/inputs/$(basename "$f")")
    fi
done

# --- build ------------------------------------------------------------------

say "build image $IMAGE ($PLATFORM)"
docker build --quiet --platform "$PLATFORM" --tag "$IMAGE" "$here/build" >/dev/null

rm -rf "$out"

# ${firmware[@]+...}: an empty array is "unbound" under set -u in macOS's bash 3.2
docker run --rm \
    --platform "$PLATFORM" \
    --user "$(id -u):$(id -g)" \
    --env HOME=/tmp \
    --env COLOR="$color" \
    --volume "$here":/r \
    --workdir /r \
    "$IMAGE" \
    /r/build/inner-build.sh \
        "/r/inputs/$OFED_TGZ" \
        "/r/inputs/$MFT_TGZ" \
        /r/out \
        ${firmware[@]+"${firmware[@]}"}
