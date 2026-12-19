# OFED + ConnectX-3 Pro on Debian bookworm: research log

## Goal
Run MLNX_OFED with working mlx4 (ConnectX-3 Pro, 15b3:1007) RDMA on Debian bookworm.

## Findings so far
- MLNX_OFED 5.8-7.0.6.1 (debian11.3): no mlx4 at all. No mlx4_core/mlx4_en source, mlx4_ib is a
  dummy stub that DKMS doesn't build, and libmlx4 is disabled with `if (0)` in rdma-core's
  CMakeLists. The installer flags 1003/1004/1007 as unsupported.
- The reference system (Ubuntu 20.04) runs MLNX_OFED 4.9-3.1.5.0, the LTS branch that still ships mlx4.
- MLNX_OFED 4.9-7.1.0.0 is the newest 4.9 LTS.
  - Official distro builds stop at ubuntu20.04 / debian10 / rhel8.8 / sles15sp3.
  - ofed_scripts/configure: SWITCH_NON_SUPPORTED_KVERSION_AND_ABOVE="5.6" (turns off the mlx5 eswitch).
  - It uses mm->mmap_sem directly (mlx4/mr.c, core/umem.c, ...), so it fails to build on 5.8+ (mmap_lock rename).
  - Its compat checks for 5.15-6.1 APIs exist only for RHEL 8.x backport kernels.
- Upstream status (kernel.org, 2026-12-18): 5.4, 5.10 and 5.15 are all EOL; 6.1.195 is the only LTS in range.

## 4.9-7.1.0.0 debian10 userspace on bookworm
Dependency problems: mstflint (libssl1.1), python3-pyverbs (python3 3.7 only), libgcc1 (old name)
in several packages, module-init-tools|kmod (fine).

## Kernel candidates
| Kernel | Port effort for OFED 4.9 | Upstream | Extended support |
|---|---|---|---|
| 5.4.302 | none expected (official target) | EOL | Ubuntu 20.04 ESM (Ubuntu Pro) |
| 5.10.276 | medium (5.5-5.10 API changes) | EOL | Debian 11 ELTS, CIP SLTS 5.10 |
| 5.15.227 | large | EOL | Ubuntu 22.04 kernel |

## Requirement: kernel >= 5.13
Required nftables features need kernel 5.13+. That rules out 5.4 and 5.10
as targets. Real candidates: 5.15 (Ubuntu 22.04 kernel lineage) and 6.1 (bookworm stock, LTS).
5.4/5.10 trial builds are kept only as a baseline.

## Experiments
- build/Dockerfile: bookworm toolchain (gcc 12) used for all trial builds.
- build/prep-kernel.sh: kernel.org tree + Debian-like config + modules_prepare.
- build/try-ofed.sh: configure + make the OFED kernel tree against a kernel (OFED_OPTS overrides modules).

### Unpatched 4.9-7.1.0.0 trial builds (gcc 12, bookworm container)
| Kernel | Full stack (core, mlx4, mlx5, ipoib) | mlx4-only (core, mlx4, mlx4_en, ipoib) |
|---|---|---|
| 5.4.302 | builds, 17 modules | - |
| 5.10.276 | 33 errors | - |
| 5.15.227 | 813 errors (~650 in mlx5 ethtool/fs) | 163 errors |
| 6.1.195 | 2798 errors | 806 errors (compat headers clash with kref.h, sched/mm.h) |

### Patched: 5.15 mlx4-only builds (2026-12-18)
patches/mlnx-ofed-kernel-4.9-7.1.0.0, applied with build/apply-patches.sh:
- pre-configure/0001-0005: ethtool.h include, uninitialized_var, mmap_lock compat + configure
  checks (gup_remote no-task, proc_ops, skb_frag_unref recycle), makefile LINUXINCLUDE fix for
  5.12+ modfinal.
- backports/0300-0304: fallthrough;, mmap_lock wrappers, gup_remote 5.9+, crdump proc_ops,
  __skb_frag_unref recycle arg.
Pristine -> apply-patches.sh -> configure -> make gives 14 modules, 0 errors on both 5.15.227
and 5.4.302 (no regression). The modules have not been loaded yet: modpost has no vmlinux
Module.symvers, so unresolved-symbol warnings aren't meaningful until a full kernel build.
(make exit 2 comes only from the build_py_scripts target needing `python`, which doesn't matter
on Debian.)

