#!/bin/bash
#
# Static checks on a configured and built mlnx-ofed-kernel tree.
#
# Usage:
#   tests/static/check-tree.sh <tree> [--ref <config.h>]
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
# Needs: bash, gdb, readelf, grep, sed, awk (gawk).
# Exit status: 0 = all checks pass, 1 = at least one check failed,
# 2 = usage error.
#

set -u

# Print the absolute path of directory $1; fail if it does not exist.
absolute_dir() {
    if ! cd "$1" 2>/dev/null; then
        return 1
    fi
    pwd
}

script_dir=$(absolute_dir "$(dirname "$0")")
repo_dir=$(absolute_dir "$script_dir/../..")
ref_config=$repo_dir/work/compare/build-A-focal-315/compat/config.h
have_allow=$script_dir/have-allow.txt
warn_allow=$script_dir/warn-allow.txt

failures=0

# --- helpers ----------------------------------------------------------------

# Print the usage and exit with status 2.
usage() {
    echo "usage: $0 <tree> [--ref <config.h>]" >&2
    exit 2
}

# Print an error and exit with status 2.
usage_error() {
    echo "$1" >&2
    exit 2
}

# Record and print a failed check: fail <check> <message>.
fail() {
    echo "FAIL [$1] $2"
    failures=$((failures + 1))
}

# Print a passed check: pass <check> <message>.
pass() {
    echo "ok   [$1] $2"
}

# Succeed if header $2 has "#define $1".
is_defined() {
    grep -q "^#define $1\b" "$2"
}

# Print the HAVE_* names that header $1 defines, sorted.
have_flags() {
    grep -oE '^#define HAVE_[A-Za-z0-9_]+' "$1" | cut -d' ' -f2 | sort -u
}

# --- arguments --------------------------------------------------------------

