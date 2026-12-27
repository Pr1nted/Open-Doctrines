#!/usr/bin/env bash
# Compiles a Brainfuck program into a .odmod.
#
#   ./build.sh                                 hello.bf -> hello-brainfuck.odmod
#   ./build.sh mine.bf MANIFEST.json mine.odmod
#
# Needs python3 and a WebAssembly text assembler, the same two sdk/wat uses:
#   wabt        -> wat2wasm         (brew install wabt)
#   wasm-tools  -> wasm-tools parse (cargo install wasm-tools)
#
# Built in a scratch directory, so the archive holds the manifest and the
# module and nothing else, and the generated .wat never lands in sdk/.
set -eu

here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/../.." && pwd)"
src="${1:-$here/hello.bf}"
manifest="${2:-$here/MANIFEST.json}"
out="${3:-$here/hello-brainfuck.odmod}"

tmp="$(mktemp -d "${TMPDIR:-/tmp}/bfc.XXXXXX")"
trap 'rm -rf "$tmp"' EXIT

python3 "$here/bfc.py" "$src" --manifest "$manifest" -o "$tmp/mod.wat"

if command -v wat2wasm >/dev/null 2>&1; then
    wat2wasm "$tmp/mod.wat" -o "$tmp/mod.wasm"
elif command -v wasm-tools >/dev/null 2>&1; then
    wasm-tools parse "$tmp/mod.wat" -o "$tmp/mod.wasm"
else
    echo "no wat assembler found: install wabt (wat2wasm) or wasm-tools" >&2
    exit 1
fi

cp "$manifest" "$tmp/MANIFEST.json"
"$root/tools/pack_odmod.sh" "$tmp" "$out" >/dev/null
echo "built $out ($(wc -c < "$tmp/mod.wasm" | tr -d ' ') byte module)"
