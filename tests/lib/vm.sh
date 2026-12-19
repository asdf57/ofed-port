# shellcheck shell=bash
#
# vm.sh: QEMU launcher shared by guest/make-image.sh and run.sh. Requires lib/common.sh.
#
# Inputs (variables set by the caller):
#   RUN_DIR        directory for serial.log, qmp.sock, qemu.stderr and qemu.sh
#                  (must be below $REPO_DIR in container mode)
#   VM_DISK        qcow2 image to boot (below $REPO_DIR in container mode)
#   VM_TOPO        mgmt          only the management NIC (image build)
#                  card          mgmt + hub {p0, p1, peer0} + -device mlx4-cx3pro (the card under test)
#                                behind its own PCIe root port, at function 0 of bus 1
#                  nocard        mgmt + hub {p0, p1, peer0} + two virtio-net NICs named eno1/eno1d1
#                  nocard-broken mgmt + hub {peer0} only: no eno1/eno1d1 (the missing-netdev symptom)
#   VM_EXTRA       array of more QEMU arguments (for example a seed ISO drive)
#   QEMU_MODE      container (default when the custom QEMU is built) or host
#   VM_MEM         guest RAM in MiB (default 2048)
#   MLX4EMU_PROPS  more ",property=value" text for the mlx4-cx3pro -device option

# VM_ALIVE_CHECK is read by wait_ssh in lib/common.sh:
# shellcheck disable=SC2034

CUSTOM_QEMU=${CUSTOM_QEMU:-$REPO_DIR/work/qemu/qemu-11.1.3/build/qemu-system-x86_64}
CUSTOM_BIOS=${CUSTOM_BIOS:-$REPO_DIR/work/qemu/qemu-11.1.3/pc-bios}
QEMU_IMAGE=${QEMU_IMAGE:-mlx4emu-qemu}
VM_MEM=${VM_MEM:-2048}

# vm_lock: take work/tests/vm.lock on fd 9, so only one VM runs on the host at a time.
vm_lock() {
    mkdir -p "$(dirname "$VM_LOCK")"
    exec 9>>"$VM_LOCK"
    if flock -n 9; then
        return 0
    fi
    log "waiting for $VM_LOCK (another VM is running)"
    if ! flock -w "${VM_LOCK_WAIT:-7200}" 9; then
        die "could not get $VM_LOCK"
    fi
}

# qemu_mode_default: "container" if the custom QEMU and its image exist, else "host".
qemu_mode_default() {
    if [ -x "$CUSTOM_QEMU" ] && docker image inspect "$QEMU_IMAGE" >/dev/null 2>&1; then
        echo container
    else
        echo host
    fi
}

