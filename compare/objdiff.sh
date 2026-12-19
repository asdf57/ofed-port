#!/bin/bash
b=$1; c=$2; o=$3
norm() {
  objdump -d -r --no-show-raw-insn "$1" 2>/dev/null \
    | sed -E 's/^ *[0-9a-f]+:\s*//; s/<[^>]*\+0x[0-9a-f]+>//g; s/\b[0-9a-f]{6,}\b/ADDR/g; s/\.(isra|constprop|part|cold)\.[0-9]+//g' \
    | grep -v -E '^(Disassembly|$)|file format'
}
diff <(norm "$b/$o") <(norm "$c/$o") | head -${4:-40}
