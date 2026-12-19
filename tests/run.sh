#!/bin/bash
#
# run.sh: run the mlx4 emulator test suite.
#
# It boots a temporary overlay of work/tests/base.qcow2, runs the cases in tests/cases/ and writes
# TAP to stdout. Log messages go to stderr. Artifacts go to work/tests/runs/<timestamp>-<driver>/.
#
# Usage: tests/run.sh [OPTIONS]
#   --driver intree|ofed   intree: the mlx4 driver of the kernel (baseline, default)
#                          ofed: MFT install.sh + mlnxofedinstall --force from the ISO (cached overlay)
#   --cases GLOB           run only the cases whose name matches GLOB, e.g. 'T0[35]*' (default: all)
#   --no-card              no mlx4-cx3pro device; two virtio-net NICs named eno1/eno1d1 replace it
#   --simulate-missing-netdevs
#                          with --no-card: no eno1/eno1d1 at all; T05 must fail (harness self-test)
#   --keep                 the VM stays on after the cases; run.sh waits (with the VM lock) until it stops
#   --keep-disk            keep the disk overlay of the run
#   --reinstall            install OFED again even if the cache is current
#   --install-args ARGS    mlnxofedinstall arguments (default "--force --without-srptools", as in README.md)
#   --iso PATH             other OFED ISO (default out/MLNX_OFED_LINUX-4.9-7.1.0.0-bookworm-x86_64.iso)
#   --mft PATH             other MFT archive (default out/mft-4.15.1-9-bookworm-x86_64-deb.tgz)
#   --qemu container|host  container: custom QEMU in the mlx4emu-qemu image (default if built)
#                          host: the QEMU of the host (it has no mlx4-cx3pro device)
#   --modprobe-conf FILE   install FILE as /etc/modprobe.d/mlx4_core.conf, update the initramfs and
#                          reboot before the cases (tests/lib/node-mlx4_core.conf = the node options)
set -uo pipefail
# The VM_* variables are inputs of lib/vm.sh:
# shellcheck disable=SC2034

# shellcheck source=lib/common.sh
source "$(dirname "$0")/lib/common.sh"
# shellcheck source=lib/vm.sh
source "$LIB_DIR/vm.sh"

DRIVER=intree
CASES='*'
NO_CARD=0
KEEP=0
KEEP_DISK=0
REINSTALL=0
INSTALL_ARGS='--force --without-srptools'
MODPROBE_CONF=''
MISSING_NETDEVS=0
ISO=$REPO_DIR/out/MLNX_OFED_LINUX-4.9-7.1.0.0-bookworm-x86_64.iso
MFT=$REPO_DIR/out/mft-4.15.1-9-bookworm-x86_64-deb.tgz
CASE_TIMEOUT=${CASE_TIMEOUT:-1800}
# Lines in the emulator stderr that mean "the model met something it does not implement".
EMU_FAIL_RE=${EMU_FAIL_RE:-'MLX4EMU-UNIMPL'}

TOP_N=0
TOP_FAIL=0

# usage: print the header comment of this script.
usage() {
    sed -n '2,/^set -uo/p' "$0" | sed '$d; s/^# \{0,1\}//'
}

# parse_args ARGUMENTS...
parse_args() {
    while [ $# -gt 0 ]; do
        case $1 in
            --driver)
                DRIVER=$2
                shift
                ;;
            --cases)
                CASES=$2
                shift
                ;;
            --no-card) NO_CARD=1 ;;
            --simulate-missing-netdevs) MISSING_NETDEVS=1 ;;
            --keep) KEEP=1 ;;
            --keep-disk) KEEP_DISK=1 ;;
            --reinstall) REINSTALL=1 ;;
            --install-args)
                INSTALL_ARGS=$2
                shift
                ;;
            --iso)
                ISO=$(realpath "$2")
                shift
                ;;
            --mft)
                MFT=$(realpath "$2")
                shift
                ;;
            --qemu)
                QEMU_MODE=$2
                shift
                ;;
            --modprobe-conf)
                MODPROBE_CONF=$(realpath "$2")
                shift
                ;;
            -h | --help)
                usage
                exit 0
                ;;
            *)
                die "unknown option $1 (see --help)"
                ;;
        esac
        shift
    done
    case $DRIVER in
        intree | ofed) ;;
        *) die "--driver must be intree or ofed" ;;
    esac
    if [ "$MISSING_NETDEVS" = 1 ] && [ "$NO_CARD" != 1 ]; then
        die "--simulate-missing-netdevs needs --no-card"
    fi
}

