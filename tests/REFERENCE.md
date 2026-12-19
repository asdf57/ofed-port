# Test suite reference

This file gives the details of the test suite. For the procedures, refer to [README.md](README.md).

## Files

- `run.sh`: starts a virtual machine, runs the tests and writes the results.
- `guest/make-image.sh`: builds the guest image `work/tests/base.qcow2`.
- `guest/provision.sh`: configures the guest during the image build.
- `cases/T01` to `cases/T11`: the tests. Each test is one script.
- `lib/common.sh`: functions for SSH, reboot, QMP, results and the kernel log check.
- `lib/vm.sh`: starts QEMU and sets the network.
- `lib/checks.sh`: the network checks of T05. Other tests use them again.
- `lib/guest-lib.sh`: functions for the scripts that run in the guest.
- `lib/qmp.py`: a small QMP client. It sets the link of a card port up or down.
- `lib/dmesg-allow.txt`: kernel log lines that do not make a check fail.
- `lib/node-mlx4_core.conf`: the mlx4_core module options of the node.

## Guest image

The image starts from `work/vm/debian-12-genericcloud-amd64.qcow2`. The script does not change that file.

The image has:

- The user `lab`. The SSH key is `work/tests/id_ed25519`.
- One kernel: 6.1.0-59-amd64 (package 6.1.195-1), on hold. The script removes the cloud kernel.
- The build tools, ifupdown, ethtool, rdma-core, ibverbs-providers (libmlx4) and the RDMA tools.
- A serial console and a persistent journal.
- No automatic updates.

The cloud image uses netplan. The node uses ifupdown. Thus the script changes the network configuration:

- The management interface `mgmt0` gets its address with DHCP. SSH uses this interface.
  Thus SSH operates also if bond0 fails.
- `networking.service` (ifupdown) starts bond0, as on the node.
- bond0 has the address 192.168.77.10/24. Its slaves are eno1 and eno1d1. The mode is active-backup.

## Network layout

- The card is on its own PCIe root port. An SMBIOS onboard-device record gives the names eno1 and eno1d1.
- The two card ports connect to one QEMU hub.
- A peer interface also connects to this hub. The tests move it into the namespace `peer` with the address 192.168.77.1/24.
- Thus traffic from bond0 to 192.168.77.1 goes through the emulated card.
- The tests set a card port down or up with QMP (`set_link`).
- With `--no-card`, two virtio interfaces replace the card. Use this mode to test the suite itself.

QEMU runs in the `mlx4emu-qemu` container. The virtual machine has 2 CPUs and 2048 MiB of memory.
The lock file `work/tests/vm.lock` lets only one virtual machine operate at a time.

## OFED installation

With `--driver ofed`, `run.sh` does the steps of the node installation procedure in the guest:

1. Extract the MFT archive and run `./install.sh`.
2. Mount the ISO and run `./mlnxofedinstall --force --without-srptools`.
   To use other arguments, use `--install-args`.
3. Record bond0 and send a ping through bond0. T01 checks that the installation did not stop the network.
4. Run `update-initramfs -u`.
5. Reboot.

`run.sh` keeps the installed guest disk. It installs again if the ISO, the MFT archive or the base image changes.

## Kernel log check

A kernel log line makes the check fail if it contains one of these items:

- `WARNING:`, `BUG:`, `Oops`, `Call Trace`, `unknown symbol`, `general protection`, `kernel panic`,
  `refcount_t:` or `list corruption`.
- `mlx4`, `mlx_compat`, `ib_core`, `rdma` or `bond0`, together with `fail`, `error`, `invalid`, `unable`,
  `illegal`, `legal range`, `unknown parameter` or `bad value`.

To accept a line, add a regular expression to `lib/dmesg-allow.txt`.
To accept a line in one test only, add it to the `dmesg-allow.txt` file of that test.

## Logs of a run

Each run writes its logs to `work/tests/runs/<date>-<driver>/`:

- `run.log`: the results.
- `serial.log`: the serial console of the guest.
- `qemu.stderr`: the emulator log.
- `dmesg.txt`, `journal.txt`: the kernel log and the journal.
- `<test>/`: the results and the kernel log of one test.
- `install/`: the installation logs, if the installation ran.

## Write a check

A test is a bash script on the host. Each check sends a script to the guest. The guest runs it as root.
The check passes if the script exits with 0. Example:

    gcheck "eno1 has carrier" <<'EOF'
    expect_eq "$(sysfs_net eno1 carrier)" 1 "eno1 carrier"
    EOF

To give a value to the guest script, add `NAME=VALUE` after the check name.

## Environment variables

| Variable | Function |
|---|---|
| `VM_MEM` | Memory of the virtual machine in MiB. |
| `CASE_TIMEOUT` | Maximum time of one test in seconds. The default is 1800. |
| `EMU_FAIL_RE` | The emulator log lines that make the run fail. |
| `MLX4EMU_PROPS` | More properties for the emulated card. |
| `RDMA_DATAPATH` | Set to 1 to send RDMA traffic in T09. |
