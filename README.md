# MLNX_OFED 4.9 LTS for Debian 12 (bookworm), ConnectX-3 and ConnectX-3 Pro

MLNX_OFED 5.x does not include the mlx4 driver for ConnectX-3 and ConnectX-3 Pro.
MLNX_OFED 4.9 LTS includes this driver, but it supports only kernels up to 5.4.
This repository patches MLNX_OFED 4.9-7.1.0.0 for Debian 12.
The target kernel is the Debian 12 stock kernel 6.1.0-59-amd64 (package version 6.1.195-1).

## Build the packages

1. Put these files in the `inputs/` directory. Do not change them.
   - `MLNX_OFED_LINUX-4.9-7.1.0.0-debian10.0-x86_64.tgz` from NVIDIA. This file contains all the source packages.
   - `mft-4.15.1-9-x86_64-deb.tgz` from https://www.mellanox.com/downloads/MFT/mft-4.15.1-9-x86_64-deb.tgz.
     The SHA-256 checksum is `dae7f419f8311ee5f4640d3dad2f34b8c45b0386fed7ceb340e9de1829e40ce8`.
   - Optional: a vendor firmware package (`firmware-nic-*.deb`). The build does not change this file.
     It copies the file to `out/`.
2. Run `./build.sh`. The build uses only Docker. The build time is approximately 3 minutes.
3. Get the output files from `out/`:
   - `mft-4.15.1-9-bookworm-x86_64-deb.tgz`: the NVIDIA MFT package with the patched kernel-mft-dkms.
   - `MLNX_OFED_LINUX-4.9-7.1.0.0-bookworm-x86_64.iso`: the patched MLNX_OFED bundle.
   - `firmware-nic-*.deb`, if you supplied one.
   - `SHA256SUMS`: the checksums of the output files.

## Check the scripts

`lint.sh` checks all the shell scripts in the repository. It uses Docker.

1. Run `./lint.sh`.
2. Make sure that the last line is `==> no problems`.
   If it is not, correct the problems that `shfmt` and `shellcheck` show.

The `shfmt` settings are in `.editorconfig`.

## Install on a node

The node must use Debian 12 with the stock kernel 6.1.0-59-amd64.

1. Install the kernel and the kernel headers. Hold the versions:

        apt-get install linux-image-amd64=6.1.195-1 linux-headers-amd64=6.1.195-1
        apt-mark hold linux-image-amd64 linux-headers-amd64

2. Install the build tools:

        apt-get install -y gcc make dkms

3. Optional: install MFT from the tgz file:

        tar -xzf mft-4.15.1-9-bookworm-x86_64-deb.tgz
        cd mft-4.15.1-9-bookworm-x86_64-deb
        ./install.sh

4. Mount the ISO file and run the installer:

        mount -o ro,loop MLNX_OFED_LINUX-4.9-7.1.0.0-bookworm-x86_64.iso /mnt
        /mnt/mlnxofedinstall --force --without-srptools

5. Rebuild the initramfs. Then the node loads the OFED modules at boot:

        update-initramfs -u

6. Reboot the node.

Step 3 is optional because the OFED installer removes MFT and installs the same MFT version from the ISO.
DKMS builds all kernel modules on the node.

> **Caution:** Always use `--without-srptools`. Without it, the installer starts `srp_daemon`, which starts `openibd`.
> Then `openibd` replaces the running mlx4 driver during the installation. eno1 and eno1d1 go out of bond0
> and do not come back until the reboot. If you are connected through bond0, you lose the connection.
> The test T01 checks that bond0 continues to operate after the installation.

> **Caution:** Do not install a different kernel version without a test.
> Debian kernel updates can change the configure results of OFED.
> Test each new kernel on one node before you install it on other nodes.

## What is patched

Each change to the NVIDIA code is a patch in `patches/`.
Some problems are also fixed in the kernel 6.1 mlx4 driver or in the upstream kernel.
For these problems, the patch uses the same solution.
A configure check controls each change, thus the code also builds on Ubuntu 20.04 (kernel 5.4).

### mlx4 and RDMA kernel drivers (mlnx-ofed-kernel)

Runtime fixes. Without these patches, the build is correct but the driver fails on a running 6.1 system:

