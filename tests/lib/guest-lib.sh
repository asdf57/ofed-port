# shellcheck shell=bash
#
# guest-lib.sh: functions for the check scripts that run INSIDE the guest.
#
# run.sh installs this file as /usr/local/lib/mlx4test/guest-lib.sh. guest_run (lib/common.sh)
# sources it before each guest script and exports MAC_PEER, BOND_IP, PEER_IP, KVER, DRIVER, NO_CARD.

BONDING_FILE=/proc/net/bonding/bond0
BOND_CONFIG=/etc/network/interfaces.d/bond0

# ---------------------------------------------------------------- assertions

# fail MESSAGE: print MESSAGE and end the check script with status 1.
fail() {
    echo "FAIL: $*"
    exit 1
}

# expect_eq ACTUAL EXPECTED WHAT
expect_eq() {
    if [ "$1" != "$2" ]; then
        fail "$3: got '$1', expected '$2'"
    fi
}

# expect_ge ACTUAL MINIMUM WHAT
expect_ge() {
    if [ "$1" -lt "$2" ]; then
        fail "$3: got $1, expected at least $2"
    fi
}

# expect_le ACTUAL MAXIMUM WHAT
expect_le() {
    if [ "$1" -gt "$2" ]; then
        fail "$3: got $1, expected at most $2"
    fi
}

# expect_exists PATH
expect_exists() {
    if [ ! -e "$1" ]; then
        fail "$1 does not exist"
    fi
}

# expect_missing PATH
expect_missing() {
    if [ -e "$1" ]; then
        fail "$1 exists"
    fi
}

# expect_grep EXTENDED_REGEX FILE: FILE must have a matching line.
expect_grep() {
    if ! grep -qE -- "$1" "$2"; then
        fail "no line matches '$1' in $2"
    fi
}

# expect_no_grep EXTENDED_REGEX FILE: FILE must have no matching line (matches are printed).
expect_no_grep() {
    if grep -E -- "$1" "$2"; then
        fail "lines match '$1' in $2"
    fi
}

# expect_command COMMAND...: the command must exit 0 (its output is shown).
expect_command() {
    if ! "$@"; then
        fail "command failed: $*"
    fi
}

# ---------------------------------------------------------------- interfaces and bonding

# netdev_driver IFACE: the netdev driver of IFACE ("driver:" of ethtool -i). The PCI driver in
# /sys/class/net/IFACE/device/driver is mlx4_core for mlx4_en ports, also on real hardware.
netdev_driver() {
    ethtool -i "$1" | sed -n 's/^driver: //p'
}

# sysfs_net IFACE ATTRIBUTE: value of /sys/class/net/IFACE/ATTRIBUTE (empty if missing).
sysfs_net() {
    cat "/sys/class/net/$1/$2" 2>/dev/null
}

# tx_packets IFACE
tx_packets() {
    sysfs_net "$1" statistics/tx_packets
}

# configured_bond_mode: bond-mode from the ifupdown configuration.
configured_bond_mode() {
    awk '/bond-mode/ { print $2 }' "$BOND_CONFIG"
}

# slave_mii SLAVE: "up" or "down" from /proc/net/bonding/bond0.
slave_mii() {
    awk -v slave="$1" '
        /^Slave Interface:/ { current = $3 }
        current == slave && /^MII Status:/ { print $3; exit }
    ' "$BONDING_FILE"
}

# bond_mii: MII status of bond0 itself.
bond_mii() {
    awk '/^MII Status:/ { print $3; exit }' "$BONDING_FILE"
}

# active_slave: the currently active slave of bond0.
active_slave() {
    sed -n 's/^Currently Active Slave: //p' "$BONDING_FILE"
}

# bond_slaves: the slaves of bond0, sorted, on one line.
bond_slaves() {
    sed -n 's/^Slave Interface: //p' "$BONDING_FILE" | sort | paste -sd ' '
}

# link_failure_count SLAVE
link_failure_count() {
    awk -v slave="$1" '
        /^Slave Interface:/ { current = $3 }
        current == slave && /Link Failure Count/ { print $4; exit }
    ' "$BONDING_FILE"
}

# both_slaves_up: exit 0 if eno1 and eno1d1 both have MII up.
both_slaves_up() {
    [ "$(slave_mii eno1)" = up ] && [ "$(slave_mii eno1d1)" = up ]
}

# wait_until SECONDS COMMAND...: run COMMAND every second until it exits 0.
wait_until() {
    local timeout=$1
    shift
    local deadline=$((SECONDS + timeout))
    while ((SECONDS < deadline)); do
        if "$@"; then
            return 0
        fi
        sleep 1
    done
    "$@"
}

