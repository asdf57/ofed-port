#!/bin/bash
# Lab VM: Debian 12 cloud image overlay, user-mode net (ssh on localhost:2222), no host devices.
# Usage: vm.sh <vm-dir> [disk.qcow2]   (the disk is created as an overlay if missing)
set -euo pipefail
d=$1; disk=${2:-disk.qcow2}
cd "$d"
test -f "$disk" || qemu-img create -q -f qcow2 -F qcow2 -b debian-12-genericcloud-amd64.qcow2 "$disk" 16G
test -f seed.iso || genisoimage -quiet -output seed.iso -volid cidata -joliet -rock seed/user-data seed/meta-data
exec qemu-system-x86_64 -enable-kvm -machine q35 -cpu host -smp 4 -m 4096 \
  -drive file="$disk",if=virtio -drive file=seed.iso,if=virtio,media=cdrom \
  -netdev user,id=n0,hostfwd=tcp:127.0.0.1:2222-:22 -device virtio-net-pci,netdev=n0 \
  -nographic -serial file:serial.log -monitor none