# top RESULT DESCRIPTION [DIRECTIVE]: one top-level TAP line ("ok" or "not ok").
top() {
    local result=$1
    local description=$2
    local directive=${3:-}
    TOP_N=$((TOP_N + 1))
    echo "$result $TOP_N - $description${directive:+ # $directive}"
    if [ "$result" != ok ]; then
        TOP_FAIL=$((TOP_FAIL + 1))
    fi
}

# top_fail DESCRIPTION [DIAGNOSTIC]: a "not ok" top-level line with diagnostic lines.
top_fail() {
    local description=$1
    local diagnostic=${2:-}
    top "not ok" "$description"
    if [ -n "$diagnostic" ]; then
        printf '%s\n' "$diagnostic" | head -40 | sed 's/^/#   /'
    fi
}

# top_kernel_log DESCRIPTION LOG_FILE [EXTRA_ALLOW_FILE]: "ok" if the kernel log is clean.
top_kernel_log() {
    local description=$1
    local bad_lines
    if ! bad_lines=$(dmesg_scan "$2" "${3:-}"); then
        top_fail "$description" "kernel log scanner failed: $bad_lines"
    elif [ -n "$bad_lines" ]; then
        top_fail "$description" "$bad_lines"
    else
        top ok "$description"
    fi
}

# finish: print the plan and the summary.
finish() {
    echo "1..$TOP_N"
    echo "# $((TOP_N - TOP_FAIL))/$TOP_N passed; artifacts: $RUN_DIR"
}

# ---------------------------------------------------------------- OFED install cache

# ofed_cache_key: hash of the ISO, the MFT archive, the base image time and the topology.
ofed_cache_key() {
    {
        sha256sum "$ISO" "$MFT" | awk '{ print $1 }'
        stat -c %Y "$WORK_DIR/base.qcow2"
        echo "$TOPO"
        echo "$INSTALL_ARGS"
    } | sha256sum | cut -c1-16
}

# install_ofed_in_guest: the install procedure in the running install VM.
install_ofed_in_guest() {
    local mft_name iso_name
    mft_name=$(basename "$MFT")
    iso_name=$(basename "$ISO")
    g 'sudo mkdir -p /var/tmp/ofed /var/log/mlx4test'
    g 'sudo chown lab /var/tmp/ofed'
    log "copying $mft_name and $iso_name into the guest"
    if ! guest_copy "$MFT" "$ISO" /var/tmp/ofed/; then
        return 1
    fi
    guest_run MFT_NAME="$mft_name" ISO_NAME="$iso_name" INSTALL_ARGS="$INSTALL_ARGS" MAC_PEER="$MAC_PEER" <<'EOF'
set -x
logs=/var/log/mlx4test
cd /var/tmp/ofed
tar xzf "$MFT_NAME"
mft_dir=$(tar tzf "$MFT_NAME" | head -1 | cut -d/ -f1)
cd "$mft_dir"
./install.sh >"$logs/mft-install.log" 2>&1
echo $? >"$logs/mft-install.rc"
mkdir -p /mnt/ofed
mount -o ro,loop "/var/tmp/ofed/$ISO_NAME" /mnt/ofed
cd /mnt/ofed
# The node state before the install, for the post-install checks of T01.
cat /sys/class/net/bond0/bonding/slaves >"$logs/pre-install-slaves.txt" 2>&1
install_start=$(date +%s)
echo "mlnxofedinstall $INSTALL_ARGS" >"$logs/ofed-install.cmd"
read -r -a install_args <<<"$INSTALL_ARGS"
./mlnxofedinstall "${install_args[@]}" >"$logs/ofed-install.log" 2>&1
echo $? >"$logs/ofed-install.rc"
# The node state right after the install, before the reboot (the network must still operate).
sleep 5
cat /sys/class/net/bond0/bonding/slaves >"$logs/post-install-slaves.txt" 2>&1
cat /sys/class/net/bond0/carrier >"$logs/post-install-carrier.txt" 2>&1
journalctl --since "@$install_start" --no-pager >"$logs/install-journal.txt" 2>&1
peer_device=$(ip -o link | awk -v mac="$MAC_PEER" 'tolower($0) ~ mac { sub(":", "", $2); print $2; exit }')
if [ -n "$peer_device" ]; then
    ip netns add peer
    ip link set "$peer_device" netns peer
    ip -n peer addr add 192.168.77.1/24 dev "$peer_device"
    ip -n peer link set "$peer_device" up
    ping -c 5 -W 2 192.168.77.1 >"$logs/post-install-ping.txt" 2>&1
    echo $? >"$logs/post-install-ping.rc"
    ip netns del peer
else
    echo "peer NIC $MAC_PEER not found" >"$logs/post-install-ping.txt"
    echo 2 >"$logs/post-install-ping.rc"
fi
# The node procedure rebuilds the initramfs after the driver install.
update-initramfs -u -k all >"$logs/update-initramfs.log" 2>&1
cp -r /tmp/MLNX_OFED_LINUX*.logs "$logs/"
cd /
umount /mnt/ofed
rm -rf /var/tmp/ofed
dkms status >"$logs/dkms-status.txt" 2>&1
fstrim -a
echo "mft=$(cat "$logs/mft-install.rc") ofed=$(cat "$logs/ofed-install.rc")"
EOF
}

