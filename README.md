# MLNX_OFED 4.9 LTS for Debian 12 (bookworm), ConnectX-3 / ConnectX-3 Pro

MLNX_OFED 5.x dropped mlx4 (ConnectX-3/-3 Pro). 4.9 LTS still has it but only supports kernels
up to 5.4. This repo patches 4.9-7.1.0.0 so it builds and installs on Debian 12 with Debian's
**stock kernel (6.1)**; the same patch series also builds on 5.15.

## Build

Put these in `inputs/` (from NVIDIA, unmodified):
- `MLNX_OFED_LINUX-4.9-7.1.0.0-debian10.0-x86_64.tgz` (carries every source package)
- `mft-4.15.1-9-x86_64-deb.tgz` (https://www.mellanox.com/downloads/MFT/mft-4.15.1-9-x86_64-deb.tgz,
  sha256 dae7f419f8311ee5f4640d3dad2f34b8c45b0386fed7ceb340e9de1829e40ce8)
- optional: a vendor firmware package (`firmware-nic-*.deb`). It isn't built, only copied to `out/`.

Then run `./build.sh` (needs only docker, ~3 min). Output in `out/`:
- `mft-4.15.1-9-bookworm-x86_64-deb.tgz`: stock MFT with the 6.1-patched kernel-mft-dkms
- `MLNX_OFED_LINUX-4.9-7.1.0.0-bookworm-x86_64.iso`
- `firmware-nic-*.deb` (if given), `SHA256SUMS`

## Install on a node (Debian 12, stock linux-image-amd64)

    apt-get install -y linux-headers-$(uname -r) gcc make dkms
    tar -xzf mft-4.15.1-9-bookworm-x86_64-deb.tgz && (cd mft-4.15.1-9-bookworm-x86_64-deb && ./install.sh)
    mount -o ro,loop MLNX_OFED_LINUX-4.9-7.1.0.0-bookworm-x86_64.iso /mnt
    /mnt/mlnxofedinstall --force
    reboot

The OFED installer removes and reinstalls mft/kernel-mft-dkms itself (same version, from the ISO),
so the MFT tgz step is optional. All kernel modules are built by DKMS on the node and rebuilt
automatically for new Debian kernels.

## What is patched

Every change to NVIDIA's code is a patch in `patches/`. Where the kernel's own 6.1 mlx4 driver
(or upstream) already solved the same problem, the patch does it the same way, guarded by a configure
check so the code still builds on Focal's 5.4.

### mlx4 / RDMA kernel drivers (mlnx-ofed-kernel)
Runtime fixes (built fine, but broke on a running 6.1 system):
- **Patched mlx4_en so eno1/eno1d1 get created on 6.1** ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/backports/0307-BACKPORT-mlx4_en-declare-supported_coalesce_params.patch)).
  Since 5.7 the kernel refuses to register a network interface whose driver supports `ethtool -C`
  without declaring which coalescing settings it accepts. Added that declaration with the same flags
  the kernel's own mlx4_en uses; this also makes `ethtool -C` work.
- **Patched module selection so DKMS builds only the mlx4 stack** ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/pre-configure/0007-dkms-default-to-the-mlx4-stack-only-no-mlx5-mlxfw.patch)).
  mlx5 isn't ported, and with it in the default set every DKMS build failed.

Build fixes (kernel APIs renamed or removed between 5.4 and 6.1; same behavior, new spelling):
- **Patched the compat headers for things 6.1 moved or removed**: `ethtool.h` no longer pulled in by
  `netdevice.h` ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/pre-configure/0001-compat-include-linux-ethtool.h-from-netdevice.h.patch)),
  `uninitialized_var()` ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/pre-configure/0002-compat-provide-uninitialized_var-removed-in-5.9.patch)).
- **Patched memory-map locking for the 5.8 rename** (`mmap_sem` → `mmap_lock` helpers, as upstream
  converted every driver) ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/pre-configure/0003-compat-add-HAVE_MMAP_READ_LOCK-and-mmap_-read-write-.patch)) ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/backports/0301-BACKPORT-use-mmap_-read-write-_-lock-unlock-instead-.patch)).
- **Added configure checks for 5.6–6.1 API changes** so OFED picks the right code for 6.1
  ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/pre-configure/0004-compat-add-configure-checks-for-5.6-5.14-API-changes.patch)) ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/pre-configure/0008-compat-6.1-support-configure-checks-and-header-fallb.patch)) ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/pre-configure/0009-compat-configure-checks-the-storage-ULPs-need-on-6.1.patch)).
