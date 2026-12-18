#!/bin/bash
# Apply the bookworm/5.15 patch series to a pristine mlnx-ofed-kernel 4.9-7.1.0.0 tree.
# Usage: apply-patches.sh <mlnx-ofed-kernel-src-dir> [patch-dir]
#  - pre-configure/*.patch are applied now (build system + compat layer)
#  - backports/*.patch are copied into the tree's backports/ so OFED's own
#    configure (ofed_patch.sh) applies them after its stock backports
#  - compat/configure is regenerated because rdma.m4 changed
set -euo pipefail
src=$(realpath "$1")
here=$(dirname "$(realpath "$0")")
pdir=${2:-$here/../patches/mlnx-ofed-kernel-4.9-7.1.0.0}
cd "$src"
for p in "$pdir"/pre-configure/*.patch; do
  echo "pre-configure: $(basename "$p")"
  patch -p1 --no-backup-if-mismatch -s < "$p"
done
for p in "$pdir"/backports/*.patch; do
  echo "backport: $(basename "$p")"
  cp "$p" backports/
done
(cd compat && ./autogen.sh > /dev/null)
echo "patched $src"
