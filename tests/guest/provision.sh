#!/bin/bash
#
# provision.sh: configure the guest base image. make-image.sh runs it INSIDE the guest as root.
#
# Usage: provision.sh stage1|stage2
#   stage1  packages, the pinned kernel, GRUB, network configuration (before the reboot)
#   stage2  checks after the reboot into the pinned kernel, then cleanup for a reusable image
# Environment: KVER KPKGVER BOND_MODE MAC_MGMT MAC_NOCARD1 [SNAPSHOT]
set -euxo pipefail
export DEBIAN_FRONTEND=noninteractive

SNAPSHOT=${SNAPSHOT:-20261219T001800Z}

# show_cloud_network_config: log how the cloud image configures its network (for the report).
show_cloud_network_config() {
    echo "=== cloud image network configuration as shipped"
    ls -la /etc/netplan /etc/network /etc/systemd/network || true # some of them do not exist
    cat /etc/netplan/*.yaml || true                               # no netplan file is possible
    systemctl is-enabled systemd-networkd networking || true      # networking does not exist yet
    cat /proc/cmdline
}

# disable_background_updates: no apt timers and no unattended upgrades (the kernel must not change).
disable_background_updates() {
    systemctl disable --now apt-daily.timer apt-daily-upgrade.timer
    systemctl mask apt-daily.service apt-daily-upgrade.service
    apt-get -y purge unattended-upgrades
}

# kernel_available: exit 0 if apt can install linux-image-$KVER at version $KPKGVER.
kernel_available() {
    apt-cache madison "linux-image-$KVER" | grep -F "$KPKGVER" >/dev/null
}

# install_kernel: install and hold the pinned kernel, its headers and the metapackages.
install_kernel() {
    apt-get update
    if ! kernel_available; then
        # bookworm-security has a newer kernel now: use the snapshot that has $KPKGVER.
        echo "deb [check-valid-until=no] https://snapshot.debian.org/archive/debian-security/$SNAPSHOT/ bookworm-security main" \
            >/etc/apt/sources.list.d/kernel-snapshot.list
        apt-get update
    fi
    local packages=(
        "linux-image-$KVER=$KPKGVER"
        "linux-headers-$KVER=$KPKGVER"
        "linux-image-amd64=$KPKGVER"
        "linux-headers-amd64=$KPKGVER"
    )
    apt-get install -y --no-install-recommends "${packages[@]}"
    apt-mark hold linux-image-amd64 linux-headers-amd64 "linux-image-$KVER" "linux-headers-$KVER"
}

# install_tools: the build and test tools.
install_tools() {
    local packages=(
        gcc make dkms
        ifenslave ifupdown iproute2 ethtool
        rdma-core ibverbs-utils ibverbs-providers infiniband-diags
        pciutils tcpdump kmod rsync lsof python3 perl udev ca-certificates iputils-ping psmisc file
    )
    apt-get install -y --no-install-recommends "${packages[@]}"
}

# purge_cloud_kernel: remove the cloud kernel, so that $KVER is the only kernel.
purge_cloud_kernel() {
    local cloud_packages
    echo "linux-base linux-base/removing-running-kernel boolean false" | debconf-set-selections
    cloud_packages=$(dpkg-query -W -f '${Package}\n' 'linux-image-*cloud*' 2>/dev/null || true) # none is fine
    if [ -n "$cloud_packages" ]; then
        # shellcheck disable=SC2086 # one package name per word
        apt-get -y purge $cloud_packages
    fi
    apt-get -y autoremove --purge
}

# configure_grub: serial console, short timeout, predictable interface names.
configure_grub() {
    local grub_file
    sed -i 's/^GRUB_TIMEOUT=.*/GRUB_TIMEOUT=1/' /etc/default/grub
    for grub_file in /etc/default/grub /etc/default/grub.d/*.cfg; do
        if [ -f "$grub_file" ]; then
            sed -i -E 's/net\.ifnames=0 ?//g; s/biosdevname=0 ?//g' "$grub_file"
        fi
    done
    cat >/etc/default/grub.d/90-testvm.cfg <<'EOF'
GRUB_CMDLINE_LINUX_DEFAULT="console=tty0 console=ttyS0,115200n8 earlyprintk=ttyS0,115200"
GRUB_TERMINAL="console serial"
GRUB_SERIAL_COMMAND="serial --speed=115200"
GRUB_DISABLE_OS_PROBER=true
EOF
    update-grub
}

# configure_mgmt_network: mgmt0 (by MAC) with DHCP from systemd-networkd. It does not depend on
# networking.service, so SSH works also when bond0 fails (the missing-netdev failure mode).
configure_mgmt_network() {
    mkdir -p /etc/systemd/network /etc/systemd/system/systemd-networkd-wait-online.service.d
    cat >/etc/systemd/network/10-mgmt0.link <<EOF
[Match]
MACAddress=$MAC_MGMT
[Link]
Name=mgmt0
EOF
    cat >/etc/systemd/network/10-mgmt0.network <<EOF
[Match]
MACAddress=$MAC_MGMT
[Network]
DHCP=ipv4
IPv6AcceptRA=no
EOF
    # --no-card: the virtio-net NIC with this MAC replaces the second card port.
    cat >/etc/systemd/network/10-nocard-eno1d1.link <<EOF
[Match]
MACAddress=$MAC_NOCARD1
[Link]
Name=eno1d1
EOF
    # wait-online waits for mgmt0 only.
    cat >/etc/systemd/system/systemd-networkd-wait-online.service.d/mgmt0.conf <<'EOF'
[Service]
ExecStart=
ExecStart=/lib/systemd/systemd-networkd-wait-online --interface=mgmt0 --timeout=60
EOF
    systemctl enable systemd-networkd
}

# remove_cloud_network_config: no netplan or cloud-init network files, now or later.
remove_cloud_network_config() {
    rm -f /etc/netplan/*.yaml /etc/systemd/network/*cloud-init* /run/systemd/network/*netplan*
    mkdir -p /etc/cloud/cloud.cfg.d
    echo 'network: {config: disabled}' >/etc/cloud/cloud.cfg.d/99-disable-network-config.cfg
}

# configure_bond: ifupdown (networking.service) brings up bond0 over eno1 and eno1d1, as on the node.
configure_bond() {
    cat >/etc/network/interfaces <<'EOF'
# written by tests/guest/provision.sh
source /etc/network/interfaces.d/*

auto lo
iface lo inet loopback
EOF
    mkdir -p /etc/network/interfaces.d
    cat >/etc/network/interfaces.d/bond0 <<EOF
auto bond0
iface bond0 inet static
    address 192.168.77.10/24
    bond-slaves eno1 eno1d1
    bond-mode $BOND_MODE
    bond-miimon 100
    bond-primary eno1
EOF
    systemctl enable networking.service
}

# enable_persistent_journal: kernel log checks look across reboots.
enable_persistent_journal() {
    mkdir -p /var/log/journal
    systemd-tmpfiles --create --prefix /var/log/journal
}

# verify_kernel: the running and the only installed kernel is $KVER at $KPKGVER.
verify_kernel() {
    local installed
    test "$(uname -r)" = "$KVER"
    installed=$(dpkg-query -W -f '${Package} ${Status}\n' 'linux-image-*' \
        | awk '$4 == "installed" { print $1 }' \
        | sort \
        | paste -sd ' ')
    echo "installed kernel packages: $installed"
    test "$installed" = "linux-image-$KVER linux-image-amd64"
    test "$(find /boot -name 'vmlinuz-*' | paste -sd ' ')" = "/boot/vmlinuz-$KVER"
    test "$(dpkg-query -W -f '${Version}' "linux-image-$KVER")" = "$KPKGVER"
    test "$(dpkg-query -W -f '${Version}' "linux-headers-$KVER")" = "$KPKGVER"
    apt-mark showhold
    grep -q 'console=ttyS0' /proc/cmdline
}

# verify_network: mgmt0 is up by systemd-networkd.
verify_network() {
    ip -br link
    systemctl is-active systemd-networkd
    ip -br link show mgmt0 | grep -q UP
}

# clean_image: freeze cloud-init and remove caches, logs and free blocks.
clean_image() {
    touch /etc/cloud/cloud-init.disabled
    apt-get clean
    rm -rf /var/lib/apt/lists/* /tmp/* /var/tmp/*
    journalctl --rotate
    journalctl --vacuum-time=1s
    fstrim -av
}

main() {
    case $1 in
        stage1)
            cloud-init status --wait || true # the status is only informative here
            show_cloud_network_config
            disable_background_updates
            install_kernel
            install_tools
            purge_cloud_kernel
            configure_grub
            configure_mgmt_network
            remove_cloud_network_config
            configure_bond
            enable_persistent_journal
            echo stage1-done
            ;;
        stage2)
            verify_kernel
            verify_network
            clean_image
            echo stage2-done
            ;;
        *)
            echo "usage: $0 stage1|stage2" >&2
            exit 2
            ;;
    esac
}

main "$@"