## Userspace on bookworm (apt simulation, debian10 bundle 4.9-7.1.0.0)
- Default MLNX_LIBS set: apt picks bookworm's rdma-core 44.0 (libibverbs1, ibverbs-providers, rdma-core,
  librdmacm1...) over OFED's legacy 41mlnx1, but still installs OFED's legacy libmlx4-1
  (libmlx4-rdmav2.so), which rdma-core 44's libibverbs can't load, so CX3 Pro verbs break.
  Focal never hit this because focal's rdma-core (28) is older than 41mlnx1.
- UPSTREAM_LIBS set (mlnxofedinstall --upstream-libs): rdma-core 50mlnx1 is newer than bookworm's 44,
  so OFED wins; its ibverbs-providers contains libmlx4-rdmav25.so. Use this, plus an apt pin
  (Pin-Priority >= 1001 on the OFED repo) so apt upgrades can't mix versions.
- mstflint comes from bookworm (4.21) in both sets; mft 4.15.1 and kernel-mft-dkms 4.15.1 come from OFED.
- MFT: OFED 4.9's installer removes any existing mft/kernel-mft-dkms and installs its bundled 4.15.1,
  so a separate older MFT install step is most likely redundant (check
  `dpkg -l mft kernel-mft-dkms` on the system).

## Open questions
- Does the target system also need OFED mlx5 (CX4+ cards in the same box)? mlx5 on 5.15 is
  ~650 more errors.
- Packaging: DKMS on the nodes (needs autotools if configure is regenerated there) vs prebuilt
  module debs per kernel.


## 2026-12-18: end-to-end install on bookworm + 5.15 (VM)
Bookworm cloud VM, kernel 5.15.227 built with Debian bookworm's config (`build/prep-kernel-debian.sh`,
`make bindeb-pkg`). Bundle = stock debian10 4.9-7.1.0.0 + `build/make-bundle.sh`:
- patched `mlnx-ofed-kernel-{dkms,utils}` (`4.9-OFED.4.9.7.1.0.1.bookworm1`, mlx4 stack only, patch 0007)
- `mstflint` 4.14 rebuilt against libssl3 (stock one needs libssl1.1, absent on bookworm; OFED metapackages require it)
- installer patch 0001: debian12 names (libssl3, libgfortran5, drop dpatch)
- installer patch 0002: post-install module check uses mlx4_ib/mlx4_core (it checked mlx5)

Command: `mlnxofedinstall --upstream-libs --skip-distro-check --force --without-iser-dkms --without-isert-dkms
--without-srp-dkms --without-mlnx-nfsrdma-dkms --without-mlnx-nvme-dkms --without-mlnx-rdma-rxe-dkms` → passed.
DKMS built on the node: mlnx-ofed-kernel (13 modules), kernel-mft-dkms 4.15.1, knem, rshim.
After reboot: mlx_compat, ib_core, mlx4_core/en/ib, ib_ipoib, rdma_cm, ib_umad, knem load from updates/dkms
(srcversion matches), no unknown-symbol errors; `mst start` loads mst_pci; libmlx4-rdmav25.so present.
mlx4_core has num_vfs, probe_vf, port_type_array, msi_x. MFT 4.15.1 mlxconfig knows STEER_FORCE_VLAN.

Not done / open:
- iser/isert/srp (and nfsrdma/nvme/rxe) DKMS not ported: iser fails on 5.15 (`scsi_cmnd->request` removed).
  Must be disabled with --without-* (mlnx-ofed-basic depends on iser/isert/srp; install still passed).
- No CX3 Pro hardware test yet (QEMU cannot emulate mlx4): SR-IOV VFs, RoCE traffic, STEER_FORCE_VLAN.
- mlx5 not built: a CX4+ card in the same node would lose mlx5_ib (in-tree mlx5_ib vs OFED ib_core).
- DKMS modules are unsigned (matters only with Secure Boot / module.sig_enforce).


## 2026-12-19: scope estimates (storage ULPs, mlx5, kernel 6.1)
Target hardware: ConnectX-3 Pro, Ethernet only. No CX4+, no storage protocols in use.

Storage ULP DKMS on 5.15.227 (unpatched; first-pass compile errors):
- iser: 1 (`scsi_cmnd->request`, 5.15 → `scsi_cmd_to_rq()`)
- srp: 4 (same + `QUEUE_FULL` rename)
- isert: 161, nearly all one cause (`struct iscsi_cmd` renamed `iscsit_cmd` in 5.14)
- mlnx-nvme: 20+ (block layer: blk_execute_rq, revalidate_disk, GENHD_FL_UP); likely more after
- mlnx-nfsrdma, mlnx-rdma-rxe: no debs in the debian10 bundle at all