# ---------------------------------------------------------------- peer namespace

# device_by_mac MAC [NETNS]: interface name with this MAC (in the root namespace or in NETNS).
device_by_mac() {
    local mac=$1
    local netns_args=()
    if [ -n "${2:-}" ]; then
        netns_args=(-n "$2")
    fi
    ip "${netns_args[@]}" -o link \
        | grep -i "link/ether $mac" \
        | awk -F': ' '{ print $2 }' \
        | cut -d@ -f1 \
        | head -1
}

# setup_peer_namespace: put the peer virtio NIC into netns "peer" as $PEER_IP/24 (idempotent).
setup_peer_namespace() {
    local device
    if ! ip netns list | grep -qw peer; then
        ip netns add peer
    fi
    if [ -z "$(device_by_mac "$MAC_PEER" peer)" ]; then
        device=$(device_by_mac "$MAC_PEER")
        if [ -z "$device" ]; then
            ip -o link
            fail "peer NIC $MAC_PEER not found"
        fi
        ip link set "$device" netns peer
    fi
    device=$(device_by_mac "$MAC_PEER" peer)
    ip -n peer link set lo up
    ip -n peer link set "$device" up
    if ! ip -n peer -o addr show dev "$device" | grep -q " $PEER_IP/24 "; then
        ip -n peer addr add "$PEER_IP/24" dev "$device"
    fi
}

# peer_device: name of the peer NIC inside netns "peer".
peer_device() {
    device_by_mac "$MAC_PEER" peer
}

# ---------------------------------------------------------------- driver stack

# The mlx4 modules, in removal order.
MLX4_MODULES=(mlx4_ib mlx4_en mlx4_core)
# The IB core stack (in-tree and OFED), in removal order; removed after MLX4_MODULES.
# rpcrdma (NFS over RDMA, loaded at boot by rdma-core) holds rdma_cm.
IB_STACK_MODULES=(rpcrdma svcrdma xprtrdma ib_ipoib ib_iser ib_isert ib_srp ib_ucm rdma_ucm ib_umad ib_uverbs rdma_cm ib_cm iw_cm ib_core mlx_compat)

# module_loaded MODULE
module_loaded() {
    grep -q "^$1 " /proc/modules
}

# unload_mlx4_stack: ifdown bond0, then remove the mlx4 modules.
unload_mlx4_stack() {
    # bond0 can already be down; that is fine here.
    ifdown bond0 >/dev/null 2>&1 || true
    remove_mlx4_modules
}

# remove_modules MODULE...: remove each loaded module in this order.
remove_modules() {
    local module
    for module in "$@"; do
        if module_loaded "$module"; then
            if ! modprobe -r "$module"; then
                lsmod | head -30
                fail "modprobe -r $module failed"
            fi
        fi
    done
}

# remove_mlx4_modules: remove mlx4_ib, mlx4_en and mlx4_core (bond0 is not changed).
remove_mlx4_modules() {
    remove_modules "${MLX4_MODULES[@]}"
    if module_loaded mlx4_core; then
        fail "mlx4_core is still loaded"
    fi
}

# remove_ib_stack: remove the IB core modules (after remove_mlx4_modules).
remove_ib_stack() {
    remove_modules "${IB_STACK_MODULES[@]}"
}

# ib_device_of IFACE: name of the RDMA device on the PCI function of IFACE (empty if none).
# rdma-core may rename mlx4_0 (for example to roceo1 for an onboard device).
ib_device_of() {
    ls "/sys/class/net/$1/device/infiniband" 2>/dev/null | head -1
}

# netdevs_present: eno1 and eno1d1 both exist.
netdevs_present() {
    [ -e /sys/class/net/eno1 ] && [ -e /sys/class/net/eno1d1 ]
}

# reload_mlx4_stack: unload the stack, modprobe mlx4_core, wait for eno1 and eno1d1.
reload_mlx4_stack() {
    unload_mlx4_stack
    expect_command modprobe mlx4_core
    wait_until 60 netdevs_present
    udevadm settle
    if ! netdevs_present; then
        ip -br link
        fail "eno1/eno1d1 missing after reload"
    fi
}

# write_modprobe_conf TEXT: write /etc/modprobe.d/mlx4_core.conf.
write_modprobe_conf() {
    printf '%s\n' "$1" >/etc/modprobe.d/mlx4_core.conf
    cat /etc/modprobe.d/mlx4_core.conf
}
