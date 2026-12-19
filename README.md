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

## What is patched (`patches/`)
- `mlnx-ofed-kernel-4.9-7.1.0.0/pre-configure`: compat layer and configure checks (5.6 → 6.1 APIs),
  build fixes, DKMS default = mlx4 stack only (no mlx5)
- `mlnx-ofed-kernel-4.9-7.1.0.0/backports`: driver source changes (applied after OFED's own backports)
- `kernel-mft-4.15.1`, `rshim-1.18`, `iser-4.9`, `isert-4.9`, `srp-4.9`: per-package ports
- `installer`: debian12 package names, mlx4 post-install check, NVMe-oF/nfsrdma/rxe off by default,
  rdma-core (UPSTREAM_LIBS) userspace by default
- mstflint 4.14 is rebuilt unchanged against OpenSSL 3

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
