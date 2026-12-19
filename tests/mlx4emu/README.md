# mlx4emu: emulated ConnectX-3 Pro

mlx4emu is a QEMU device model of a ConnectX-3 Pro card (PCI ID 15b3:1007).
The test suite uses it because no real card is available.
The real mlx4 driver operates the emulated card without changes.

## What the emulator does

- It gives the firmware commands that the driver uses to start the card.
- It has two Ethernet ports. Each port connects to a QEMU network.
- It sends and receives packets. It does the checksum, VLAN and TSO functions in software.
- It sends a link event when a port goes up or down.
- It shows two RoCE ports to mlx4_ib.
- It has SR-IOV. It can make up to 7 virtual functions (PCI ID 15b3:1004).

## What the emulator does not do

- It does not give the real speed or the real timing of a card.
- It does not have the firmware of a real card. Firmware settings such as `STEER_FORCE_VLAN` have no effect.
- It does not do some functions that the tests do not use, for example BlueFlame and A0 steering.

If the driver uses a function that the emulator does not have, the emulator writes a line with `MLX4EMU-UNIMPL`.
Then the test run fails. Thus a missing function cannot give a false pass.

## Build the emulator

1. Build the container image:

        docker build -t mlx4emu-qemu -f tests/Dockerfile.qemu tests

2. Put the QEMU 11.1.3 source archive in `work/qemu/`.
3. Build QEMU with the emulated card:

        tests/mlx4emu/build-qemu.sh

The result is `work/qemu/qemu-11.1.3/build/qemu-system-x86_64`.

## Start a virtual machine with the card

Use `tests/run.sh` for the tests. To start a virtual machine manually, use `run-vm.sh`:

    tests/mlx4emu/run-vm.sh <disk> <ssh-port> <log-dir>

These environment variables change the emulator:

| Variable | Function |
|---|---|
| `MLX4EMU_TRACE=1` | Write each firmware command to the log. |
| `MLX4EMU_TRACE=2` | Also write each packet to the log. |
| `PEER=1` | Add the peer network interface. |
| `MEM` | Memory of the virtual machine. |

The card has the property `sriov-vfs`. It sets the maximum number of virtual functions. The default is 7. The value 0 removes SR-IOV.

## Source files

- `mlx4emu.h`: the data structures and the constants.
- `mlx4emu.c`: the PCI device, the registers, the doorbells, the event queues and the link state.
- `mlx4emu_cmd.c`: the firmware commands.
- `mlx4emu_eth.c`: the transmit and receive functions.
- `mlx4emu_sriov.c`: the virtual functions and the communication between the PF and the VFs.
- `build-qemu.sh`: builds QEMU with these files.
- `run-vm.sh`: starts a virtual machine with the card.