# run_ofed_install CACHE_IMAGE: boot the cache image, install, power off. Exit 0 on success.
# The VM variables are local: the install VM does not change the state of the test VM.
run_ofed_install() {
    local cache_image=$1
    local RUN_DIR=$RUN_DIR/install
    local VM_DISK=$cache_image
    local VM_TOPO=$TOPO
    local VM_EXTRA=()
    local VM_SSH_PORT QMP_SOCK VM_CONTAINER VM_PID VM_ALIVE_CHECK
    local status=1
    if ! vm_start; then
        return 1
    fi
    if wait_ssh 600; then
        install_ofed_in_guest >"$RUN_DIR/install.out" 2>&1
        g 'sudo tar -C /var/log -czf - mlx4test' >"$RUN_DIR/mlx4test-logs.tgz" 2>/dev/null
        tail -3 "$RUN_DIR/install.out" >&2
        if grep -q 'mft=0 ofed=0' "$RUN_DIR/install.out"; then
            status=0
        fi
    fi
    vm_stop
    return "$status"
}

# prepare_ofed_cache: make work/tests/ofed-<topology>.qcow2 current. Sets OFED_DISK.
prepare_ofed_cache() {
    local cache_image=$WORK_DIR/ofed-$TOPO.qcow2
    local wanted_key current_key
    if [ ! -f "$ISO" ] || [ ! -f "$MFT" ]; then
        die "missing $ISO or $MFT"
    fi
    wanted_key=$(ofed_cache_key)
    current_key=$(cat "$cache_image.stamp" 2>/dev/null)
    OFED_DISK=$cache_image
    if [ "$REINSTALL" = 0 ] && [ -f "$cache_image" ] && [ "$current_key" = "$wanted_key" ]; then
        log "OFED cache $cache_image is current ($wanted_key)"
        return 0
    fi
    log "installing OFED into $cache_image (key $wanted_key, was '$current_key')"
    rm -f "$cache_image" "$cache_image.stamp"
    # The backing path is relative to the cache image: it works on the host and in the container.
    qemu-img create -q -f qcow2 -F qcow2 -b base.qcow2 "$cache_image"
    if run_ofed_install "$cache_image"; then
        echo "$wanted_key" >"$cache_image.stamp"
        log "OFED cache stamp written"
    else
        log "OFED install failed; the cache is not kept for later runs; T01 shows the details"
    fi
}

# ---------------------------------------------------------------- run VM

