#!/bin/bash
#
# Static checks on a configured and built mlnx-ofed-kernel tree.
#
# Usage: tests/static/check-tree.sh <tree> [--ref <config.h>]
#
#   <tree>   the OFED kernel tree after configure and make (it has
#            compat/config.h, include/generated/autoconf.h, make.log and
#            the .o files with debug info)
#   --ref    compat/config.h of the reference build on Ubuntu Focal 5.4
#            (default: work/compare/build-A-focal-315/compat/config.h in
#            this repo)
#
# Checks (each FAIL line names the check):
#   coalesce   every struct ethtool_ops in the compiled objects that sets
#              .set_coalesce also sets .supported_coalesce_params (5.7+
#              register_netdev() rejects it otherwise). Reads the .o files
#              (gdb for the layout, readelf for the relocations), so only
#              the code that was compiled counts.
#   reqmod     CONFIG_MLNX_BLOCK_REQUEST_MODULE is not defined, and
#              mlx4_core.mod.c imports __request_module (mlx4_core can
#              load mlx4_en / mlx4_ib).
#   upper      USE_UPPER_INFO is compiled into roce_gid_mgmt.o (bond
#              NETDEV_CHANGEUPPER handling of the RoCE GID table).
#   warnings   every compiler warning in make.log matches a line of
#              tests/static/warn-allow.txt.
#   have       every HAVE_* that the reference build defines and this build
#              does not is listed in tests/static/have-allow.txt.
#
# Needs: bash, gdb, readelf, grep, sed, awk (gawk). Exit status 0 = all
# checks pass, 1 = at least one check failed, 2 = usage error.

set -u

here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../.." && pwd)
ref=$repo/work/compare/build-A-focal-315/compat/config.h
have_allow=$here/have-allow.txt
warn_allow=$here/warn-allow.txt

usage() { echo "usage: $0 <tree> [--ref <config.h>]" >&2; exit 2; }

