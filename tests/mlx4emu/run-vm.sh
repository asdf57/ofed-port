#!/bin/bash
#
# run-vm.sh - boot a guest with the emulated ConnectX-3 Pro (mlx4-cx3pro).
#
# QEMU runs inside the mlx4emu-qemu container. Port 1 and port 2 of the card
# (netdevs p1 and p2) and the optional peer virtio-net NIC (PEER=1, MAC
# 52:54:00:77:00:01) share QEMU hub 1. The guest is reachable over SSH on
# 127.0.0.1:SSH_PORT. The QEMU monitor listens on OUT_DIR/mon.sock, for
# example "set_link p1 off" takes port 1 down. The card sits at function 0 of
# its own bus behind a PCIe root port, as on real hardware: mlx4_core maps
# VFs to ports by slot * 8 + function, so VF probing needs the PF at 00.0.
#
# Usage: run-vm.sh DISK SSH_PORT OUT_DIR [EXTRA_QEMU_ARGS...]
#   DISK and OUT_DIR are host paths inside the repository.
#
# Environment:
#   MLX4EMU_DEV=0     boot without the emulated card
#   MLX4EMU_TRACE=1   trace every command (2: also every packet)
#   PEER=1            add the peer NIC on the hub
#   MEM               guest memory in MiB (default 2048)
#
# Every run holds work/tests/vm.lock so only one test VM runs at a time.

set -euo pipefail

REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
readonly REPO_DIR
readonly QEMU_DIR="/r/work/qemu/qemu-11.1.3"
readonly LOCK_FILE="${REPO_DIR}/work/tests/vm.lock"
readonly IMAGE="mlx4emu-qemu"

usage() {
    echo "usage: $(basename "$0") DISK SSH_PORT OUT_DIR [EXTRA_QEMU_ARGS...]" >&2
    exit 2
}

# Map a host path under the repository to its path in the container (/r/...).
container_path() {
    local host_path="$1"

    echo "/r${host_path#"${REPO_DIR}"}"
}

# Write an SMBIOS type 41 (onboard device) record for the card: Ethernet,
# instance 1, segment 0, bus 1, device/function 00.0. The firmware gives the
# first root port's secondary bus number 1, so udev names the ports eno1 and
# eno1d1. QEMU's own "-smbios type=41,pcidev=..." cannot be used: it records
# the bus number before the firmware assigns it.
write_onboard_smbios() {
    local smbios_file="$1"

    printf '\x29\x0b\x00\x29\x01\x85\x01\x00\x00\x01\x00onboard-nic\x00\x00' \
        >"${smbios_file}"
}

main() {
    if [[ $# -lt 3 ]]; then
        usage
    fi
    local disk="$1"
    local ssh_port="$2"
    local out_dir="$3"
    shift 3

    mkdir -p "${out_dir}" "$(dirname "${LOCK_FILE}")"
    rm -f "${out_dir}/mon.sock"

    write_onboard_smbios "${out_dir}/onboard-nic.smbios"

    local kvm_gid
    kvm_gid="$(getent group kvm | cut -d: -f3)"

    local card_args=(
        -netdev "hubport,id=p1,hubid=1"
        -netdev "hubport,id=p2,hubid=1"
        -device "pcie-root-port,id=cx3port,chassis=1,slot=1"
        -device "mlx4-cx3pro,bus=cx3port,netdev=p1,netdev1=p2,id=cx3"
        -smbios "file=$(container_path "${out_dir}")/onboard-nic.smbios"
    )
    if [[ "${MLX4EMU_DEV:-1}" == "0" ]]; then
        card_args=()
    fi

    local peer_args=()
    if [[ "${PEER:-0}" == "1" ]]; then
        peer_args=(
            -netdev "hubport,id=p3,hubid=1"
            -device "virtio-net-pci,netdev=p3,mac=52:54:00:77:00:01"
        )
    fi

    local docker_args=(
        run --rm
        --name "mlx4emu-vm-${ssh_port}"
        --network host
        --device /dev/kvm
        --ulimit core=0
        --group-add "${kvm_gid}"
        --user "$(id -u):$(id -g)"
        --env "MLX4EMU_TRACE=${MLX4EMU_TRACE:-0}"
        --volume "${REPO_DIR}:/r"
        --volume "${REPO_DIR}:${REPO_DIR}"
        --workdir /r
        "${IMAGE}"
    )

    local qemu_args=(
        "${QEMU_DIR}/build/qemu-system-x86_64"
        -L "${QEMU_DIR}/pc-bios"
        -enable-kvm
        -machine q35
        -cpu host
        -smp 4
        -m "${MEM:-2048}"
        -drive "file=$(container_path "${disk}"),if=virtio"
        -netdev "user,id=n0,hostfwd=tcp:127.0.0.1:${ssh_port}-:22"
        -device "virtio-net-pci,netdev=n0"
        "${card_args[@]}"
        "${peer_args[@]}"
        "$@"
        -display none
        -serial "file:$(container_path "${out_dir}")/serial.log"
        -monitor "unix:$(container_path "${out_dir}")/mon.sock,server,nowait"
    )

    exec flock "${LOCK_FILE}" docker "${docker_args[@]}" "${qemu_args[@]}" \
        2>"${out_dir}/qemu.err"
}

main "$@"
