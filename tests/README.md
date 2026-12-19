# mlx4 emulator test suite

This suite tests the mlx4 driver on the Debian 12 kernel 6.1.0-59-amd64 (package 6.1.195-1).
It uses an emulated ConnectX-3 Pro card. The card is a QEMU device model (`mlx4-cx3pro`, in tests/mlx4emu/).
The suite tests two drivers:
- the in-tree mlx4 driver of the kernel (the baseline),
- the OFED 4.9 driver. The suite installs it from our ISO with DKMS.

The design is in [DESIGN.md](DESIGN.md).

## Files
| Path | Content |
|---|---|
| guest/make-image.sh | Builds the guest base image work/tests/base.qcow2. Do this one time. |
| guest/provision.sh | Runs in the guest during the image build. |
| run.sh | Starts a VM from a temporary overlay, runs the cases, and writes TAP. |
| lib/common.sh | SSH and SCP to the guest, wait for SSH, reboot, QMP, TAP helpers, kernel log scanner, peer namespace. |
| lib/vm.sh | QEMU launcher (container or host), VM lock, network topology. |
| lib/checks.sh | The T05 network checks. Other cases use them again after each disruptive step. |
| lib/guest-lib.sh | Functions for the check scripts in the guest (assertions, bonding state, peer namespace, module reload). run.sh installs it as /usr/local/lib/mlx4test/guest-lib.sh. |
| lib/qmp.py | Small QMP client. Example: `python3 lib/qmp.py SOCK set_link '{"name":"p0","up":false}'` |
| lib/dmesg-allow.txt | Allowlist for the kernel log scanner. One extended regex for each line. |
| lib/node-mlx4_core.conf | The /etc/modprobe.d/mlx4_core.conf of the node. |
| cases/T01..T11 | One executable for each case. Each case writes TAP. It exits non-zero if a check fails. |

## Write a check
A case is a bash script on the host. Each check sends a guest script on stdin; it runs as root in the guest,
after lib/guest-lib.sh:

    gcheck "eno1 has carrier" <<'EOF'
    expect_eq "$(sysfs_net eno1 carrier)" 1 "eno1 carrier"
    EOF

Give host values as NAME=VALUE arguments: `gcheck "..." BDF="$bdf" <<'EOF'`. The check passes when the script
exits 0. Its output is the diagnostic when it fails.

