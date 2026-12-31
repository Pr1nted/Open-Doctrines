#!/bin/sh
# The Scratch FPU (tools/scratch/odnet.js) against its C reference
# (tools/scratch/rvfd.h): random F and D instructions, every result compared
# bit for bit. Needs cc and node.
set -eu
root=$(cd "$(dirname "$0")/../.." && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/od-fpu.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
cc -O2 -I "$root/tools/scratch" -o "$tmp/gen" "$root/tests/scratch_fpu/gen.c" -lm
"$tmp/gen" "${1:-50000}" > "$tmp/cases.txt"
node "$root/tests/scratch_fpu/check.js" "$tmp/cases.txt"