mlx5 (with our 0001-0006 / 0300-0304 applied, 5.15.227): only 3 distinct compile issues left
(mmap_sem in hw/mlx5/main_exp.c, proc_ops in mlx5 crdump.c, undeclared `port` in en_main.c
tunnel features check); link/modpost not yet reached. Eswitch/switchdev stays off on 5.6+.

mlx4 stack with our patches vs 6.1.195 (minimal config): 553 errors, ~480 of them from three compat
headers (kref.h 280, sched/mm.h 141, addrconf.h 57) redefining what 6.1 already has; ~70 real driver
API changes (mlx4_en netdev, ipoib, uaccess, crdump, en_tx).

Kernel sources: kernel.ubuntu.com/mainline v5.15.227 debs exist (linux-image-unsigned, gcc 11.4 jammy,
headers need libc6>=2.34 + libssl3, so installable on bookworm). Upstream 5.15 is EOL (5.15.227 final).


## 2026-12-19: port-6.1 branch (Debian bookworm stock kernel)
Saved state before this branch: tag `bookworm-5.15-vm-verified`; built outputs in
work/artifacts/bookworm-5.15-vm-verified/ (SHA256SUMS, SOURCE_COMMIT); VM disk work/vm/disk-5.15-verified.qcow2.

Build target: Debian's own linux-headers-6.1.0-59-amd64 (build/Dockerfile.debian-headers). Pass
/lib/modules/<kver>/build so OFED configure finds the split -common source dir (as DKMS does).
Patches: pre-configure/0008 (compat), backports/0305 (core/ipoib/block), 0306 (mlx4).
From pristine: 6.1.0-59 → 27 modules, 0 errors; 5.15.227 regression → 27 modules, 0 errors.

VM (fresh disk-61.qcow2, Debian 12 + linux-image-amd64 6.1.0-59, cloud kernel purged):
mlnx-ofed-kernel-dkms ...bookworm61 builds via DKMS on the node; after reboot mlx_compat, ib_core,
mlx4_core/en/ib, ib_ipoib, rdma_cm, ib_umad, rdma_ucm load from updates/dkms (srcversion matches),
no unknown-symbol errors. Installer stopped at rshim-dkms, so MFT/knem/userspace not installed yet.

Other DKMS packages on 6.1 (first-pass errors): knem OK; kernel-mft 1 (pci_unmap_single);
rshim 3 (termios helpers); iser 1; srp 3+; isert 249 (iscsi_cmd/iscsi_conn renamed); mlnx-nvme 41+.
DKMS modules are unsigned: fine without Secure Boot; with Secure Boot they need a MOK-enrolled key.

## 2026-12-19: complete install on stock 6.1, one-step build
- kernel-mft, rshim, iser, isert, srp ported (patches/<pkg>-<ver>/); mlnx-ofed-kernel pre-configure/0009
  adds the configure checks they use. NVMe-oF left unported and disabled by default (installer 0003).
