#!/bin/bash
#
# Configure a kernel.org tree like a generic Debian amd64 kernel (sufficient
# for the OFED compat detection) and run modules_prepare.
#
# Usage:
#   prep-kernel.sh <kernel-src-dir>
#
# Outputs (in the tree):
#   .config and the files that out-of-tree module builds need
#

set -euo pipefail

kernel_dir=$1

config_changes=(
    --enable MODULES
    --enable MODVERSIONS
    --enable PCI
    --enable PCI_IOV
    --enable PCI_MSI
    --module INFINIBAND
    --module INFINIBAND_USER_MAD
    --module INFINIBAND_USER_ACCESS
    --enable INFINIBAND_ADDR_TRANS
    --module INFINIBAND_IPOIB
    --enable INFINIBAND_ON_DEMAND_PAGING
    --module MLX4_CORE
    --module MLX4_EN
    --module MLX4_INFINIBAND
    --enable MLX4_EN_DCB
    --module MLX5_CORE
    --enable MLX5_CORE_EN
    --module MLX5_INFINIBAND
    --enable MLX5_ESWITCH
    --enable NET_SWITCHDEV
    --enable NET_DEVLINK
    --enable DCB
    --module VXLAN
    --module GENEVE
    --enable NET_CLS_ACT
    --module NET_CLS_FLOWER
    --module NET_ACT_GACT
    --enable RFS_ACCEL
    --module BONDING
    --module MACVLAN
    --module IPVLAN
    --module VLAN_8021Q
    --enable PTP_1588_CLOCK
    --module NVME_CORE
    --module BLK_DEV_NVME
    --module NVME_FABRICS
    --module NVME_RDMA
    --module NVME_TARGET
    --module NVME_TARGET_RDMA
    --module SUNRPC_XPRT_RDMA
    --module NFS_FS
    --module SCSI_ISCSI_ATTRS
    --module ISCSI_TCP
    --module TARGET_CORE
    --module CONFIGFS_FS
    --enable NUMA
    --enable HUGETLBFS
    --enable DEBUG_INFO
    --enable DEBUG_INFO_DWARF_TOOLCHAIN_DEFAULT
    --disable DEBUG_INFO_NONE
    --disable DEBUG_INFO_BTF
    --disable SYSTEM_TRUSTED_KEYRING
    --disable MODULE_SIG
)

cd "$kernel_dir"
make -s defconfig
./scripts/config "${config_changes[@]}"
make -s olddefconfig
make -s -j"$(nproc)" modules_prepare
echo "prepared $(make -s kernelversion)"