- **mlx4_en: create the network interfaces (eno1, eno1d1) on kernel 6.1** ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/backports/0307-BACKPORT-mlx4_en-declare-supported_coalesce_params.patch)).
  Since kernel 5.7, the kernel does not register a network interface if its driver supports `ethtool -C` but does not declare the supported coalesce settings.
  The patch adds this declaration with the same flags as the kernel mlx4_en driver.
  The patch also makes `ethtool -C` work.
- **mlx4_en: send the hardware timestamp requests (PTP) to the driver on kernel 5.15 and later** ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/pre-configure/0012-compat-add-HAVE_NDO_ETH_IOCTL.patch)) ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/backports/0311-BACKPORT-mlx4_en-hardware-timestamp-ioctls-via-ndo_e.patch)).
  Since kernel 5.15, the kernel sends `SIOCSHWTSTAMP` and `SIOCGHWTSTAMP` only to `.ndo_eth_ioctl`. OFED 4.9 used `.ndo_do_ioctl`.
  Then `ptp4l` could not enable hardware timestamps. The patch sets `.ndo_eth_ioctl` to the same function.
  The kernel 6.1 mlx4_en driver uses the same solution. Bonding also sends these requests through `.ndo_eth_ioctl`.
- **Configure: let mlx4_core load mlx4_en and mlx4_ib** ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/pre-configure/0010-configure-don-t-block-request_module-when-building-i.patch)).
  OFED disabled the automatic module load if the build ran in a Docker container. Then no network interfaces were created.
  The patch removes this Docker check. A DKMS build on the node was not affected.
- **RDMA core: update the RoCE addresses when bond membership changes** ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/pre-configure/0011-compat-detect-netdev_walk_all_-upper-lower-_dev_rcu-.patch)) ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/backports/0308-BACKPORT-RDMA-core-IPoIB-upper-lower-walk-callbacks-.patch)).
  Kernel 5.10 changed the callback type of `netdev_walk_all_upper_dev_rcu()`. The old configure check failed on kernel 6.1.
  Then the RDMA core ignored the bond events, and the RoCE GID table did not follow bond0.
  The patch adds a configure check for the new type and changes the callbacks to `struct netdev_nested_priv`, as in the upstream kernel.
- **mlx4_ib: copy the RoCE destination MAC address with `ether_addr_copy()`** ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/backports/0309-BACKPORT-mlx4_ib-copy-the-RoCE-destination-MAC-with-.patch)).
  The old code copied 6 bytes into a 4-byte field. Kernel 6.1 shows a warning on the first RoCE connection.
  The kernel 6.1 mlx4_ib driver uses the same line.
- **IPoIB: declare the supported coalesce settings** ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/backports/0310-BACKPORT-IPoIB-declare-supported_coalesce_params-for.patch)).
  This is the same problem as patch 0307. Without it, an IPoIB interface does not register on kernel 6.1. This applies only to InfiniBand ports.
- **IPoIB: set the hardware address with `dev_addr_mod()`** ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/backports/0312-BACKPORT-IPoIB-write-dev-dev_addr-with-dev_addr_mod.patch)).
  Kernel 5.17 and later do not allow direct writes to `dev->dev_addr`. The upstream IPoIB driver uses the same function. This applies only to InfiniBand ports.
- **Configure: detect the iSCSI target functions with the kernel 5.18 names** ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/pre-configure/0013-compat-isert-transport-checks-also-match-struct-iscs.patch)).
  Without this patch, the iSER target does not register `get_sup_prot_ops`. The kernel 6.1 target core calls this function at each login without a NULL check.
- **openibd: unload the NFS-over-RDMA modules before `rdma_cm`** ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/pre-configure/0014-openibd-unload-NFS-over-RDMA-modules-before-rdma_cm.patch)).
  Debian rdma-core loads `rpcrdma` automatically. `openibd` did not unload it, so it could not unload `rdma_cm`.
  Then `mlnxofedinstall --force` stopped with an error. The emulator test found this problem.
  The patch unloads `rpcrdma`, `xprtrdma` and `svcrdma` first. If one of these modules is in use, `openibd` stops with a message, as before.
- **DKMS: build only the mlx4 driver stack** ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/pre-configure/0007-dkms-default-to-the-mlx4-stack-only-no-mlx5-mlxfw.patch)).
  The mlx5 driver is not ported. If mlx5 is in the default module set, each DKMS build fails.

