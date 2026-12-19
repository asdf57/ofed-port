#!/bin/bash
# One-step build of MLNX_OFED 4.9 LTS for Debian 12 (bookworm), ConnectX-3/-3 Pro (mlx4).
#
# Input : the stock MLNX_OFED_LINUX-4.9-7.1.0.0-debian10.0-x86_64.tgz (it carries the sources)
# Output: out/MLNX_OFED_LINUX-4.9-7.1.0.0-bookworm-x86_64.{tgz,iso} + SHA256SUMS
#         (out/patched-debs/ has the rebuilt packages, for reference)
# Needs : docker. Everything else runs in a debian:bookworm container.
#
# Usage : ./build.sh <MLNX_OFED_LINUX-4.9-7.1.0.0-debian10.0-x86_64.tgz> [out-dir]
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
in=$(realpath "$1")
out=$(realpath -m "${2:-$here/out}")
case "$in" in "$here"/*) ;; *) echo "put the input tgz inside $here (it is mounted into the container)"; exit 1;; esac
case "$out" in "$here"/*) ;; *) echo "out-dir must be inside $here"; exit 1;; esac
docker build -q -t ofed49-bookworm "$here/build" >/dev/null
rm -rf "$out"
docker run --rm -u "$(id -u):$(id -g)" -e HOME=/tmp -v "$here":/r -w /r ofed49-bookworm \
  /r/build/inner-build.sh "/r/${in#$here/}" "/r/${out#$here/}"
