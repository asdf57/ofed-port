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
for production. Real candidates: 5.15 (Ubuntu 22.04 kernel lineage) and 6.1 (bookworm stock, LTS).
5.4/5.10 trial builds are kept only as a baseline.

## Experiments
- build/Dockerfile: bookworm toolchain (gcc 12) used for all trial builds.
