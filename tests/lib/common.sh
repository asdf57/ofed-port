# shellcheck shell=bash
#
# common.sh: host-side helpers for the mlx4 emulator test suite.
#
# Sourced by run.sh, guest/make-image.sh and every case. Provides:
#   - paths and topology constants
#   - guest access over SSH (g, guest_run, guest_copy, wait_ssh, guest_reboot)
#   - QMP access (qmp, set_link)
#   - TAP output helpers (tap_ok, tap_fail, gcheck, ...)
#   - the kernel log scanner (dmesg_scan, dmesg_since)

# The constants are used by the scripts that source this file:
# shellcheck disable=SC2034

LIB_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
TESTS_DIR=$(dirname "$LIB_DIR")
REPO_DIR=$(dirname "$TESTS_DIR")
WORK_DIR=${WORK_DIR:-$REPO_DIR/work/tests}
VM_KEY=${VM_KEY:-$WORK_DIR/id_ed25519}
VM_LOCK=${VM_LOCK:-$WORK_DIR/vm.lock}
KVER=${KVER:-6.1.0-59-amd64}
KPKGVER=${KPKGVER:-6.1.195-1}

# Where run.sh installs lib/guest-lib.sh inside the guest.
GUEST_LIB=/usr/local/lib/mlx4test/guest-lib.sh

# Fixed MAC and IP addresses of the test topology (see lib/vm.sh).
MAC_MGMT=52:54:00:12:34:56
MAC_PEER=52:54:00:77:00:01
MAC_NOCARD0=52:54:00:77:00:11
MAC_NOCARD1=52:54:00:77:00:12
BOND_IP=192.168.77.10
PEER_IP=192.168.77.1

SSH_OPTS=(
    -i "$VM_KEY"
    -o StrictHostKeyChecking=no
    -o UserKnownHostsFile=/dev/null
    -o LogLevel=ERROR
    -o ConnectTimeout=5
    -o ServerAliveInterval=5
    -o ServerAliveCountMax=6
    -o BatchMode=yes
)

# log MESSAGE: timestamped message on stderr.
log() {
    echo "[$(date +%T)] $*" >&2
}

# die MESSAGE: log and exit with status 2 (harness error, not a test failure).
die() {
    log "FATAL: $*"
    exit 2
}

# ---------------------------------------------------------------- guest access

# g COMMAND...: run a command line in the guest as user lab.
g() {
    ssh "${SSH_OPTS[@]}" -p "${VM_SSH_PORT:?}" lab@127.0.0.1 "$@"
}

# guest_preamble [NAME=VALUE...]: the lines guest_run puts before every guest script.
guest_preamble() {
    local assignment
    echo "set -o pipefail"
    for assignment in \
        "MAC_PEER=$MAC_PEER" \
        "BOND_IP=$BOND_IP" \
        "PEER_IP=$PEER_IP" \
        "KVER=$KVER" \
        "DRIVER=${DRIVER:-}" \
        "NO_CARD=${NO_CARD:-0}" \
        "$@"; do
        printf 'export %q\n' "$assignment"
    done
    echo "if [ -r $GUEST_LIB ]; then"
    echo "    source $GUEST_LIB"
    echo "fi"
}

# guest_run [NAME=VALUE...] < SCRIPT: run a bash script from stdin in the guest as root.
# The variables are exported to the script, and lib/guest-lib.sh is sourced first.
guest_run() {
    {
        guest_preamble "$@"
        cat
    } | ssh "${SSH_OPTS[@]}" -p "${VM_SSH_PORT:?}" lab@127.0.0.1 'sudo bash -s'
}

# guest_copy SOURCE... DESTINATION: copy host files into the guest (as user lab).
guest_copy() {
    local count=$#
    local destination=${!count}
    scp -q "${SSH_OPTS[@]}" -P "${VM_SSH_PORT:?}" "${@:1:count-1}" "lab@127.0.0.1:$destination"
}

# install_guest_lib: copy lib/guest-lib.sh to $GUEST_LIB in the guest.
install_guest_lib() {
    guest_copy "$LIB_DIR/guest-lib.sh" /tmp/guest-lib.sh
    g "sudo install -D -m 644 /tmp/guest-lib.sh $GUEST_LIB"
}