Build fixes. Kernel functions changed names or arguments between kernel 5.4 and kernel 6.1.
These patches use the new functions. The behavior does not change.

- **Compat headers: add items that kernel 6.1 moved or removed.**
  `netdevice.h` does not include `ethtool.h` since kernel 5.13 ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/pre-configure/0001-compat-include-linux-ethtool.h-from-netdevice.h.patch)).
  The kernel removed `uninitialized_var()` in kernel 5.9 ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/pre-configure/0002-compat-provide-uninitialized_var-removed-in-5.9.patch)).
- **Memory-map lock: use the `mmap_lock` functions.** Kernel 5.8 replaced `mmap_sem`.
  The patches use the same functions as the upstream drivers ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/pre-configure/0003-compat-add-HAVE_MMAP_READ_LOCK-and-mmap_-read-write-.patch)) ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/backports/0301-BACKPORT-use-mmap_-read-write-_-lock-unlock-instead-.patch)).
- **Configure: add checks for kernel 5.6 to 6.1 changes.** OFED then selects the correct code for kernel 6.1
  ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/pre-configure/0004-compat-add-configure-checks-for-5.6-5.14-API-changes.patch)) ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/pre-configure/0008-compat-6.1-support-configure-checks-and-header-fallb.patch)) ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/pre-configure/0009-compat-configure-checks-the-storage-ULPs-need-on-6.1.patch)).
- **Module makefile: link the modules on kernel 5.12 and later** ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/pre-configure/0005-makefile-pass-LINUXINCLUDE-without-literal-backslash.patch)).
- **Configure: correct the symbol export check.** The old check searched the kernel source files and gave an incorrect result on kernel 6.1.
  Then mlx4_en used a symbol that kernel 6.1 does not export. The check now uses `Module.symvers` ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/pre-configure/0006-compat-LB_CHECK_SYMBOL_EXPORT-trust-Module.symvers-w.patch)).
- **Source: replace `/* fall through */` comments with `fallthrough;`.** Kernel 5.15 and later require this keyword when `-Werror` is set ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/backports/0300-BACKPORT-use-fallthrough-instead-of-fall-through-com.patch)).
- **RDMA memory pinning: use the kernel 5.9 arguments of `get_user_pages_remote()`** ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/backports/0302-BACKPORT-umem_odp-get_user_pages_remote-without-task.patch)).
- **mlx4 crash dump: use `struct proc_ops` (kernel 5.6)** ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/backports/0303-BACKPORT-mlx4-crdump-use-struct-proc_ops-on-5.6.patch)).
- **mlx4_en receive path: use the kernel 5.14 arguments of `__skb_frag_unref()`** ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/backports/0304-BACKPORT-mlx4_en-__skb_frag_unref-takes-a-recycle-ar.patch)).
- **RDMA core, IPoIB and blk-mq-rdma: build on kernel 6.1.** The patch changes the sysfs attribute groups, a removed P2P DMA function,
  the MAC address functions and the return type of `blk_mq_map_queues()` ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/backports/0305-BACKPORT-RDMA-core-IPoIB-and-blk-mq-rdma-build-on-6..patch)).
- **mlx4: build on kernel 6.1.** The patch replaces the old `pci_*` DMA functions with the generic DMA functions.
  It sets the MAC address with `eth_hw_addr_set()`. It also changes the sysfs groups and a `bitmap_weight()` type.
  The kernel mlx4 driver uses the same changes ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/backports/0306-BACKPORT-mlx4-builds-on-6.1.patch)).

### Other kernel packages

- **MFT kernel module: use `dma_map_single()`.** Kernel 5.18 removed `pci_map_single()`.
  `mst start` and `mlxconfig` need this module ([patch](patches/kernel-mft-4.15.1/0001-mst_pciconf-use-dma_-map-unmap-_single.patch)).
- **rshim: use local terminal functions on kernel 6.1.** This module is for BlueField and is not used on ConnectX-3.
  The default installer profile requires it ([patch](patches/rshim-1.18/0001-rshim-build-on-6.1-termios-helpers-INIT_C_CC.patch)).
