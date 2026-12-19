#!/bin/bash
#
# build-qemu.sh - build QEMU 11.1.3 with the mlx4-cx3pro device model.
#
# Runs inside the mlx4emu-qemu container image. The device sources in this
# directory are copied into hw/net/mlx4emu of the QEMU tree on every build,
# and every .c file is added to the hw/net meson list.
#
# Usage: build-qemu.sh WORKDIR
#   WORKDIR holds qemu-11.1.3.tar.xz; the tree is unpacked next to it.

set -euo pipefail

readonly QEMU_VERSION="11.1.3"
DEVICE_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
readonly DEVICE_DIR
readonly MESON_PREFIX="system_ss.add(when: 'CONFIG_PCI', if_true: files("

usage() {
    echo "usage: $(basename "$0") WORKDIR" >&2
    exit 2
}

# Unpack the QEMU source tarball once.
unpack_source() {
    local work_dir="$1"
    local source_dir="$2"

    if [[ -d "${source_dir}" ]]; then
        return
    fi
    tar -xJf "${work_dir}/qemu-${QEMU_VERSION}.tar.xz" -C "${work_dir}"
}

# Print the device .c files as a meson file list: 'mlx4emu/a.c','mlx4emu/b.c'
device_file_list() {
    local file
    local list=()

    for file in "${DEVICE_DIR}"/*.c; do
        list+=("'mlx4emu/$(basename "${file}")'")
    done
    local IFS=","
    echo "${list[*]}"
}

# Copy the device sources into the tree and keep the meson list in sync.
install_device_sources() {
    local source_dir="$1"
    local meson_file="${source_dir}/hw/net/meson.build"
    local meson_line

    mkdir -p "${source_dir}/hw/net/mlx4emu"
    cp "${DEVICE_DIR}"/*.c "${DEVICE_DIR}"/*.h "${source_dir}/hw/net/mlx4emu/"

    meson_line="${MESON_PREFIX}$(device_file_list)))"
    if grep -qxF "${meson_line}" "${meson_file}"; then
        return
    fi
    if grep -qF "${MESON_PREFIX}'mlx4emu/" "${meson_file}"; then
        grep -vF "${MESON_PREFIX}'mlx4emu/" "${meson_file}" >"${meson_file}.new"
        mv "${meson_file}.new" "${meson_file}"
    fi
    echo "${meson_line}" >>"${meson_file}"
}

# Configure the build directory once (x86_64 system emulator only).
configure_build() {
    local source_dir="$1"
    local build_dir="${source_dir}/build"
    local configure_args=(
        --target-list=x86_64-softmmu
        --enable-kvm
        --enable-slirp
        --disable-docs
        --disable-werror
        --disable-gtk
        --disable-sdl
        --disable-vnc
        --disable-spice
        --disable-opengl
        --disable-xen
        --disable-tools
        --disable-guest-agent
    )

    mkdir -p "${build_dir}"
    if [[ -f "${build_dir}/build.ninja" ]]; then
        return
    fi
    if ! (cd "${build_dir}" && ../configure "${configure_args[@]}" >configure.log 2>&1); then
        tail -30 "${build_dir}/configure.log"
        exit 1
    fi
}

# Build the emulator; on failure print the compiler errors.
build_emulator() {
    local build_dir="$1/build"

    if ! (cd "${build_dir}" && ninja qemu-system-x86_64 >ninja.log 2>&1); then
        grep -E 'error|Error' "${build_dir}/ninja.log" | head -40
        tail -20 "${build_dir}/ninja.log"
        exit 1
    fi
    echo "built ${build_dir}/qemu-system-x86_64"
}

main() {
    if [[ $# -ne 1 ]]; then
        usage
    fi
    local work_dir="$1"
    local source_dir="${work_dir}/qemu-${QEMU_VERSION}"

    unpack_source "${work_dir}" "${source_dir}"
    install_device_sources "${source_dir}"
    configure_build "${source_dir}"
    build_emulator "${source_dir}"
}

main "$@"
