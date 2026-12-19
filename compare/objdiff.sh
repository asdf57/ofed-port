#!/bin/bash
#
# Show the difference between one object's disassembly in two builds.
# Addresses and offsets are removed first, as in objcmp.sh.
#
# Usage:
#   objdiff.sh <build-B> <build-C> <object> [lines]
#
# Inputs:
#   <object>   path of the object relative to the build trees
#   [lines]    show at most this many lines of the diff, default: 40
#

build_b=$1
build_c=$2
object=$3
max_lines=${4:-40}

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

diff \
    <(normalized_disassembly "$build_b/$object") \
    <(normalized_disassembly "$build_c/$object") \
    | head -n "$max_lines"