- installer 0004: UPSTREAM_LIBS by default; bundle distro file = skip-distro-check.
- build.sh: stock debian10 tgz → out/*.iso + *.tgz (docker only, ~4.5 min).
- Fresh Debian 12 VM, stock 6.1.0-59-amd64, gcc/make/dkms only: mount -o ro,loop the ISO,
  ./mlnxofedinstall --force → passed. 7 DKMS packages built on the node; after reboot mlx4 stack,
  ipoib, iser, isert, srp, knem, mst_pci load from updates/dkms; mst start works; libmlx4 (rdma-core).

## 2026-12-19: outputs match the node procedure
- build.sh reads inputs/ (OFED debian10 tgz + stock MFT 4.15.1-9 tgz + optional vendor firmware deb) and
  writes out/: MFT tgz (stock, kernel-mft-dkms swapped, same file name since install.sh looks it up by
  name), OFED ISO, firmware deb passthrough, SHA256SUMS.
- Fresh stock-6.1 VM, node procedure as written: MFT ./install.sh ok (kernel-mft-dkms built by DKMS),
  mount ISO + mlnxofedinstall --force ok, reboot: mlx4 stack from updates/dkms, 7 DKMS packages, mst start ok.

## 2026-12-19: comparison with the reference driver (OFED 4.9-3.1.5.0 on Ubuntu 20.04, 5.4)
Sources: linux.mellanox.com/public/repo/mlnx_ofed/4.9-3.1.5.0/SRPMS. Built mlx4 stack four ways
(compare/Dockerfile.focal = ubuntu:20.04 + linux-headers 5.4.0-216-generic, gcc 9.4):
A 4.9-3.1.5.0 on Focal 5.4 | B 4.9-7.1.0.0 on Focal 5.4 | C B + our patches on Focal 5.4 | D C on Debian 6.1.

- A→B (NVIDIA's own changes): mlx4_core/en/ib: one fix (map_clock_to_user only if FW reports it) + version
  strings. IPoIB: ethtool supported_coalesce_params, client add() returns int. RDMA core: upstream bug fixes
  (ucma xarray/refcount rewrite, cma, cm, client add error handling). openibd: one extra unload entry.
- B→C (our patches, same kernel): objdump per object (compare/objcmp.sh): 115/130 identical; the rest only
  differ in data/string offsets, register allocation, block layout; the source changes behind them are
  memcpy→eth_hw_addr_set, dev_addr[0]=x→dev_addr_mod, "Fall through"→fallthrough. No logic change.
- A vs D: module parameters of mlx4_core/en/ib, ib_ipoib, ib_core, ib_uverbs, rdma_cm identical (89 lines,
  names/types/descriptions). 32 of 258 HAVE_* switches differ; most are kernel signature changes. Real gaps on 6.1:
  1. VXLAN offload: ndo_udp_tunnel_add is gone (5.9+) and OFED 4.9 has no udp_tunnel_nic path, so the VXLAN
     UDP port is never programmed: no inner csum/RSS, no hw_enc_features (VXLAN TSO). Focal has it (DMFS is the
     default steering, so tunnel_offload_mode=vxlan). Matters for VXLAN overlays.
  2. ethtool -C: mlx4_en_ethtool_ops lacks supported_coalesce_params; 5.7+ ethtool core rejects set_coalesce.
     Defaults (adaptive moderation) unaffected.
  3. devlink params (internal_err_reset, max_macs, region_snapshot_enable, ...) not registered: tied to
     devlink_params_publish, removed upstream. Module params still work.
  4. irq_to_desc not exported: NAPI uses the packet-count re-arm fallback instead of the IRQ affinity check.
- Userspace: Focal default is MLNX_LIBS (libibverbs/libmlx4 41mlnx1) unless --upstream-libs; ours is rdma-core.

Field check (reference system, 2026-12-19): VXLAN devices over bond0 (mlx4_en slaves), but
ethtool -k on the slaves shows tx-udp_tnl-segmentation "off [fixed]". mlx4_en adds GSO_UDP_TUNNEL to
hw_features only when tunnel_offload_mode == VXLAN (en_netdev.c init_netdev), so Focal never had VXLAN
offload on these cards (steering falls back to B0, or the firmware lacks the VXLAN offload flag).
Gap 1 therefore changes nothing vs Focal. log_num_mgm_entry_size=-10 is the driver default.
Field check 2: ethtool -c on the bond0 mlx4_en slaves matches the driver defaults (adaptive rx on,
rx 16us/44, tx 16us/16, rate 400000/450000, usecs-low/high 0/128): nobody tunes coalescing, so gap 2
(ethtool -C rejected on 6.1) doesn't affect the system. None of the four gaps apply.
(Later found: gap 2 was worse than listed, netdev registration failed outright; fixed by 0307.)

## 2026-12-19: kernel version pin
Tested kernel: Debian bookworm-security linux 6.1.195-1 (ABI 6.1.0-59-amd64). Debian 6.1.192-2 (ABI 6.1.0-56,
from snapshot.debian.org) FAILS: its headers flip HAVE_BLK_MQ_RDMA_MAP_QUEUES_MAP on, which selects the other
branch of block/blk-mq-rdma.c ("return blk_mq_map_queues(map)", void since 6.1); 0305 only fixed the
set->map[0] branch. Lesson: Debian 6.1 point releases can flip configure checks; pin the tested kernel.

## 2026-12-19: target kernel is 6.1.195-1 only
Backport 0308 (blk-mq-rdma fix for Debian 6.1.192-2) was dropped: on 6.1.195-1 (6.1.0-59)
HAVE_BLK_MQ_RDMA_MAP_QUEUES_MAP is undefined, so the code it changes is never compiled. 6.1.192-2 is
not a target. Restore it from commit 6b224a9 if an older 6.1 ever has to be supported.
