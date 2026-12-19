#!/bin/bash
# One-step build of MLNX_OFED 4.9 LTS + MFT for Debian 12 (bookworm), ConnectX-3/-3 Pro (mlx4).
#
# Put in inputs/ (all from NVIDIA, unmodified):
#   MLNX_OFED_LINUX-4.9-7.1.0.0-debian10.0-x86_64.tgz   (carries every source package)
#   mft-4.15.1-9-x86_64-deb.tgz                         (the MFT release matching OFED 4.9-7.1.0.0)
#   optional: vendor firmware-nic-*.deb                  (copied to out/ unchanged; not built)
#
# Run:  ./build.sh            (needs only docker)
#
# Get in out/:
#   mft-4.15.1-9-bookworm-x86_64-deb.tgz          -> tar -xzf, cd, ./install.sh
#   MLNX_OFED_LINUX-4.9-7.1.0.0-bookworm-x86_64.iso -> mount -o ro,loop; ./mlnxofedinstall --force
#   firmware-nic-*.deb (if given), SHA256SUMS
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
inp=$here/inputs
out=$here/out

need() {
  local f=$inp/$1
  if [ ! -f "$f" ]; then
    echo "missing inputs/$1" >&2
    exit 1
  fi
}
need MLNX_OFED_LINUX-4.9-7.1.0.0-debian10.0-x86_64.tgz
need mft-4.15.1-9-x86_64-deb.tgz

fw=()
for f in "$inp"/firmware-nic-*.deb; do
  if [ -f "$f" ]; then
    fw+=("/r/inputs/$(basename "$f")")
  fi
done

docker build -q -t ofed49-bookworm "$here/build" >/dev/null
rm -rf "$out"
docker run --rm -u "$(id -u):$(id -g)" -e HOME=/tmp -v "$here":/r -w /r ofed49-bookworm \
  /r/build/inner-build.sh \
    /r/inputs/MLNX_OFED_LINUX-4.9-7.1.0.0-debian10.0-x86_64.tgz \
    /r/inputs/mft-4.15.1-9-x86_64-deb.tgz \
    /r/out "${fw[@]}"
