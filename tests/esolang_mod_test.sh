#!/usr/bin/env bash
# The esoteric-language mods in the real runtime, built and run through
# odmod-check: sdk/brainfuck and sdk/examples/malbolge-hello.
#
#   tests/esolang_mod_test.sh <scratch dir> <odmod-check>
#
# Brainfuck:
# Three programs. The example, through load and two turns. A plain Brainfuck
# program with no hooks, which must still be a mod that speaks once at load.
# And a loop that never ends, which the fuel limit must stop -- the README
# promises that, and a promise about a safety limit is worth running.
set -u
out="${1:?scratch dir}"; check="${2:?odmod-check}"
root="$(cd "$(dirname "$0")/.." && pwd)"
bf="$root/sdk/brainfuck"

mkdir -p "$out"
fail=0
expect() {  # expect <log> <text>
    if grep -Fq -- "$2" "$1"; then echo "ok    $2"; else echo "FAIL  missing: $2"; fail=1; fi
}
if ! command -v wat2wasm >/dev/null 2>&1 && ! command -v wasm-tools >/dev/null 2>&1; then
    echo "skip  brainfuck (no wat assembler: wabt or wasm-tools)"
else

"$bf/build.sh" "$bf/hello.bf" "$bf/MANIFEST.json" "$out/hello.odmod" >/dev/null || {
    echo "FAIL  the example does not build"; exit 1; }
"$check" "$out/hello.odmod" --turns 2 > "$out/hello.log" 2>&1 || {
    echo "FAIL  the example does not run:"; tail -5 "$out/hello.log"; exit 1; }
expect "$out/hello.log" "INFO: Hello from Brainfuck!"
expect "$out/hello.log" "INFO: Brainfuck saw turn 1"
expect "$out/hello.log" "INFO: Brainfuck saw turn 2"

cat > "$out/core.json" <<'JSON'
{ "schema": 1, "id": "test.bf-plain", "name": "bf plain", "version": "1.0.0",
  "description": "test", "authors": ["test"], "gearbox": "1.0",
  "modules": ["Core"], "limits": { "memoryPages": 1, "fuelPerTurn": 100000 } }
JSON
python3 "$bf/bfc.py" --text "plain program" > "$out/plain.bf"
"$bf/build.sh" "$out/plain.bf" "$out/core.json" "$out/plain.odmod" >/dev/null &&
"$check" "$out/plain.odmod" > "$out/plain.log" 2>&1
expect "$out/plain.log" "INFO: plain program"

printf '+[]\n' > "$out/forever.bf"
"$bf/build.sh" "$out/forever.bf" "$out/core.json" "$out/forever.odmod" >/dev/null
if "$check" "$out/forever.odmod" > "$out/forever.log" 2>&1; then
    echo "FAIL  a loop that never ends was not stopped"; fail=1
else
    echo "ok    a loop that never ends is stopped by fuel"
fi
fi

# Malbolge: the mod's own interpreter, in C, compiled to wasm. Its program is
# checked by tests/malbolge_test.py; this checks the mod says what it prints.
mb="$root/sdk/examples/malbolge-hello"
if "$mb/build.sh" >/dev/null 2>&1; then
    "$check" "$mb/malbolge-hello.odmod" > "$out/malbolge.log" 2>&1
    expect "$out/malbolge.log" "INFO: Hello from Malbolge!"
else
    echo "skip  malbolge-hello (no wasm32-capable clang)"
fi
exit $fail
