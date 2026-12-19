#!/bin/bash
# Compare per-function disassembly of two builds' objects for the given modules.
# Usage: objcmp.sh <buildB> <buildC> <subdir>...
set -u
b=$1; c=$2; shift 2
norm() {
  # drop addresses/offsets, keep mnemonics, operands and relocation targets
  objdump -d -r --no-show-raw-insn "$1" 2>/dev/null \
    | sed -E 's/^ *[0-9a-f]+:\s*//; s/<[^>]*\+0x[0-9a-f]+>//g; s/\b[0-9a-f]{6,}\b/ADDR/g; s/\.(isra|constprop|part|cold)\.[0-9]+//g' \
    | grep -v -E '^(Disassembly|$)|file format'
}
same=0; diffn=0
for d in "$@"; do
  for o in $(cd "$b" && find "$d" -name '*.o' ! -name '*.mod.o' | sort); do
    if [ ! -f "$c/$o" ]; then echo "MISSING-in-C $o"; continue; fi
    if cmp -s <(norm "$b/$o") <(norm "$c/$o"); then
      same=$((same+1))
    else
      diffn=$((diffn+1))
      echo "DIFF $o $(diff <(norm "$b/$o") <(norm "$c/$o") | grep -c '^[<>]')"
    fi
  done
done
echo "identical=$same different=$diffn"