# to_vm_path PATH: the path as QEMU sees it (the repo is mounted at /r in the container).
to_vm_path() {
    local path=$1
    if [ "$QEMU_MODE" != container ]; then
        echo "$path"
        return 0
    fi
    case $path in
        "$REPO_DIR"/*)
            echo "/r${path#"$REPO_DIR"}"
            ;;
        *)
            die "$path is outside $REPO_DIR (not visible in the container)"
            ;;
    esac
}

# pick_port: a free TCP port on the host for the SSH forward.
pick_port() {
    local port attempt
    for attempt in $(seq 50); do
        port=$((20000 + RANDOM % 20000))
        if [ -z "$(ss -Htln "sport = :$port")" ]; then
            echo "$port"
            return 0
        fi
    done
    die "no free port after $attempt attempts"
}

# write_onboard_smbios FILE: an SMBIOS type 41 (onboard device) record for the card: Ethernet,
# instance 1, segment 0, bus 1, device/function 00.0. The firmware gives the first root port the
# secondary bus 1, so udev names the ports eno1 and eno1d1 (acpi-index does not work behind a root
# port). Same record as write_onboard_smbios in tests/mlx4emu/run-vm.sh; that script runs its main
# when sourced, so the function is repeated here.
write_onboard_smbios() {
    printf '\x29\x0b\x00\x29\x01\x85\x01\x00\x00\x01\x00onboard-nic\x00\x00' >"$1"
}

# topology_args TOPOLOGY: print the QEMU network arguments of a topology, one per line.
topology_args() {
    local topology=$1
    local hub_peer=(
        -netdev "hubport,id=peer0,hubid=1"
        -device "virtio-net-pci,netdev=peer0,mac=$MAC_PEER"
    )
    local hub_ports=(
        -netdev "hubport,id=p0,hubid=1"
        -netdev "hubport,id=p1,hubid=1"
    )
    case $topology in
        mgmt) ;;
        nocard-broken)
            printf '%s\n' "${hub_peer[@]}"
            ;;
        card)
            # mlx4_core maps VFs to ports by slot * 8 + function: SR-IOV needs the PF at
            # function 0 of its own bus, as on real hardware.
            write_onboard_smbios "$RUN_DIR/onboard-nic.smbios"
            printf '%s\n' "${hub_ports[@]}" "${hub_peer[@]}"
            printf '%s\n' -device "pcie-root-port,id=cx3port,chassis=1,slot=1"
            printf '%s\n' -device "mlx4-cx3pro,bus=cx3port,netdev=p0,netdev1=p1${MLX4EMU_PROPS:-}"
            printf '%s\n' -smbios "file=$(to_vm_path "$RUN_DIR/onboard-nic.smbios")"
            ;;
        nocard)
            # acpi-index=1 gives eno1 through the same udev path as the card. The second port
            # gets the name eno1d1 from /etc/systemd/network/10-nocard-eno1d1.link (MAC match).
            printf '%s\n' "${hub_ports[@]}" "${hub_peer[@]}"
            printf '%s\n' -device "virtio-net-pci,netdev=p0,mac=$MAC_NOCARD0,acpi-index=1"
            printf '%s\n' -device "virtio-net-pci,netdev=p1,mac=$MAC_NOCARD1"
            ;;
        *)
            die "unknown VM_TOPO $topology"
            ;;
    esac
}

# write_qemu_script: write $RUN_DIR/qemu.sh, the complete QEMU command line.
write_qemu_script() {
    local vm_run_dir qemu_binary
    local bios_args=()
    vm_run_dir=$(to_vm_path "$RUN_DIR")
    if [ "$QEMU_MODE" = container ]; then
        qemu_binary=$(to_vm_path "$CUSTOM_QEMU")
        bios_args=(-L "$(to_vm_path "$CUSTOM_BIOS")")
    else
        qemu_binary=${HOST_QEMU:-qemu-system-x86_64}
    fi
    local topology_list=()
    mapfile -t topology_list < <(topology_args "$VM_TOPO")
    local qemu_args=(
        "$qemu_binary"
        "${bios_args[@]}"
        -name testvm
        -machine q35
        -accel kvm
        -cpu host
        -smp 2
        -m "$VM_MEM"
        -display none
        -vga none
        -no-user-config
        -serial "file:$vm_run_dir/serial.log"
        -qmp "unix:$vm_run_dir/qmp.sock,server=on,wait=off"
        -drive "file=$(to_vm_path "$VM_DISK"),if=virtio,format=qcow2,discard=unmap"
        -netdev "user,id=mgmt,hostfwd=tcp:127.0.0.1:$VM_SSH_PORT-:22"
        -device "virtio-net-pci,netdev=mgmt,mac=$MAC_MGMT"
        "${topology_list[@]}"
        "${VM_EXTRA[@]}"
    )
    {
        echo '#!/bin/sh'
        printf 'exec'
        printf ' %q' "${qemu_args[@]}"
        printf ' 2>>%q\n' "$vm_run_dir/qemu.stderr"
    } >"$RUN_DIR/qemu.sh"
}

# start_container: run qemu.sh in the mlx4emu-qemu container.
start_container() {
    local docker_args=(
        run
        --detach
        --rm
        --name "$VM_CONTAINER"
        --network host
        --device /dev/kvm
        --user "$(id -u):$(id -g)"
        --group-add "$(stat -c %g /dev/kvm)"
        --volume "$REPO_DIR:/r"
        --workdir /r
        "$QEMU_IMAGE"
        sh "$(to_vm_path "$RUN_DIR/qemu.sh")"
    )
    # fd 9 (the VM lock) must not leak into the container.
    docker "${docker_args[@]}" >/dev/null 9>&-
}

# vm_start: start the VM. Sets VM_SSH_PORT, QMP_SOCK and VM_CONTAINER or VM_PID.
vm_start() {
    : "${RUN_DIR:?}" "${VM_DISK:?}" "${VM_TOPO:=card}"
    QEMU_MODE=${QEMU_MODE:-$(qemu_mode_default)}
    mkdir -p "$RUN_DIR"
    VM_SSH_PORT=$(pick_port)
    QMP_SOCK=$RUN_DIR/qmp.sock
    rm -f "$QMP_SOCK"
    write_qemu_script
    log "starting VM ($QEMU_MODE, topology $VM_TOPO, ssh port $VM_SSH_PORT, disk $VM_DISK)"
    if [ "$QEMU_MODE" = container ]; then
        VM_CONTAINER=testvm-$(date +%s)-$$
        echo "$VM_CONTAINER" >"$RUN_DIR/container"
        if ! start_container; then
            die "docker run failed"
        fi
    else
        sh "$RUN_DIR/qemu.sh" 9>&- &
        VM_PID=$!
        echo "$VM_PID" >"$RUN_DIR/qemu.pid"
    fi
    VM_ALIVE_CHECK=vm_alive
    export VM_SSH_PORT QMP_SOCK RUN_DIR
    wait_for_qmp_socket
    if ! vm_alive; then
        sed 's/^/qemu: /' "$RUN_DIR/qemu.stderr" >&2
        return 1
    fi
}

# wait_for_qmp_socket: the socket appears fast, unless QEMU rejected its command line.
wait_for_qmp_socket() {
    local attempt
    for attempt in $(seq 50); do
        if [ -S "$QMP_SOCK" ] || ! vm_alive; then
            return 0
        fi
        sleep 0.2
    done
    log "no QMP socket after $attempt attempts"
}

# vm_alive: exit 0 while QEMU runs.
vm_alive() {
    if [ -n "${VM_CONTAINER:-}" ]; then
        [ "$(docker inspect -f '{{.State.Running}}' "$VM_CONTAINER" 2>/dev/null)" = true ]
    else
        [ -n "${VM_PID:-}" ] && kill -0 "$VM_PID" 2>/dev/null
    fi
}

# vm_wait_exit [TIMEOUT_SECONDS]: wait until QEMU ends.
vm_wait_exit() {
    local deadline=$((SECONDS + ${1:-180}))
    while ((SECONDS < deadline)); do
        if ! vm_alive; then
            return 0
        fi
        sleep 2
    done
    return 1
}

# vm_kill: end QEMU without a guest shutdown.
vm_kill() {
    if [ -n "${VM_CONTAINER:-}" ]; then
        docker kill "$VM_CONTAINER" >/dev/null 2>&1
    fi
    if [ -n "${VM_PID:-}" ]; then
        kill "$VM_PID" 2>/dev/null
    fi
}

# vm_stop: clean guest shutdown; QMP quit and kill if the guest does not stop.
vm_stop() {
    if ! vm_alive; then
        return 0
    fi
    if [ -n "${VM_SSH_PORT:-}" ] && g true 2>/dev/null; then
        # The SSH session dies with the shutdown, so its exit status means nothing.
        g 'sudo systemctl poweroff' >/dev/null 2>&1 || true
    else
        qmp system_powerdown >/dev/null 2>&1
    fi
    if vm_wait_exit 180; then
        return 0
    fi
    log "VM did not power off; quitting QEMU"
    qmp quit >/dev/null 2>&1
    if ! vm_wait_exit 20; then
        vm_kill
    fi
    if [ -n "${VM_PID:-}" ]; then
        wait "$VM_PID" 2>/dev/null
    fi
    return 0
}