- **iSER, iSER target and SRP: use the kernel 5.12 to 6.1 SCSI and iSCSI names.** These storage modules are not used.
  The default installer profile requires them ([patch](patches/iser-4.9/0001-iser-build-on-5.12-and-6.1.patch)) ([patch](patches/isert-4.9/0001-isert-build-on-5.12-and-6.1.patch)) ([patch](patches/srp-4.9/0001-srp-build-on-5.12-and-6.1.patch)).

### Installer (mlnxofedinstall)

- **Use the Debian 12 package names** (OpenSSL 3, gfortran 12, no dpatch) ([patch](patches/installer/0001-mlnxofedinstall-debian12-package-names.patch)).
- **Make the post-install check look for the mlx4 modules, not the mlx5 modules** ([patch](patches/installer/0002-mlnxofedinstall-verify-mlx4-modules-not-mlx5.patch)).
- **Disable NVMe-oF, NFS over RDMA and soft-RoCE by default.** These packages are not ported or are not in the bundle ([patch](patches/installer/0003-mlnxofedinstall-disable-unported-kernel-packages.patch)).
- **Use the Debian rdma-core user-space libraries by default (`--upstream-libs`).** This prevents a mix of the old OFED libmlx4 and the Debian 12 libibverbs ([patch](patches/installer/0004-mlnxofedinstall-default-to-upstream-libs.patch)).
- Not a patch: the `distro` file of the bundle contains `skip-distro-check`. Thus the installer needs no flag on Debian 12 (`build/make-bundle.sh`).

### Rebuilt without changes

- **mstflint 4.14**: the build uses the same source again. The stock package links to OpenSSL 1.1, and Debian 12 does not have OpenSSL 1.1 (`build/build-mstflint-deb.sh`).

## Differences from the Ubuntu 20.04 driver (OFED 4.9-3.1.5.0, kernel 5.4)

> **Caution:** On the Debian 6.1 kernel, three functions are different from the old driver.
> The cause is OFED 4.9, which does not support the new kernel interfaces. The patches do not cause these differences.
> All other items are the same. The module parameters are identical.
> On kernel 5.4, the patched source compiles to the same driver logic (refer to `compare/` and `NOTES.md`).
>
> 1. **VXLAN offload** is not available. Kernel 5.9 changed the VXLAN port interface.
>    To check the old system, run `ethtool -k <mlx4 interface> | grep udp_tnl`.
>    If the result is `off [fixed]`, this difference has no effect.
> 2. **`devlink dev param`** shows no mlx4 parameters. The module options in `/etc/modprobe.d` continue to work.
> 3. **NAPI polling** cannot check the IRQ affinity. The driver uses its packet-count method.
>    The configuration and the functions do not change.
>
> On the reference system, item 1 is already off. Thus these differences have no effect there.
>
> Note: both drivers (OFED 4.9 and the kernel driver) set the inner checksum flags on all VXLAN packets.
> They also do this when they do not use the checksum offload for the packet. The card ignores these flags
> if the packet is not on the VXLAN port of the card. The checksums are then already correct. This has no effect.
>
> `ethtool -C` was on this list before. The problem was larger: kernel 6.1 did not register the mlx4 network interfaces.
> Then eno1 and eno1d1 did not exist, and bond0 had no slaves. Patch 0307 fixes this problem. `ethtool -C` now works.

## Limits

- The build does not include mlx5 (ConnectX-4 and later).
- NVMe over Fabrics (mlnx-nvme) is not ported. The debian10 bundle does not contain nfsrdma or rdma-rxe.
- The DKMS modules are not signed. This is satisfactory if Secure Boot is off.
- Tests in virtual machines show that these items work: the installation, the DKMS builds, the module load and `mst start`.
- `tests/static/check-tree.sh` checks a built tree for the known problems of this kind. It fails on the old build and passes on the current build.
- The test suite with an emulated card (`tests/`) passes. It verifies the network interface registration, bond0, failover, VXLAN, SR-IOV and RoCE devices.
  The suite fails on a bundle without patch 0307, as it must.
- RoCE traffic on the network, the real firmware and `mlxconfig` need a test on a real ConnectX-3 Pro.

The research log is `NOTES.md`. The tag `bookworm-5.15-vm-verified` contains the earlier kernel 5.15 work.
