# Test suite with an emulated ConnectX-3 Pro

This suite tests the mlx4 driver without a real card.
A QEMU device model emulates a ConnectX-3 Pro card.
The suite starts a Debian 12 virtual machine with the kernel 6.1.0-59-amd64.
The real driver then operates the emulated card.

The suite tests two drivers:

- The kernel mlx4 driver. This driver operates correctly on real cards.
  If a test fails with this driver, the emulator has a problem.
- The OFED 4.9 driver from the ISO of this repository.

The details are in [REFERENCE.md](REFERENCE.md) and [mlx4emu/README.md](mlx4emu/README.md).

## Prepare the suite

Do these steps one time.

1. Make sure that Docker and KVM (`/dev/kvm`) are available.
2. Build QEMU with the emulated card:

        docker build -t mlx4emu-qemu -f tests/Dockerfile.qemu tests
        tests/mlx4emu/build-qemu.sh

3. Build the guest image. This step takes approximately 3 minutes:

        tests/guest/make-image.sh

4. Build the OFED ISO (`./build.sh`). The suite uses the files in `out/`.

## Run the suite

1. Test the kernel driver first:

        tests/run.sh --driver intree

2. Test the OFED driver:

        tests/run.sh --driver ofed

   The first run installs the ISO. This step takes approximately 10 minutes.
   The next runs use the installed copy again.
3. Read the result. The last lines show the number of passed and failed checks.

Some other examples:

| Command | Result |
|---|---|
| `tests/run.sh --cases 'T05*'` | Run only test T05. |
| `tests/run.sh --driver ofed --reinstall` | Install the ISO again. |
| `tests/run.sh --driver ofed --install-args '--force'` | Install with other installer arguments. |
| `tests/run.sh --driver ofed --iso <file>` | Test a different ISO. |
| `tests/run.sh --keep` | Keep the virtual machine on after the tests. |

Only one virtual machine operates at a time. A second run waits for the first run.

## Read the results

- `ok` means that the check passed.
- `not ok` means that the check failed. The lines that start with `#` show the cause.
- `# TODO` marks a known limit. It does not make the run fail.
- Exit status 0 means that all checks passed.

The suite also does these checks:

- After each test, it examines the kernel log for warnings and errors.
- At the end, it examines the emulator log.
  If the driver used a function that the emulator does not have, the run fails.

The logs of each run are in `work/tests/runs/<date>-<driver>/`.

## Tests

| Test | What it checks |
|---|---|
| T01 install | The OFED installation and the DKMS build. Only for `--driver ofed`. |
| T02 probe | The driver finds and starts the card. |
| T03 netdevs | The network interfaces eno1 and eno1d1 exist. |
| T04 ethtool | The ethtool settings. |
| T05 node network | bond0 operates with eno1 and eno1d1. Ping goes through the card. |
| T06 failover | bond0 continues to operate when one port goes down. |
| T07 VXLAN | A VXLAN overlay operates on bond0. |
| T08 lifecycle | The network operates after a module reload, an openibd restart and a reboot. |
| T09 RDMA | The RoCE device of the card has 1 port when eno1 and eno1d1 are in bond0, and 2 ports when they are not. rdma-core can change the name mlx4_0, for example to roceo1. |
| T10 SR-IOV | The virtual functions operate with the node module options. |
| T11 module params | The driver accepts all the node module options. |

## Known results

- The kernel mlx4 driver does not accept `log_num_mgm_entry_size=-10`.
  It accepts only -7 to 0 or 7 to 12. The value -10 is the OFED 4.9 default.
  Thus T10 and T11 do not use this option with `--driver intree`.
- An ISO without patch 0307 fails T03 and T05. eno1 and eno1d1 do not exist, and bond0 has no slaves.
  This is the failure that the suite must find.
