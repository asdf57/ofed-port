#!/bin/bash
# Build a kernel.org tree with Debian bookworm's kernel config (bookworm-like node kernel).
# Usage: prep-kernel-debian.sh <kernel-src-dir> <debian-config> [jobs]
# Tweaks for a lab build: reduced DWARF (disk), no BTF, no Debian signing keys.
set -euo pipefail
cd "$1"
make -s mrproper
cp "$2" .config
./scripts/config \
  --enable DEBUG_INFO --enable DEBUG_INFO_DWARF_TOOLCHAIN_DEFAULT --enable DEBUG_INFO_REDUCED \
  --disable DEBUG_INFO_BTF --disable DEBUG_INFO_NONE \
  --set-str SYSTEM_TRUSTED_KEYS "" --set-str SYSTEM_REVOCATION_KEYS "" \
  --disable MODULE_SIG_ALL --set-str MODULE_SIG_KEY "certs/signing_key.pem" \
  --set-str LOCALVERSION "-bookwormcfg"
make -s olddefconfig
make -j"${3:-14}" bzImage modules
echo "built $(make -s kernelrelease)"
