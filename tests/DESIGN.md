# mlx4 test suite: emulated ConnectX-3 Pro

## Why
The port broke on real hardware at a point that no earlier test reached: mlx4_en's
register_netdev() was rejected by 6.1's ethtool_check_ops(), so eno1/eno1d1 never appeared,
bond0 had no slaves and networking.service failed. VM tests without a card only proved that the
modules compile and load. Everything after "a device was probed" was untested.

## Goal
Run the real driver code paths that a node runs (probe, netdev and RDMA device registration,
open/close, link events, bonding, traffic, SR-IOV, unload/reload, reboot, ISO install) on the stock
Debian 6.1 kernel, without a ConnectX-3 Pro. Turn each node behavior into an automated check.

## Acceptance criteria for the suite itself
1. Catch the known failure: with a bundle built WITHOUT backport 0307 the node-network test
   must fail with the same symptoms (no eno1/eno1d1, bond0 without slaves, networking.service
   failed). With 0307 it must pass.
2. Emulator fidelity: every test must also pass with the kernel's in-tree mlx4 driver, which works on
   real CX3 Pro hardware on the same 6.1 kernel. A test that fails in-tree but passes with OFED (or the
   reverse, for a reason in the emulator) is an emulator bug, not a driver result.
3. No silent gaps: any firmware command, doorbell or register the emulator does not implement is
   logged and fails the run, so an incomplete emulator cannot produce a false pass.

## What it can and cannot prove
Our patches change only the driver's kernel-facing side (6.1 APIs, registration, sysfs, devlink,
ethtool, netdev ops, DMA API). The driver/firmware protocol code is identical to the Focal driver.
So the risk lives where the emulator puts no model in the way: the guest kernel is the real
Debian 6.1.195 kernel, and the driver is the real DKMS build from the ISO.
Cannot prove: real firmware behavior (the emulator is a model of it), vendor firmware specifics,
STEER_FORCE_VLAN, flashing, real offload/timing behavior. A hardware canary is still required.

## Architecture
- tests/mlx4emu/: QEMU device model "mlx4-cx3pro" (PCI 15b3:1007), built into QEMU 11.1.3
  in a container (tests/Dockerfile.qemu). Two Ethernet ports, each backed by a QEMU -netdev.
  - BAR0 (1 MiB): HCR command interface (poll + event mode, toggle bit), reset/semaphore, catas
    buffer, MSI-X table/PBA, (SR-IOV comm channel).
  - BAR2 (UAR): EQ/CQ doorbells, send doorbells.
  - Firmware model: MAP_FA/RUN_FW, ICM mapping (MAP_ICM, MAP_ICM_AUX, SET_ICM_SIZE), INIT_HCA
    context bases, QUERY_* replies with ConnectX-3 Pro capabilities, EQ/CQ/QP/SRQ/MPT objects from
    SW2HW_*/QP transitions, MTT translation through the driver's ICM, EQE generation + MSI-X,
    async events (port up/down), DUMP_ETH_STATS, flow steering attach/detach, SET_PORT, INIT/CLOSE_PORT.
  - Ethernet datapath: TX WQE parsing (ownership, gather, inline, VLAN insert, checksum, LSO in
    software), RX into RQ WQEs via steering rules + RSS, CQEs with checksum flags, CQ arm/EQ events.
  - Link control from the harness (QEMU monitor set_link) for failover tests.
  - PCI acpi-index=1 so udev names the ports eno1 / eno1d1, as on the target node.
- tests/guest/: builds a Debian 12 guest image: stock linux-image 6.1.0-59-amd64 (6.1.195-1) pinned,
  gcc/make/dkms, ifupdown config like the target node (bond0 over eno1+eno1d1).
- tests/run.sh: boots the guest under the custom QEMU (KVM) in the container, runs the cases over
  SSH, prints TAP, keeps serial + dmesg + emulator logs per run.

## Test matrix
driver = { in-tree mlx4 (fidelity baseline), OFED bundle installed from the ISO with the node install procedure }
kernel = { Debian 6.1.0-59-amd64; later: same kernel rebuilt with KASAN/lockdep for the OFED run }

## Cases (each a script; dmesg must stay free of WARN/BUG/Oops/"failed" from mlx4/ib/rdma)
- T01 install: MFT install.sh + mount ISO + mlnxofedinstall --force, reboot; dkms status
- T02 probe: mlx4_core bound to the device, FW/caps logged, devlink dev present, no errors
- T03 netdevs: eno1 + eno1d1 exist, driver mlx4_en, dev_port 0/1, MACs from the card
- T04 ethtool: -i -k -c -C -g -G -l -L -S -T -a (set paths must succeed where in-tree succeeds)
- T05 node network: ifupdown bond0 over eno1+eno1d1 up at boot, networking.service active,
       both slaves enslaved, carrier up, ping through bond0
- T06 failover: link down on one port -> bond keeps traffic; link back -> rejoin
- T07 VXLAN overlay over bond0: ping through the VXLAN device
- T08 lifecycle: ifdown/ifup, rmmod/modprobe stack, openibd restart, reboot -> T05 again
- T09 RDMA: mlx4_ib registers, ibv_devinfo ports ACTIVE (RoCE), rdma link, GID table
- T10 SR-IOV: mlx4_core.conf num_vfs/probe_vf/port_type_array/msi_x; VFs probed, VF netdevs, PF ok
- T11 module params: every node option accepted, sysfs/parameters reflect them
