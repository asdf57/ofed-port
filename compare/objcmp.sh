#!/bin/bash
#
# Compare the disassembly of two builds' objects, for the given module
# subdirectories. Addresses and offsets are removed before the compare, so
# only changes in instructions, operands and relocation targets count.
#
# Usage:
#   objcmp.sh <build-B> <build-C> <subdir>...
#
# Inputs:
#   <build-B>, <build-C>   two built OFED kernel trees
#   <subdir>...            paths relative to the trees, for example drivers/net
#
# Outputs (stdout):
#   "MISSING-in-C <object>" for each object only in <build-B>
#   "DIFF <object> <changed lines>" for each object that is different
#   "identical=<n> different=<n>" at the end
#

set -u

build_b=$1
build_c=$2
shift 2

# Print the disassembly of object $1 without addresses and offsets.
normalized_disassembly() {
    objdump -d -r --no-show-raw-insn "$1" 2>/dev/null \
        | sed -E \
            -e 's/^ *[0-9a-f]+:\s*//' \
            -e 's/<[^>]*\+0x[0-9a-f]+>//g' \
            -e 's/\b[0-9a-f]{6,}\b/ADDR/g' \
            -e 's/\.(isra|constprop|part|cold)\.[0-9]+//g' \
        | grep -v -E '^(Disassembly|$)|file format'
}

# Print the objects (not *.mod.o) below subdir $2 of tree $1, relative to the tree.
list_objects() (
    if ! cd "$1"; then
        exit 0
    fi
    find "$2" -name '*.o' ! -name '*.mod.o' | sort
)

same_count=0
different_count=0
for subdir in "$@"; do
    while read -r object; do
        if [ ! -f "$build_c/$object" ]; then
            echo "MISSING-in-C $object"
            continue
        fi
        if cmp -s \
            <(normalized_disassembly "$build_b/$object") \
            <(normalized_disassembly "$build_c/$object"); then
            same_count=$((same_count + 1))
        else
            different_count=$((different_count + 1))
            changed_lines=$(
                diff \
                    <(normalized_disassembly "$build_b/$object") \
                    <(normalized_disassembly "$build_c/$object") \
                    | grep -c '^[<>]'
            )
            echo "DIFF $object $changed_lines"
        fi
    done < <(list_objects "$build_b" "$subdir")
done
echo "identical=$same_count different=$different_count"
