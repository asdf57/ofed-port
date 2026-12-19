#!/bin/bash
#
# Start the lab VM: a Debian 12 cloud image overlay, user-mode network (ssh
# on localhost:2222), no host devices. The serial console goes to serial.log.
#
# Usage:
#   vm.sh <vm-dir> [disk.qcow2]
#
# Inputs (in <vm-dir>):
#   debian-12-genericcloud-amd64.qcow2   the base image
#   seed/user-data, seed/meta-data       cloud-init data
#   [disk.qcow2]                         the overlay disk, default: disk.qcow2;
#                                        made from the base image if missing
#
# Outputs (in <vm-dir>):
#   the overlay disk and seed.iso (if missing), serial.log
#

set -euo pipefail

vm_dir=$1
disk=${2:-disk.qcow2}

# Make the overlay disk if it does not exist.
create_disk() {
    if [ ! -f "$disk" ]; then
        qemu-img create -q \
            -f qcow2 \
            -F qcow2 \
            -b debian-12-genericcloud-amd64.qcow2 \
            "$disk" \
            16G
    fi
}

# Make the cloud-init seed ISO if it does not exist.
create_seed_iso() {
    if [ ! -f seed.iso ]; then
        genisoimage -quiet \
            -output seed.iso \
            -volid cidata \
            -joliet \
            -rock \
            seed/user-data \
            seed/meta-data
    fi
}

# Replace this shell with the VM.
start_vm() {
    # shellcheck disable=SC2054 # the commas are part of the qemu option values
    local qemu_options=(
        -enable-kvm
        -machine q35
        -cpu host
        -smp 4
        -m 4096
        -drive "file=$disk,if=virtio"
        -drive file=seed.iso,if=virtio,media=cdrom
        -netdev user,id=n0,hostfwd=tcp:127.0.0.1:2222-:22
        -device virtio-net-pci,netdev=n0
        -nographic
        -serial file:serial.log
        -monitor none
    )
    exec qemu-system-x86_64 "${qemu_options[@]}"
}

cd "$vm_dir"
create_disk
create_seed_iso
start_vm
