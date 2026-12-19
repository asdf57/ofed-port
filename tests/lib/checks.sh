# shellcheck shell=bash
#
# checks.sh: composite checks that several cases use. Requires lib/common.sh.

# expected_slave_driver: kernel driver of eno1/eno1d1 (virtio_net replaces the card in --no-card mode).
expected_slave_driver() {
    if [ "${NO_CARD:-0}" = 1 ]; then
        echo virtio_net
    else
        echo mlx4_en
    fi
}

# node_conf: the node's mlx4_core.conf, adapted to $DRIVER.
# The in-tree 6.1 mlx4_core does not load with log_num_mgm_entry_size=-10: it accepts only -7..0 or
# 7..12 (modprobe gives EINVAL). -10 is the OFED 4.9 default. For --driver intree the option is removed,
# so that the other options can still be tested. T11 reports the in-tree rejection separately.
node_conf() {
    if [ "$DRIVER" = intree ]; then
        sed 's/ log_num_mgm_entry_size=-10//' "$LIB_DIR/node-mlx4_core.conf"
    else
        cat "$LIB_DIR/node-mlx4_core.conf"
    fi
}

# wait_for_slaves_up SECONDS: wait until both bond0 slaves report MII up (after a link or ring change).
wait_for_slaves_up() {
    wait_guest "$1" <<'EOF'
both_slaves_up
EOF
}

# check_node_network LABEL: the T05 checks. bond0 came up from ifupdown, has both slaves, and
# traffic to the peer goes through the active slave.
check_node_network() {
    local prefix=${1:+$1: }
    if ! ensure_peer >/dev/null 2>&1; then
        tap_diag "ensure_peer failed"
    fi

    gcheck "${prefix}networking.service is active" <<'EOF'
if ! systemctl is-active networking.service; then
    systemctl status --no-pager networking.service
    journalctl -b -u networking.service --no-pager | tail -30
    exit 1
fi
EOF

    gcheck "${prefix}networking.service logged no failure this boot" <<'EOF'
journalctl -b -u networking.service -o cat --no-pager >/tmp/networking.log
expect_no_grep '([Ff]ail|[Ee]rror|[Cc]annot|[Nn]o such)' /tmp/networking.log
EOF

    gcheck "${prefix}eno1 and eno1d1 exist with driver $(expected_slave_driver)" \
        EXPECTED_DRIVER="$(expected_slave_driver)" <<'EOF'
for iface in eno1 eno1d1; do
    if [ ! -e "/sys/class/net/$iface" ]; then
        ip -br link
        fail "$iface missing"
    fi
    expect_eq "$(netdev_driver "$iface")" "$EXPECTED_DRIVER" "driver of $iface"
done
EOF

    gcheck "${prefix}bond0 slaves are exactly eno1 and eno1d1, both MII up, mode as configured" <<'EOF'
if [ ! -r "$BONDING_FILE" ]; then
    ip -br link
    fail "no bond0"
fi
cat "$BONDING_FILE"
mode=$(configured_bond_mode)
if [ "$mode" = active-backup ]; then
    expect_grep 'Bonding Mode: fault-tolerance \(active-backup\)' "$BONDING_FILE"
    expect_eq "$(active_slave)" eno1 "active slave"
fi
expect_eq "$(bond_slaves)" "eno1 eno1d1" "slaves"
expect_eq "$(bond_mii)" up "bond0 MII status"
expect_eq "$(slave_mii eno1)" up "eno1 MII status"
expect_eq "$(slave_mii eno1d1)" up "eno1d1 MII status"
bond_ifindex=$(sysfs_net bond0 ifindex)
expect_eq "$(sysfs_net eno1 master/ifindex)" "$bond_ifindex" "master of eno1"
expect_eq "$(sysfs_net eno1d1 master/ifindex)" "$bond_ifindex" "master of eno1d1"
EOF

    gcheck "${prefix}bond0 is UP with carrier and $BOND_IP/24; the slaves have carrier" <<'EOF'
ip -d addr show bond0
expect_eq "$(sysfs_net bond0 carrier)" 1 "bond0 carrier"
expect_eq "$(sysfs_net bond0 operstate)" up "bond0 operstate"
ip -4 -o addr show dev bond0 >/tmp/bond0-addr
expect_grep " $BOND_IP/24 " /tmp/bond0-addr
expect_eq "$(sysfs_net eno1 carrier)" 1 "eno1 carrier"
expect_eq "$(sysfs_net eno1d1 carrier)" 1 "eno1d1 carrier"
EOF

    gcheck "${prefix}the route to $PEER_IP goes through bond0" <<'EOF'
ip route get "$PEER_IP" | tee /tmp/route
expect_grep ' dev bond0 ' /tmp/route
EOF

    gcheck "${prefix}ping -c 5 $PEER_IP succeeds and goes through the active slave" <<'EOF'
slave=$(active_slave)
if [ -z "$slave" ] || [ "$slave" = None ]; then
    slave=eno1
fi
before=$(tx_packets "$slave")
expect_command ping -c 5 -W 2 "$PEER_IP"
after=$(tx_packets "$slave")
echo "tx_packets of $slave: $before -> $after"
expect_ge "$((after - before))" 5 "packets sent on $slave"
EOF
}