- **Patched the module makefile** so 5.12+ kernels link the modules ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/pre-configure/0005-makefile-pass-LINUXINCLUDE-without-literal-backslash.patch)).
- **Patched an export check that guessed wrong on 6.1** (it grepped kernel sources instead of trusting
  `Module.symvers`, so mlx4_en referenced a symbol 6.1 doesn't export) ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/pre-configure/0006-compat-LB_CHECK_SYMBOL_EXPORT-trust-Module.symvers-w.patch)).
- **Switched `/* fall through */` comments to `fallthrough;`** (required by 5.15+ warnings + `-Werror`) ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/backports/0300-BACKPORT-use-fallthrough-instead-of-fall-through-com.patch)).
- **Patched RDMA memory pinning for the 5.9 `get_user_pages_remote()` signature** ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/backports/0302-BACKPORT-umem_odp-get_user_pages_remote-without-task.patch)).
- **Patched mlx4 crash-dump procfs for `struct proc_ops`** (5.6) ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/backports/0303-BACKPORT-mlx4-crdump-use-struct-proc_ops-on-5.6.patch)).
- **Patched mlx4_en RX page release for the 5.14 `__skb_frag_unref()` signature** ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/backports/0304-BACKPORT-mlx4_en-__skb_frag_unref-takes-a-recycle-ar.patch)).
- **Patched the RDMA core, IPoIB and blk-mq-rdma for 6.1**: sysfs attribute groups, removed P2P DMA
  helper, MAC address helpers, `blk_mq_map_queues()` return type ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/backports/0305-BACKPORT-RDMA-core-IPoIB-and-blk-mq-rdma-build-on-6..patch)).
- **Patched mlx4 for 6.1**: old `pci_*` DMA calls → the generic DMA API, MAC address set through
  `eth_hw_addr_set()`, sysfs groups, an unsigned `bitmap_weight()` ([patch](patches/mlnx-ofed-kernel-4.9-7.1.0.0/backports/0306-BACKPORT-mlx4-builds-on-6.1.patch)).
  All the same way the kernel's own mlx4 driver was converted.

### Other kernel packages
- **Patched MFT's kernel module (needed for `mst start`/`mlxconfig`)**: `pci_map_single()` →
  `dma_map_single()`, as removed in 5.18 ([patch](patches/kernel-mft-4.15.1/0001-mst_pciconf-use-dma_-map-unmap-_single.patch)).
- **Patched rshim** (BlueField; unused here, but the installer's default profile requires it) for
  6.1 terminal helpers ([patch](patches/rshim-1.18/0001-rshim-build-on-6.1-termios-helpers-INIT_C_CC.patch)).
- **Patched iSER, iSER target and SRP** (storage; unused here, required by the default profile) for
  5.12–6.1 SCSI/iSCSI API renames ([patch](patches/iser-4.9/0001-iser-build-on-5.12-and-6.1.patch)) ([patch](patches/isert-4.9/0001-isert-build-on-5.12-and-6.1.patch)) ([patch](patches/srp-4.9/0001-srp-build-on-5.12-and-6.1.patch)).

### Installer (mlnxofedinstall)
- **Debian 12 package names** (OpenSSL 3, gfortran 12, no dpatch) ([patch](patches/installer/0001-mlnxofedinstall-debian12-package-names.patch)).
- **Post-install check looks for mlx4 modules instead of mlx5** ([patch](patches/installer/0002-mlnxofedinstall-verify-mlx4-modules-not-mlx5.patch)).
- **NVMe-oF, NFS-over-RDMA and soft-RoCE off by default** (not ported / not in the bundle) ([patch](patches/installer/0003-mlnxofedinstall-disable-unported-kernel-packages.patch)).
- **Use Debian's rdma-core userspace (`--upstream-libs`) by default**, so OFED's old libmlx4 isn't
  mixed with bookworm's libibverbs ([patch](patches/installer/0004-mlnxofedinstall-default-to-upstream-libs.patch)).
- Not a patch: the bundle's `distro` file says `skip-distro-check`, so no flag is needed on Debian 12
  (`build/make-bundle.sh`).

### Rebuilt without changes
- **mstflint 4.14**: same source, rebuilt because the stock package links OpenSSL 1.1, which bookworm
  doesn't have (`build/build-mstflint-deb.sh`).

## Differences from the Focal driver (OFED 4.9-3.1.5.0 on Ubuntu 5.4)

> **Warning:** on Debian's 6.1 kernel, three things behave differently from the older driver. OFED 4.9
> doesn't support the newer kernel interfaces involved; the patches here don't cause them. Everything
> else matches: module parameters are identical, and the patches compile to the same driver logic on
> Focal's kernel (see `compare/` and NOTES.md).
>
> 1. **VXLAN offload** is never enabled (the kernel's VXLAN-port interface changed in 5.9). Check a
>    current node with `ethtool -k <mlx4 iface> | grep udp_tnl`: `off [fixed]` there means nothing changes.
> 2. **`devlink dev param`** shows no mlx4 parameters. The module options (`/etc/modprobe.d`) still work.
> 3. **NAPI polling** can't check IRQ affinity, so it uses the driver's packet-count fallback.
>    No configuration or functional change.
>
> On the reference system, (1) is already off, so none of these change anything there.
>
> `ethtool -C` used to be on this list. It was worse than listed: 6.1 refused to register the mlx4
> netdevs at all (no eno1/eno1d1, so bond0 had no slaves). Backport 0307 fixes it, and `ethtool -C`
> works like on Focal.

## Not supported
- mlx5 (ConnectX-4 and newer) is not built
- NVMe over Fabrics (mlnx-nvme) is not ported; nfsrdma/rdma-rxe are not in the debian10 bundle
- DKMS modules are unsigned (fine without Secure Boot)
- Verified in VMs only: install, DKMS builds, module load, mst start. An emulated-card test suite
  (tests/) is in progress; until it passes, netdev registration and bonding are unverified.
  SR-IOV VFs, RoCE traffic and mlxconfig on a real CX3 Pro still need a hardware test.

Research log: NOTES.md. Earlier 5.15 state: tag `bookworm-5.15-vm-verified`.