# collect_artifacts: copy kernel log, journal and state of the guest into $RUN_DIR.
collect_artifacts() {
    if ! vm_alive || ! g true 2>/dev/null; then
        return 0
    fi
    g 'sudo dmesg' >"$RUN_DIR/dmesg.txt" 2>&1
    g 'sudo journalctl -b -o short-monotonic --no-pager' >"$RUN_DIR/journal.txt" 2>&1
    g 'sudo journalctl -o short-monotonic --no-pager' >"$RUN_DIR/journal-all-boots.txt" 2>&1
    g 'sudo lspci -vvv' >"$RUN_DIR/lspci-vvv.txt" 2>&1
    guest_run >"$RUN_DIR/state.txt" 2>&1 <<'EOF'
ip -d addr
ip -s link
cat /proc/net/bonding/bond0
lsmod
lspci -nnk
systemctl --failed --no-pager
dkms status
ls /sys/class/infiniband
EOF
}

# cleanup: on exit, save artifacts, stop the VM and remove the disk overlay.
cleanup() {
    collect_artifacts
    vm_stop
    if [ "$KEEP_DISK" = 0 ]; then
        rm -f "$VM_DISK"
    fi
    rm -f "$QMP_SOCK"
}

# install_modprobe_conf: --modprobe-conf: install the file, update the initramfs, reboot.
install_modprobe_conf() {
    if ! guest_copy "$MODPROBE_CONF" /tmp/mlx4_core.conf; then
        return 1
    fi
    if ! guest_run >/dev/null 2>&1 <<'EOF'; then
set -e
install -m 644 /tmp/mlx4_core.conf /etc/modprobe.d/mlx4_core.conf
update-initramfs -u -k all
EOF
        return 1
    fi
    guest_reboot 600
}

# boot_checks: top-level checks of the fresh boot.
boot_checks() {
    local kernel
    top ok "boot: SSH reachable over mgmt0"
    install_guest_lib
    if [ -n "$MODPROBE_CONF" ]; then
        if install_modprobe_conf; then
            top ok "boot: installed $(basename "$MODPROBE_CONF") as mlx4_core.conf and rebooted"
        else
            top_fail "boot: installed $(basename "$MODPROBE_CONF") as mlx4_core.conf and rebooted"
        fi
    fi
    kernel=$(g uname -r)
    if [ "$kernel" = "$KVER" ]; then
        top ok "boot: kernel is $KVER"
    else
        top_fail "boot: kernel is $KVER" "running kernel: $kernel"
    fi
    g 'sudo dmesg' >"$RUN_DIR/dmesg-boot.txt" 2>&1
    top_kernel_log "boot: kernel log clean" "$RUN_DIR/dmesg-boot.txt"
}

# case_selected NAME: exit 0 if the case matches --cases.
case_selected() {
    # shellcheck disable=SC2053 # $CASES is a glob on purpose
    [[ $1 == $CASES ]]
}

# run_case PATH: run one case, print its TAP as a subtest, then check its kernel log.
run_case() {
    local case_path=$1
    local name status start_epoch
    name=$(basename "$case_path")
    log "=== $name"
    if ! start_epoch=$(guest_epoch 2>/dev/null); then
        start_epoch=$(date +%s)
    fi
    CASE_DIR=$RUN_DIR/$name
    mkdir -p "$CASE_DIR"
    export CASE_DIR
    timeout --foreground -k 30 "$CASE_TIMEOUT" "$case_path" >"$CASE_DIR/tap.txt" 2>"$CASE_DIR/stderr.txt"
    status=$?
    echo "# Subtest: $name"
    sed 's/^/    /' "$CASE_DIR/tap.txt"
    if grep -q '^1\.\.0 # SKIP' "$CASE_DIR/tap.txt"; then
        top ok "$name" "SKIP $(sed -n 's/^1\.\.0 # SKIP //p' "$CASE_DIR/tap.txt")"
        return 0
    fi
    if [ "$status" = 124 ]; then
        echo "    # TIMEOUT after ${CASE_TIMEOUT}s"
    fi
    if [ "$status" = 0 ]; then
        top ok "$name"
    else
        top_fail "$name"
    fi
    if ! g true 2>/dev/null && ! wait_ssh 300; then
        top_fail "$name: guest reachable after the case"
        return 0
    fi
    dmesg_since "$start_epoch" "$CASE_DIR/kernel.log"
    top_kernel_log "$name: kernel log clean" "$CASE_DIR/kernel.log" "$CASE_DIR/dmesg-allow.txt"
}