[ $# -ge 1 ] || usage
tree=$1; shift
while [ $# -gt 0 ]; do
    case $1 in
        --ref) [ $# -ge 2 ] || usage; ref=$2; shift 2 ;;
        *) usage ;;
    esac
done
tree=$(cd "$tree" 2>/dev/null && pwd) || { echo "no such tree" >&2; exit 2; }
for f in compat/config.h include/generated/autoconf.h make.log; do
    [ -f "$tree/$f" ] || { echo "$tree/$f missing: not a configured and built tree" >&2; exit 2; }
done
for t in gdb readelf gawk; do
    command -v "$t" >/dev/null || { echo "$t is needed" >&2; exit 2; }
done

failures=0
fail() { echo "FAIL [$1] $2"; failures=$((failures + 1)); }
pass() { echo "ok   [$1] $2"; }

# --- coalesce ---------------------------------------------------------------

# Prints "<obj> <var> <set_coalesce:0|1> <supported_coalesce_params>" for
# every variable of type struct ethtool_ops in one object, or nothing.
ethtool_ops_in() {
    local o=$1 vars layout off_set off_sup var sym sec val idx addr rel
    vars=$(gdb -nx -batch -ex 'info variables -q -n -t ethtool_ops$' "$o" 2>/dev/null |
           sed -n 's/.*struct ethtool_ops \([A-Za-z0-9_]*\);$/\1/p' | sort -u)
    [ -n "$vars" ] || return 0
    layout=$(gdb -nx -batch -ex 'ptype /o struct ethtool_ops' "$o" 2>/dev/null)
    off_set=$(echo "$layout" | sed -n 's|^/\* *\([0-9]*\)[^*]*\*/.*(\*set_coalesce)(.*|\1|p')
    off_sup=$(echo "$layout" | sed -n 's|^/\* *\([0-9]*\)[^*]*\*/.* supported_coalesce_params;.*|\1|p')
    [ -n "$off_set" ] || return 0
    for var in $vars; do
        if [ -n "$off_sup" ]; then
            val=$(gdb -nx -batch -ex "print/x $var.supported_coalesce_params" "$o" 2>/dev/null |
                  sed -n 's/^\$1 = //p')
        else
            val=none
        fi
        # value and section index of the variable's symbol
        sym=$(readelf -sW "$o" | gawk -v n="$var" '$8 == n && $4 == "OBJECT" { print $2, $7; exit }')
        [ -n "$sym" ] || continue
        addr=$((0x${sym%% *} + off_set))
        idx=${sym#* }
        sec=$(readelf -SW "$o" | sed -n "s/^ *\[ *$idx\] \([^ ]*\) .*/\1/p")
        # a relocation at <var> + offsetof(set_coalesce) means it is set
        rel=$(readelf -rW "$o" | gawk -v s="'.rela$sec'" -v want="$addr" '
            /^Relocation section/ { insec = ($3 == s); next }
            insec && $1 ~ /^[0-9a-f]+$/ && strtonum("0x" $1) == want { print 1; exit }')
        echo "$o $var ${rel:-0} ${val:-0}"
    done
}

n_ops=0
bad_ops=0
while read -r o; do
    while read -r obj var has_set sup; do
        [ -n "$obj" ] || continue
        n_ops=$((n_ops + 1))
        name=${obj#"$tree"/}:$var
        if [ "$sup" = none ]; then
            echo "     [coalesce] $name: kernel has no supported_coalesce_params (before 5.7), nothing to check"
        elif [ "$has_set" = 1 ] && [ "$((sup))" -eq 0 ]; then
            fail coalesce "$name sets .set_coalesce but .supported_coalesce_params is 0"
            bad_ops=$((bad_ops + 1))
        else
            echo "     [coalesce] $name: set_coalesce=$has_set supported_coalesce_params=$sup"
        fi
    done < <(ethtool_ops_in "$o")
done < <(find "$tree" -name '*.o' ! -name '*.mod.o' | while read -r o; do
             # only objects compiled from one source file (not the linked
             # composite objects, which would repeat the same variables)
             [ -f "${o%.o}.c" ] && echo "$o"
         done | sort)
if [ "$n_ops" -eq 0 ]; then
    fail coalesce "no struct ethtool_ops found in the objects (no debug info?)"
elif [ "$bad_ops" -eq 0 ]; then
    pass coalesce "$n_ops ethtool_ops checked"
fi

# --- reqmod -----------------------------------------------------------------

if grep -q '^#define CONFIG_MLNX_BLOCK_REQUEST_MODULE' "$tree/include/generated/autoconf.h"; then
    fail reqmod "CONFIG_MLNX_BLOCK_REQUEST_MODULE is defined: request_module() is a no-op (configure ran in a container without pre-configure 0010?)"
else
    pass reqmod "CONFIG_MLNX_BLOCK_REQUEST_MODULE is not defined"
fi
modc=$tree/drivers/net/ethernet/mellanox/mlx4/mlx4_core.mod.c
if [ ! -f "$modc" ]; then
    fail reqmod "mlx4_core.mod.c missing (mlx4_core not built?)"
elif grep -q '__request_module' "$modc"; then
    pass reqmod "mlx4_core.mod.c imports __request_module"
else
    fail reqmod "mlx4_core.mod.c does not import __request_module: mlx4_core cannot load mlx4_en/mlx4_ib"
fi

# --- upper ------------------------------------------------------------------

# roce_gid_mgmt.c defines USE_UPPER_INFO from
# HAVE_NETDEV_NOTIFIER_CHANGEUPPER_INFO and HAVE_NETDEV_WALK_ALL_UPPER_DEV_RCU
# (or HAVE_NETDEV_FOR_EACH_ALL_UPPER_DEV_RCU). Check the flags, and that the
# functions only built under USE_UPPER_INFO are in the object's debug info
# (DW_AT_name, so also when inlined).
cfg=$tree/compat/config.h
isdef() { grep -q "^#define $1\b" "$2"; }
if isdef HAVE_NETDEV_NOTIFIER_CHANGEUPPER_INFO "$cfg" &&
   { isdef HAVE_NETDEV_WALK_ALL_UPPER_DEV_RCU "$cfg" || isdef HAVE_NETDEV_FOR_EACH_ALL_UPPER_DEV_RCU "$cfg"; }; then
    pass upper "compat/config.h enables USE_UPPER_INFO"
else
    fail upper "compat/config.h leaves USE_UPPER_INFO undefined (HAVE_NETDEV_WALK_ALL_UPPER_DEV_RCU missing?)"
fi
rgm=$tree/drivers/infiniband/core/roce_gid_mgmt.o
if [ ! -f "$rgm" ]; then
    fail upper "roce_gid_mgmt.o missing (ib_core not built?)"
else
    missing=
    names=$(readelf --debug-dump=info "$rgm" 2>/dev/null |
            sed -n 's/.*DW_AT_name *:.*[ )]\([A-Za-z0-9_]*\)$/\1/p' | sort -u)
    for fn in handle_netdev_upper netdevice_event_changeupper ndev_event_link ndev_event_unlink; do
        echo "$names" | grep -qx "$fn" || missing="$missing $fn"
    done
    if [ -z "$missing" ]; then
        pass upper "roce_gid_mgmt.o has the NETDEV_CHANGEUPPER handlers (USE_UPPER_INFO)"
    else
        fail upper "roce_gid_mgmt.o lacks$missing: USE_UPPER_INFO was not compiled in"
    fi
fi

# --- warnings ---------------------------------------------------------------

# Normalize "path:line:col: warning: text" to "path: warning: text", with
# the tree's build path cut off and kernel headers shown as KERNEL/... A
# warning located in a header gets " (in <file.c>:<function>)" from the
# preceding "In function" line, so the allowlist can name the caller.
cwd=$(sed -n 's/^CWD=//p' "$tree/configure.mk.kernel" 2>/dev/null)
[ -n "$cwd" ] || cwd=$tree
allow_re=$(grep -v -E '^[[:space:]]*(#|$)' "$warn_allow" 2>/dev/null)
n_warn=0
bad_warn=0
while read -r w; do
    n_warn=$((n_warn + 1))
    if [ -n "$allow_re" ] && echo "$w" | grep -qE -f <(echo "$allow_re"); then
        echo "     [warnings] allowed: $w"
    else
        fail warnings "new warning: $w"
        bad_warn=$((bad_warn + 1))
    fi
done < <(sed -E "s#$cwd/##g; s#/usr/src/linux-headers-[^/ ]*/#KERNEL/#g" "$tree/make.log" |
         gawk '
            match($0, /^([^ :]+): In function .([^ ]*).[:,]$/, m) {
                if (m[1] ~ /\.c$/) { ctx = m[1] ":" m[2]; need = 0 } else need = 1
                next
            }
            /^In function / { need = 1; next }
            need && match($0, /inlined from .([^ ]*). at ([^ :]+\.c):/, m) {
                ctx = m[2] ":" m[1]; need = 0; next
            }
            match($0, /^([^ :]+):[0-9]+:[0-9]+: (warning: .*)$/, m) {
                line = m[1] ": " m[2]
                if (m[1] ~ /\.h$/ && ctx != "") line = line " (in " ctx ")"
                print line
            }' | sort -u)
[ "$bad_warn" -eq 0 ] && pass warnings "$n_warn distinct warning(s), all in warn-allow.txt"

# --- have -------------------------------------------------------------------

if [ ! -f "$ref" ]; then
    fail have "reference config.h $ref missing"
else
    defs() { grep -oE '^#define HAVE_[A-Za-z0-9_]+' "$1" | cut -d' ' -f2 | sort -u; }
    allowed=$(grep -oE '^HAVE_[A-Za-z0-9_]+' "$have_allow" 2>/dev/null | sort -u)
    lost=$(comm -23 <(defs "$ref") <(defs "$cfg"))
    n_lost=0
    bad_have=0
    for h in $lost; do
        n_lost=$((n_lost + 1))
        if ! echo "$allowed" | grep -qx "$h"; then
            fail have "$h is defined in the reference build, not here, and not in have-allow.txt (stale configure check?)"
            bad_have=$((bad_have + 1))
        fi
    done
    [ "$bad_have" -eq 0 ] && pass have "$n_lost HAVE_* lost against the reference, all in have-allow.txt"
    unused=$(comm -13 <(echo "$lost") <(echo "$allowed") | grep -c .)
    [ "$unused" -gt 0 ] &&
        echo "     [have] note: $unused flag(s) in have-allow.txt are not lost in this build"
fi

echo
if [ "$failures" -gt 0 ]; then
    echo "check-tree: $failures check(s) FAILED"
    exit 1
fi
echo "check-tree: all checks passed"