# wait_ssh [TIMEOUT_SECONDS]: wait until the guest answers on SSH.
wait_ssh() {
    local timeout=${1:-300}
    local deadline=$((SECONDS + timeout))
    while ((SECONDS < deadline)); do
        if g true 2>/dev/null; then
            return 0
        fi
        if [ -n "${VM_ALIVE_CHECK:-}" ] && ! "$VM_ALIVE_CHECK"; then
            log "VM died while waiting for SSH"
            return 1
        fi
        sleep 3
    done
    log "SSH not up after ${timeout}s"
    return 1
}

# wait_ssh_down [TIMEOUT_SECONDS]: wait until the guest stops answering (around a reboot).
wait_ssh_down() {
    local deadline=$((SECONDS + ${1:-120}))
    while ((SECONDS < deadline)); do
        if ! g true 2>/dev/null; then
            return 0
        fi
        sleep 2
    done
    return 1
}

# guest_boot_id: the kernel boot id of the guest.
guest_boot_id() {
    g cat /proc/sys/kernel/random/boot_id
}

# guest_reboot [SSH_TIMEOUT]: reboot the guest and wait until SSH is back with a new boot id.
guest_reboot() {
    local old_boot_id new_boot_id
    old_boot_id=$(guest_boot_id)
    # The SSH session dies with the reboot, so its exit status means nothing.
    g 'sudo systemctl reboot' >/dev/null 2>&1 || true
    if ! wait_ssh_down 180; then
        log "guest did not go down"
        return 1
    fi
    if ! wait_ssh "${1:-300}"; then
        return 1
    fi
    new_boot_id=$(guest_boot_id)
    if [ "$old_boot_id" = "$new_boot_id" ]; then
        log "boot id unchanged after reboot"
        return 1
    fi
}

# guest_epoch: current time of the guest in seconds since the epoch.
guest_epoch() {
    g date +%s
}

# card_bdf: PCI address of the ConnectX-3 Pro PF in the guest (empty if none).
card_bdf() {
    g "lspci -D -n -d 15b3:1007" | awk 'NR == 1 { print $1 }'
}

# ---------------------------------------------------------------- QMP

# qmp COMMAND [JSON_ARGUMENTS]: send a QMP command; the exchange is logged to $RUN_DIR/qmp.log.
qmp() {
    python3 "$LIB_DIR/qmp.py" "${QMP_SOCK:?}" "$@" 2>>"${RUN_DIR:-/tmp}/qmp.log"
}

# set_link NETDEV on|off: change the link state of a card port backend (p0 = eno1, p1 = eno1d1).
set_link() {
    local netdev=$1
    local state=$2
    local up=true
    if [ "$state" = off ]; then
        up=false
    fi
    qmp set_link "{\"name\":\"$netdev\",\"up\":$up}" >/dev/null
}

# ---------------------------------------------------------------- TAP

TAP_N=0
TAP_FAIL=0
TAP_TODO=""

# tap_ok DESCRIPTION
tap_ok() {
    TAP_N=$((TAP_N + 1))
    echo "ok $TAP_N - $1${TAP_TODO:+ # TODO $TAP_TODO}"
}

# tap_fail DESCRIPTION [DIAGNOSTIC]: a failed check; DIAGNOSTIC is printed as "#" lines.
tap_fail() {
    TAP_N=$((TAP_N + 1))
    echo "not ok $TAP_N - $1${TAP_TODO:+ # TODO $TAP_TODO}"
    if [ -z "$TAP_TODO" ]; then
        TAP_FAIL=$((TAP_FAIL + 1))
    fi
    if [ -n "${2:-}" ]; then
        printf '%s\n' "$2" | tail -n "${TAP_DIAG_LINES:-40}" | sed 's/^/#   /'
    fi
}

# tap_skip DESCRIPTION REASON
tap_skip() {
    TAP_N=$((TAP_N + 1))
    echo "ok $TAP_N - $1 # SKIP ${2:-}"
}