# check_emulator_log: the emulator must not meet anything that it does not model.
check_emulator_log() {
    local matches
    matches=$(grep -iE "$EMU_FAIL_RE" "$RUN_DIR/qemu.stderr" 2>/dev/null | sort | uniq -c | sort -rn)
    if [ -z "$matches" ]; then
        top ok "emulator: no unimplemented commands or registers"
    else
        top_fail "emulator: no unimplemented commands or registers" "$matches"
    fi
}

# keep_vm: --keep: show how to reach the VM and wait until it stops.
keep_vm() {
    collect_artifacts
    log "--keep: the VM stays on. ssh -i $VM_KEY -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -p $VM_SSH_PORT lab@127.0.0.1"
    log "QMP: python3 $LIB_DIR/qmp.py $QMP_SOCK <command>. Stop the guest (or press Ctrl-C here) to finish."
    while vm_alive; do
        sleep 5
    done
}

main() {
    parse_args "$@"
    if [ ! -f "$WORK_DIR/base.qcow2" ]; then
        die "no $WORK_DIR/base.qcow2: run tests/guest/make-image.sh first"
    fi
    QEMU_MODE=${QEMU_MODE:-$(qemu_mode_default)}
    TOPO=card
    if [ "$NO_CARD" = 1 ]; then
        TOPO=nocard
    fi
    export DRIVER NO_CARD TOPO

    vm_lock
    local suffix=""
    if [ "$NO_CARD" = 1 ]; then
        suffix=-nocard
    fi
    RUN_DIR=$WORK_DIR/runs/$(date +%Y%m%d-%H%M%S)-$DRIVER$suffix
    mkdir -p "$RUN_DIR"
    exec 2> >(tee -a "$RUN_DIR/run.log" >&2)
    log "run directory $RUN_DIR (qemu: $QEMU_MODE, topology: $TOPO)"
    echo "TAP version 13"
    echo "# driver=$DRIVER topology=$TOPO qemu=$QEMU_MODE run=$RUN_DIR"

    local backing=base.qcow2
    if [ "$DRIVER" = ofed ]; then
        prepare_ofed_cache
        backing=$(basename "$OFED_DISK")
    fi
    VM_DISK=$RUN_DIR/disk.qcow2
    qemu-img create -q -f qcow2 -F qcow2 -b "../../$backing" "$VM_DISK"
    VM_TOPO=$TOPO
    if [ "$MISSING_NETDEVS" = 1 ]; then
        VM_TOPO=nocard-broken
    fi
    VM_EXTRA=()
    trap cleanup EXIT
    trap 'exit 130' INT TERM

    if ! vm_start; then
        top "not ok" "boot: QEMU started"
        finish
        exit 1
    fi
    log "serial: $RUN_DIR/serial.log  emulator stderr: $RUN_DIR/qemu.stderr"
    log "ssh: ssh -i $VM_KEY -p $VM_SSH_PORT lab@127.0.0.1"
    if ! wait_ssh 600; then
        top_fail "boot: SSH reachable over mgmt0" "$(tail -5 "$RUN_DIR/qemu.stderr" "$RUN_DIR/serial.log" 2>&1)"
        finish
        exit 1
    fi
    boot_checks

    local case_path
    for case_path in "$TESTS_DIR"/cases/T[0-9][0-9]*; do
        if [ ! -x "$case_path" ] || ! case_selected "$(basename "$case_path")"; then
            continue
        fi
        if ! vm_alive; then
            top "not ok" "$(basename "$case_path"): VM still running"
            break
        fi
        run_case "$case_path"
    done

    if [ "$NO_CARD" = 0 ]; then
        check_emulator_log
    fi
    finish
    if [ "$KEEP" = 1 ]; then
        keep_vm
    fi
    [ "$TOP_FAIL" = 0 ]
}

main "$@"
