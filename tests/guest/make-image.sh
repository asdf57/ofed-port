#!/bin/bash
#
# make-image.sh: build the reusable guest base image work/tests/base.qcow2.
#
# The image is an overlay on work/vm/debian-12-genericcloud-amd64.qcow2 (that file is not changed).
# It has the user lab with a dedicated SSH key (work/tests/id_ed25519), only the kernel
# 6.1.0-59-amd64 (6.1.195-1), the DKMS tool chain, rdma-core, bond0 over eno1 + eno1d1 from ifupdown,
# mgmt0 from systemd-networkd and a serial console. See guest/provision.sh.
#
# Usage: tests/guest/make-image.sh [--force] [--bond-mode MODE] [--qemu container|host]
#   --force           build again (this also removes the OFED install caches)
#   --bond-mode MODE  bond-mode of bond0 (default active-backup)
set -euo pipefail
# The VM_* variables are inputs of lib/vm.sh:
# shellcheck disable=SC2034

# shellcheck source=../lib/common.sh
source "$(dirname "$0")/../lib/common.sh"
# shellcheck source=../lib/vm.sh
source "$LIB_DIR/vm.sh"

BOND_MODE=${BOND_MODE:-active-backup}
FORCE=0
SOURCE_IMAGE=$REPO_DIR/work/vm/debian-12-genericcloud-amd64.qcow2
BASE_IMAGE=$WORK_DIR/base.qcow2
TEMP_IMAGE=$WORK_DIR/base.qcow2.tmp

# parse_args ARGUMENTS...
parse_args() {
    while [ $# -gt 0 ]; do
        case $1 in
            --force) FORCE=1 ;;
            --bond-mode)
                BOND_MODE=$2
                shift
                ;;
            --qemu)
                QEMU_MODE=$2
                shift
                ;;
            -h | --help)
                sed -n '2,/^set -euo/p' "$0" | sed '$d; s/^# \{0,1\}//'
                exit 0
                ;;
            *)
                die "unknown option $1"
                ;;
        esac
        shift
    done
}

# write_seed_iso: cloud-init NoCloud seed with the user lab and the SSH key.
write_seed_iso() {
    mkdir -p "$RUN_DIR/seed"
    cat >"$RUN_DIR/seed/meta-data" <<EOF
instance-id: testvm-$(date +%s)
local-hostname: testvm
EOF
    cat >"$RUN_DIR/seed/user-data" <<EOF
#cloud-config
hostname: testvm
users:
  - name: lab
    sudo: ALL=(ALL) NOPASSWD:ALL
    shell: /bin/bash
    lock_passwd: true
    ssh_authorized_keys:
      - $(cat "$VM_KEY.pub")
ssh_pwauth: false
package_update: false
package_upgrade: false
growpart:
  mode: auto
  devices: ['/']
EOF
    genisoimage -quiet \
        -output "$RUN_DIR/seed.iso" \
        -volid cidata \
        -joliet \
        -rock \
        "$RUN_DIR/seed/user-data" \
        "$RUN_DIR/seed/meta-data"
}

# run_stage STAGE: copy provision.sh into the guest and run one stage; the log is $RUN_DIR/STAGE.log.
run_stage() {
    local stage=$1
    local environment=(
        "KVER=$KVER"
        "KPKGVER=$KPKGVER"
        "BOND_MODE=$BOND_MODE"
        "MAC_MGMT=$MAC_MGMT"
        "MAC_NOCARD1=$MAC_NOCARD1"
    )
    log "$stage (log: $RUN_DIR/$stage.log)"
    guest_copy "$TESTS_DIR/guest/provision.sh" /tmp/provision.sh
    if ! g sudo "${environment[@]}" bash /tmp/provision.sh "$stage" >"$RUN_DIR/$stage.log" 2>&1; then
        tail -40 "$RUN_DIR/$stage.log"
        die "$stage failed"
    fi
}

main() {
    parse_args "$@"
    if [ ! -f "$SOURCE_IMAGE" ]; then
        die "missing $SOURCE_IMAGE"
    fi
    if [ -f "$BASE_IMAGE" ] && [ "$FORCE" = 0 ]; then
        die "$BASE_IMAGE exists (use --force to build it again)"
    fi
    mkdir -p "$WORK_DIR"
    if [ ! -f "$VM_KEY" ]; then
        ssh-keygen -q -t ed25519 -N '' -C testvm -f "$VM_KEY"
    fi

    vm_lock
    RUN_DIR=$WORK_DIR/image-build
    rm -rf "$RUN_DIR"
    mkdir -p "$RUN_DIR"
    rm -f "$BASE_IMAGE" "$TEMP_IMAGE" "$WORK_DIR"/ofed-*.qcow2 "$WORK_DIR"/ofed-*.qcow2.stamp
    # The backing path is relative to the new image: it works on the host and in the container (/r).
    qemu-img create -q -f qcow2 -F qcow2 \
        -b ../vm/debian-12-genericcloud-amd64.qcow2 \
        "$TEMP_IMAGE" 12G
    write_seed_iso

    QEMU_MODE=${QEMU_MODE:-$(qemu_mode_default)}
    VM_DISK=$TEMP_IMAGE
    VM_TOPO=mgmt
    VM_EXTRA=(-drive "file=$(to_vm_path "$RUN_DIR/seed.iso"),if=virtio,format=raw,readonly=on")
    trap vm_stop EXIT
    vm_start
    if ! wait_ssh 600; then
        die "first boot: no SSH (see $RUN_DIR/serial.log)"
    fi
    run_stage stage1
    log "reboot into $KVER"
    if ! guest_reboot 600; then
        die "reboot after stage1 failed (see $RUN_DIR/serial.log)"
    fi
    run_stage stage2
    vm_stop
    trap - EXIT

    mv "$TEMP_IMAGE" "$BASE_IMAGE"
    qemu-img info "$BASE_IMAGE" | sed -n '1,6p'
    log "built $BASE_IMAGE"
}

main "$@"