Lint (the repository rules for shell code):

    docker run --rm -u $(id -u):$(id -g) -v "$PWD":/mnt -w /mnt mvdan/shfmt:v3.10.0 -i 4 -ci -bn -l -d tests/run.sh tests/lib/*.sh tests/guest/*.sh tests/cases/*
    docker run --rm -v "$PWD":/mnt -w /mnt koalaman/shellcheck:v0.10.0 tests/run.sh tests/lib/*.sh tests/guest/*.sh tests/cases/*

tests/.shellcheckrc lets shellcheck follow the sourced libraries.

## Build the guest image
Run this command one time. It takes approximately 3 minutes.

    tests/guest/make-image.sh            # --force: build again. --bond-mode MODE: default active-backup.

The script makes an overlay on work/vm/debian-12-genericcloud-amd64.qcow2. It does not change that file.
The image has:
- The user `lab` with sudo and no password. The SSH key is work/tests/id_ed25519.
- One kernel only: linux-image-6.1.0-59-amd64 and its headers, version 6.1.195-1. The metapackages are on hold at
  6.1.195-1. The script removes the cloud kernel. If bookworm-security does not have 6.1.195-1 any more, the script
  adds the snapshot.debian.org archive 20261219T001800Z.
- gcc, make, dkms, ifenslave, ifupdown, iproute2, ethtool, rdma-core, ibverbs-utils, infiniband-diags, pciutils, tcpdump.
- A serial console (console=ttyS0,115200) and a persistent journal. The apt timers and unattended-upgrades are off.

Network configuration. The genericcloud image uses netplan and systemd-networkd for its first NIC. It does not
have ifupdown. The script changes this:
- It removes the netplan and cloud-init network configuration. It disables cloud-init after the first boot.
- The management NIC (MAC 52:54:00:12:34:56) gets the name `mgmt0`. systemd-networkd gets its address with DHCP.
  Thus SSH operates also when networking.service fails.
- ifupdown (networking.service) starts bond0, as on the node. The file /etc/network/interfaces.d/bond0 has:
  `bond0 inet static 192.168.77.10/24, bond-slaves eno1 eno1d1, bond-mode active-backup, bond-miimon 100, bond-primary eno1`.

## Topology
    mgmt0   virtio-net. User-mode network. hostfwd 127.0.0.1:<random port> -> guest port 22.
    hub 1:  p0    --- card port 1 (eno1)     QMP set_link p0 on/off
            p1    --- card port 2 (eno1d1)   QMP set_link p1 on/off
            peer0 --- virtio-net 52:54:00:77:00:01. The cases move it into netns "peer" with 192.168.77.1/24.
    card:   -device mlx4-cx3pro,netdev=p0,netdev1=p1,acpi-index=1   (udev gives the names eno1 and eno1d1)
    --no-card: two virtio-net NICs replace the card on p0 and p1. acpi-index=1 gives eno1.
               A .link file gives eno1d1 to MAC 52:54:00:77:00:12.

Thus traffic from bond0 to 192.168.77.1 must go through the card.

QEMU runs in the `mlx4emu-qemu` container (`--device /dev/kvm --network host -v <repo>:/r`). It uses
work/qemu/qemu-11.1.3/build/qemu-system-x86_64 with -L pc-bios. `--qemu host` uses the QEMU of the host. That QEMU
does not have the card device. The VM has q35, KVM, -cpu host, 2 vCPUs and 2048 MiB (set VM_MEM to change this).
Each VM start gets the lock work/tests/vm.lock (flock). Thus only one VM runs at a time. A second run waits.

## Run the suite
    tests/run.sh --driver intree                  # baseline. It must pass when the emulator is correct.
    tests/run.sh --driver ofed                    # installs the ISO one time (cache), then runs the cases and T01
    tests/run.sh --driver ofed --reinstall        # installs again
    tests/run.sh --driver ofed --iso out/other.iso    # an other bundle, e.g. one without backport 0307
    tests/run.sh --cases 'T0[56]*'                # some cases only (glob on the case names)
    tests/run.sh --no-card                        # tests the harness without the card (T05-T08 and T11 run)
    tests/run.sh --no-card --simulate-missing-netdevs --cases 'T05*'   # there is no eno1/eno1d1. T05 must fail.
    tests/run.sh --modprobe-conf tests/lib/node-mlx4_core.conf         # boot with the module options of the node
    tests/run.sh --keep                           # the VM stays on. run.sh waits and keeps the lock. It shows the SSH command.

OFED install (`--driver ofed`). run.sh starts a VM from work/tests/ofed-<card|nocard>.qcow2 (backing file
base.qcow2). It copies the MFT archive and the ISO into the guest. Then it does the steps of the install procedure:
`tar xzf mft…; ./install.sh`, then `mount -o ro,loop …iso /mnt/ofed; ./mlnxofedinstall --force`. Then it stops the VM.
A stamp file (sha256 of the ISO and MFT, time of base.qcow2, topology) tells if run.sh can use the cache again.
The install logs are in the guest in /var/log/mlx4test/ (T01 reads them) and in runs/<ts>/install/.

## Results
run.sh writes TAP 13 to stdout:
- one line for each case. The TAP of the case is below it, with indent (subtest).
- after each case, the line `<case>: kernel log clean`. It checks the kernel messages of the case, also across reboots.
- with the card, the last line is `emulator: no unimplemented commands/registers`. It searches EMU_FAIL_RE in the
  stderr of the emulator.

Exit status 0 means that all checks passed. When a check fails, run.sh shows the guest output as `#` lines.
`# TODO` marks known gaps (no SR-IOV capability, RoCE datapath, in-tree limits). They do not make the run fail.

Artifacts are in work/tests/runs/<YYYYmmdd-HHMMSS>-<driver>[-nocard]/:

    run.log  serial.log  qemu.stderr (emulator log)  qemu.sh (QEMU command line)  qmp.log
    dmesg-boot.txt  dmesg.txt  journal.txt  journal-all-boots.txt  state.txt  lspci-vvv.txt
    <case>/tap.txt  <case>/stderr.txt  <case>/kernel.log[.bad]  install/ (if the OFED install ran)

run.sh deletes the disk overlay at the end. Use --keep-disk to keep it.

Kernel log scanner (dmesg_scan in lib/common.sh). A line fails the check if it has WARNING:, BUG:, Oops,
Call Trace, unknown symbol, general protection, kernel panic, refcount_t: or list corruption. A line also fails
if it has mlx4, mlx_compat, ib_core, rdma or bond0 together with fail, error, invalid, unable, illegal, legal range,
unknown parameter or bad value (any case). The scanner ignores lines that agree with lib/dmesg-allow.txt. A case can
add regexes for lines that it causes on purpose in $CASE_DIR/dmesg-allow.txt.

## Cases
| Case | Checks | --no-card |
|---|---|---|
| T01 install | OFED only. MFT install.sh and mlnxofedinstall exit 0. ofed_info. All DKMS modules installed. Modules are in updates/dkms with the correct vermagic. **No incompatible-pointer-types or implicit-declaration warnings in the mlx4 and compat build log** (this warning class caused the missing netdevs). openibd enabled. | skip |
| T02 probe | 15b3:1007 is bound to mlx4_core. mlx4_port1/2 = eth. devlink device and ports (eno1, eno1d1). Firmware version. MSI-X async and completion vectors. Completion interrupts occur with traffic. | skip |
| T03 netdevs | eno1 and eno1d1 come from mlx4_en on the PF (exactly 2). dev_port 0/1. Distinct and valid MACs. bond0 MAC. Module file location and srcversion (in-tree: kernel/drivers, OFED: updates/dkms). Version string. | skip |
| T04 ethtool | -i, link, -k, -c, -g, -l, -S, -T, -a, -P on the two ports. Set, read back and restore for -C (usecs, frames, adaptive), -K gro/rxvlan, -G, -L, -A. An unsupported -C parameter must fail. -p. bond0 is correct after the changes. | skip |
| T05 node network | No failed units. networking.service is active and logs no failure. eno1 and eno1d1 have the correct driver. bond0 slaves are exactly eno1 and eno1d1, MII up. eno1 is active. Carrier and IP. Route through bond0. ping -c 5 goes through the active slave (tx counter). | yes |
| T06 failover | set_link p0 off: eno1d1 becomes active, ping. p0 on: eno1 comes back (primary), failure count. p1 off/on. Continuous ping (10/s) loses less than 15 packets. Both ports off: no carrier. Both on: all T05 checks. | yes |
| T07 VXLAN | VXLAN overlay vni 1, port 8472, between the root namespace (bond0) and the peer namespace. MTU 1450, ping, full-size packet with DF, fragmented packet, 1 MiB TCP. | yes |
| T08 lifecycle | ifdown/ifup. Unload and load the mlx4 and IB stack. OFED: openibd restart. Reboot. All T05 checks after each step. | yes (no module reload) |
| T09 RDMA | mlx4_ib loaded. mlx4_0 with 2 ports, ACTIVE, Ethernet. fw_ver. rdma link netdevs. GID table and bond0 IPv4 GID. ibstat. ibv_rc_pingpong (TODO if RDMA_DATAPATH is not 1). | skip |
| T10 SR-IOV | The mlx4_core.conf of the node: sriov_numvfs 4, 4 VFs (15b3:1004) bound to mlx4_core, VF netdevs, PF correct, T05 checks. TODO if the device has no SR-IOV capability. | skip |
| T11 module params | modinfo has all options. /sys/module/mlx4_core/parameters shows the node options. No unknown parameter. T05 checks with the options. | module part only |

Known result: the in-tree 6.1 mlx4_core does not load with log_num_mgm_entry_size=-10. It accepts only -7..0 or
7..12 (modprobe gives EINVAL). The value -10 is the OFED 4.9 default. Thus T10 and T11 remove this option for
`--driver intree`. T11 shows the rejection as a TODO line.

Environment variables: VM_MEM, CASE_TIMEOUT (default 1800 s), EMU_FAIL_RE, MLX4EMU_PROPS (more ",prop=val" for the
device), RDMA_DATAPATH=1, QEMU_MODE, HOST_QEMU.