# tap_diag TEXT: print TEXT as TAP comment lines.
tap_diag() {
    printf '%s\n' "$*" | sed 's/^/# /'
}

# skip_all REASON: the whole case does not apply.
skip_all() {
    echo "1..0 # SKIP $1"
    exit 0
}

# tap_done: print the plan and exit 0 if no check failed.
tap_done() {
    echo "1..$TAP_N"
    if [ "$TAP_FAIL" -eq 0 ]; then
        exit 0
    fi
    exit 1
}

# bail DESCRIPTION [DIAGNOSTIC]: a precondition failed; later checks would only be noise.
bail() {
    tap_fail "$1" "${2:-}"
    echo "1..$TAP_N"
    exit 1
}

# hcheck DESCRIPTION COMMAND...: a host-side command must succeed.
hcheck() {
    local description=$1
    shift
    local output
    if output=$("$@" 2>&1); then
        tap_ok "$description"
        return 0
    fi
    tap_fail "$description" "$output"
    return 1
}

# gcheck DESCRIPTION [NAME=VALUE...] < SCRIPT: a guest script (run as root) must exit 0.
# The output of the script is the diagnostic when it fails.
gcheck() {
    local description=$1
    shift
    local output
    if output=$(guest_run "$@" 2>&1); then
        tap_ok "$description"
        return 0
    fi
    tap_fail "$description" "$output"
    return 1
}

# wait_guest SECONDS [NAME=VALUE...] < SCRIPT: run the guest script until it exits 0.
wait_guest() {
    local timeout=$1
    shift
    local script
    script=$(cat)
    local deadline=$((SECONDS + timeout))
    while ((SECONDS < deadline)); do
        if guest_run "$@" <<<"$script" >/dev/null 2>&1; then
            return 0
        fi
        sleep 1
    done
    return 1
}

# ---------------------------------------------------------------- kernel log

# ensure_peer: move the peer virtio NIC into netns "peer" with $PEER_IP/24 (idempotent).
ensure_peer() {
    guest_run <<'EOF'
set -e
setup_peer_namespace
EOF
}

# dmesg_scan FILE [EXTRA_ALLOW_FILE]: print the offending kernel log lines; no output = clean.
# Lines that match a regex of lib/dmesg-allow.txt or EXTRA_ALLOW_FILE are ignored.
# A case writes regexes for lines it causes on purpose to $CASE_DIR/dmesg-allow.txt.
dmesg_scan() {
    local log_file=$1
    local extra_allow=${2:-}
    local allow_file=$log_file.allow
    local bad_file=$log_file.bad
    if [ ! -r "$log_file" ]; then
        echo "dmesg_scan: cannot read $log_file"
        return 1
    fi
    grep -vhE '^[[:space:]]*(#|$)' "$LIB_DIR/dmesg-allow.txt" >"$allow_file"
    if [ -n "$extra_allow" ] && [ -r "$extra_allow" ]; then
        grep -vhE '^[[:space:]]*(#|$)' "$extra_allow" >>"$allow_file"
    fi
    {
        grep -E 'WARNING:|BUG:|Oops|Call Trace|[Uu]nknown symbol|general protection|[Kk]ernel panic|refcount_t:|list_(add|del) corruption' "$log_file"
        grep -iE 'mlx4|mlx_compat|ib_core|rdma|bond0' "$log_file" \
            | grep -iE 'fail|error|invalid|unable|illegal|legal range|unknown parameter|bad value'
    } | sort -u >"$bad_file"
    if [ -s "$allow_file" ]; then
        # grep -v exits 1 when every line is allowed: that is the clean result.
        grep -vEf "$allow_file" "$bad_file" || true
    else
        cat "$bad_file"
    fi
}

# dmesg_since EPOCH OUTPUT_FILE: kernel log of the guest since EPOCH (across reboots).
# The "HOST kernel:" prefix is removed, so the host name cannot match the scanner filters.
dmesg_since() {
    local since=$1
    local output_file=$2
    g "sudo journalctl -k --no-pager -q -o short-monotonic --since @$since" 2>&1 \
        | sed -E 's/^(\[ *[0-9.]+\]) [^ ]+ kernel: /\1 /' >"$output_file"
}
