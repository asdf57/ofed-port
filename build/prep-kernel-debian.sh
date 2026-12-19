#!/bin/bash
#
# Build a kernel.org tree with the Debian bookworm kernel config, to get a
# kernel like the bookworm kernel. Changes for a lab build: reduced DWARF
# (less disk space), no BTF, no Debian signing keys.
#
# Usage:
#   prep-kernel-debian.sh <kernel-src-dir> <debian-config> [jobs]
#
# Inputs:
#   <debian-config>   the config-* file of a Debian bookworm kernel
#   [jobs]            parallel make jobs, default: 14
#
# Outputs (in the tree):
#   bzImage and the modules
#

set -euo pipefail

kernel_dir=$1
debian_config=$2
jobs=${3:-14}

config_changes=(
    --enable DEBUG_INFO
    --enable DEBUG_INFO_DWARF_TOOLCHAIN_DEFAULT
    --enable DEBUG_INFO_REDUCED
    --disable DEBUG_INFO_BTF
    --disable DEBUG_INFO_NONE
    --set-str SYSTEM_TRUSTED_KEYS ""
    --set-str SYSTEM_REVOCATION_KEYS ""
    --disable MODULE_SIG_ALL
    --set-str MODULE_SIG_KEY "certs/signing_key.pem"
    --set-str LOCALVERSION "-bookwormcfg"
)

cd "$kernel_dir"
make -s mrproper
cp "$debian_config" .config
./scripts/config "${config_changes[@]}"
make -s olddefconfig
make -j"$jobs" bzImage modules
echo "built $(make -s kernelrelease)"