# Set tree and ref_config from the command line, and check the tree and the tools.
parse_arguments() {
    local file_name tool
    if [ $# -lt 1 ]; then
        usage
    fi
    tree=$1
    shift
    while [ $# -gt 0 ]; do
        case $1 in
            --ref)
                if [ $# -lt 2 ]; then
                    usage
                fi
                ref_config=$2
                shift 2
                ;;
            *)
                usage
                ;;
        esac
    done

    if ! tree=$(absolute_dir "$tree"); then
        usage_error "no such tree"
    fi
    for file_name in compat/config.h include/generated/autoconf.h make.log; do
        if [ ! -f "$tree/$file_name" ]; then
            usage_error "$tree/$file_name missing: not a configured and built tree"
        fi
    done
    for tool in gdb readelf gawk; do
        if ! command -v "$tool" >/dev/null; then
            usage_error "$tool is needed"
        fi
    done
    config_h=$tree/compat/config.h
}

# --- coalesce ---------------------------------------------------------------

# Print "<object> <variable> <set_coalesce:0|1> <supported_coalesce_params>"
# for each variable of type struct ethtool_ops in object $1, or nothing.
ethtool_ops_in() {
    local object=$1
    local variables layout offset_set offset_supported variable
    local symbol section supported index address relocation

    variables=$(
        gdb -nx -batch -ex 'info variables -q -n -t ethtool_ops$' "$object" 2>/dev/null \
            | sed -n 's/.*struct ethtool_ops \([A-Za-z0-9_]*\);$/\1/p' \
            | sort -u
    )
    if [ -z "$variables" ]; then
        return 0
    fi
    layout=$(gdb -nx -batch -ex 'ptype /o struct ethtool_ops' "$object" 2>/dev/null)
    offset_set=$(echo "$layout" | sed -n 's|^/\* *\([0-9]*\)[^*]*\*/.*(\*set_coalesce)(.*|\1|p')
    offset_supported=$(echo "$layout" | sed -n 's|^/\* *\([0-9]*\)[^*]*\*/.* supported_coalesce_params;.*|\1|p')
    if [ -z "$offset_set" ]; then
        return 0
    fi

    for variable in $variables; do
        if [ -n "$offset_supported" ]; then
            supported=$(
                gdb -nx -batch -ex "print/x $variable.supported_coalesce_params" "$object" 2>/dev/null \
                    | sed -n 's/^[$]1 = //p'
            )
        else
            supported=none
        fi

        # value and section index of the variable's symbol
        symbol=$(
            readelf -sW "$object" \
                | gawk -v n="$variable" '$8 == n && $4 == "OBJECT" { print $2, $7; exit }'
        )
        if [ -z "$symbol" ]; then
            continue
        fi
        address=$((0x${symbol%% *} + offset_set))
        index=${symbol#* }
        section=$(readelf -SW "$object" | sed -n "s/^ *\[ *$index\] \([^ ]*\) .*/\1/p")

        # a relocation at <variable> + offsetof(set_coalesce) means it is set
        relocation=$(
            readelf -rW "$object" \
                | gawk -v s="'.rela$section'" -v want="$address" '
                    /^Relocation section/ { insec = ($3 == s); next }
                    insec && $1 ~ /^[0-9a-f]+$/ && strtonum("0x" $1) == want { print 1; exit }'
        )
        echo "$object $variable ${relocation:-0} ${supported:-0}"
    done
}

# Print the objects compiled from one source file each. The linked composite
# objects are not included, because they repeat the same variables.
single_source_objects() {
    local object
    find "$tree" -name '*.o' ! -name '*.mod.o' \
        | while read -r object; do
            if [ -f "${object%.o}.c" ]; then
                echo "$object"
            fi
        done \
        | sort
}

# Check that each ethtool_ops that sets .set_coalesce also sets .supported_coalesce_params.
check_coalesce() {
    local ops_count=0
    local bad_count=0
    local object object_path variable has_set supported name

    while read -r object; do
        while read -r object_path variable has_set supported; do
            if [ -z "$object_path" ]; then
                continue
            fi
            ops_count=$((ops_count + 1))
            name=${object_path#"$tree"/}:$variable
            if [ "$supported" = none ]; then
                echo "     [coalesce] $name: kernel has no supported_coalesce_params (before 5.7), nothing to check"
            elif [ "$has_set" = 1 ] && [ "$((supported))" -eq 0 ]; then
                fail coalesce "$name sets .set_coalesce but .supported_coalesce_params is 0"
                bad_count=$((bad_count + 1))
            else
                echo "     [coalesce] $name: set_coalesce=$has_set supported_coalesce_params=$supported"
            fi
        done < <(ethtool_ops_in "$object")
    done < <(single_source_objects)

    if [ "$ops_count" -eq 0 ]; then
        fail coalesce "no struct ethtool_ops found in the objects (no debug info?)"
    elif [ "$bad_count" -eq 0 ]; then
        pass coalesce "$ops_count ethtool_ops checked"
    fi
}

# --- reqmod -----------------------------------------------------------------

# Check that request_module() works and that mlx4_core uses it.
check_reqmod() {
    local mod_c=$tree/drivers/net/ethernet/mellanox/mlx4/mlx4_core.mod.c

    if grep -q '^#define CONFIG_MLNX_BLOCK_REQUEST_MODULE' "$tree/include/generated/autoconf.h"; then
        fail reqmod "CONFIG_MLNX_BLOCK_REQUEST_MODULE is defined: request_module() is a no-op (configure ran in a container without pre-configure 0010?)"
    else
        pass reqmod "CONFIG_MLNX_BLOCK_REQUEST_MODULE is not defined"
    fi

    if [ ! -f "$mod_c" ]; then
        fail reqmod "mlx4_core.mod.c missing (mlx4_core not built?)"
    elif grep -q '__request_module' "$mod_c"; then
        pass reqmod "mlx4_core.mod.c imports __request_module"
    else
        fail reqmod "mlx4_core.mod.c does not import __request_module: mlx4_core cannot load mlx4_en/mlx4_ib"
    fi
}

# --- upper ------------------------------------------------------------------

# Succeed if compat/config.h has the flags that roce_gid_mgmt.c needs to define
# USE_UPPER_INFO: HAVE_NETDEV_NOTIFIER_CHANGEUPPER_INFO, and
# HAVE_NETDEV_WALK_ALL_UPPER_DEV_RCU or HAVE_NETDEV_FOR_EACH_ALL_UPPER_DEV_RCU.
upper_info_enabled() {
    if ! is_defined HAVE_NETDEV_NOTIFIER_CHANGEUPPER_INFO "$config_h"; then
        return 1
    fi
    if is_defined HAVE_NETDEV_WALK_ALL_UPPER_DEV_RCU "$config_h"; then
        return 0
    fi
    is_defined HAVE_NETDEV_FOR_EACH_ALL_UPPER_DEV_RCU "$config_h"
}

# Check the USE_UPPER_INFO flags, and that the functions only built under
# USE_UPPER_INFO are in the debug info of roce_gid_mgmt.o (DW_AT_name, so
# also when they are inlined).
check_upper() {
    local object=$tree/drivers/infiniband/core/roce_gid_mgmt.o
    local missing names handler

    if upper_info_enabled; then
        pass upper "compat/config.h enables USE_UPPER_INFO"
    else
        fail upper "compat/config.h leaves USE_UPPER_INFO undefined (HAVE_NETDEV_WALK_ALL_UPPER_DEV_RCU missing?)"
    fi

    if [ ! -f "$object" ]; then
        fail upper "roce_gid_mgmt.o missing (ib_core not built?)"
        return
    fi
    missing=
    names=$(
        readelf --debug-dump=info "$object" 2>/dev/null \
            | sed -n 's/.*DW_AT_name *:.*[ )]\([A-Za-z0-9_]*\)$/\1/p' \
            | sort -u
    )
    for handler in handle_netdev_upper netdevice_event_changeupper ndev_event_link ndev_event_unlink; do
        if ! echo "$names" | grep -qx "$handler"; then
            missing="$missing $handler"
        fi
    done
    if [ -z "$missing" ]; then
        pass upper "roce_gid_mgmt.o has the NETDEV_CHANGEUPPER handlers (USE_UPPER_INFO)"
    else
        fail upper "roce_gid_mgmt.o lacks$missing: USE_UPPER_INFO was not compiled in"
    fi
}

# --- warnings ---------------------------------------------------------------

# Print the distinct compiler warnings of make.log, one per line, as
# "path: warning: text". The tree's build path is removed and kernel headers
# are shown as KERNEL/... A warning in a header gets " (in <file.c>:<function>)"
# from the "In function" line before it, so that the allowlist can name the caller.
normalized_warnings() {
    local build_dir
    build_dir=$(sed -n 's/^CWD=//p' "$tree/configure.mk.kernel" 2>/dev/null)
    if [ -z "$build_dir" ]; then
        build_dir=$tree
    fi
    sed -E "s#$build_dir/##g; s#/usr/src/linux-headers-[^/ ]*/#KERNEL/#g" "$tree/make.log" \
        | gawk '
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
            }' \
        | sort -u
}

# Check that each compiler warning matches a line of warn-allow.txt.
check_warnings() {
    local warning_count=0
    local bad_count=0
    local allow_patterns warning

    allow_patterns=$(grep -v -E '^[[:space:]]*(#|$)' "$warn_allow" 2>/dev/null)
    while read -r warning; do
        warning_count=$((warning_count + 1))
        if [ -n "$allow_patterns" ] && echo "$warning" | grep -qE -f <(echo "$allow_patterns"); then
            echo "     [warnings] allowed: $warning"
        else
            fail warnings "new warning: $warning"
            bad_count=$((bad_count + 1))
        fi
    done < <(normalized_warnings)

    if [ "$bad_count" -eq 0 ]; then
        pass warnings "$warning_count distinct warning(s), all in warn-allow.txt"
    fi
}

# --- have -------------------------------------------------------------------

# Check that each HAVE_* lost against the reference build is in have-allow.txt.
check_have() {
    local lost_count=0
    local bad_count=0
    local allowed lost flag unused_count

    if [ ! -f "$ref_config" ]; then
        fail have "reference config.h $ref_config missing"
        return
    fi
    allowed=$(grep -oE '^HAVE_[A-Za-z0-9_]+' "$have_allow" 2>/dev/null | sort -u)
    lost=$(comm -23 <(have_flags "$ref_config") <(have_flags "$config_h"))
    for flag in $lost; do
        lost_count=$((lost_count + 1))
        if ! echo "$allowed" | grep -qx "$flag"; then
            fail have "$flag is defined in the reference build, not here, and not in have-allow.txt (stale configure check?)"
            bad_count=$((bad_count + 1))
        fi
    done
    if [ "$bad_count" -eq 0 ]; then
        pass have "$lost_count HAVE_* lost against the reference, all in have-allow.txt"
    fi

    unused_count=$(comm -13 <(echo "$lost") <(echo "$allowed") | grep -c .)
    if [ "$unused_count" -gt 0 ]; then
        echo "     [have] note: $unused_count flag(s) in have-allow.txt are not lost in this build"
    fi
}

# --- main -------------------------------------------------------------------

parse_arguments "$@"
check_coalesce
check_reqmod
check_upper
check_warnings
check_have

echo
if [ "$failures" -gt 0 ]; then
    echo "check-tree: $failures check(s) FAILED"
    exit 1
fi
echo "check-tree: all checks passed"
