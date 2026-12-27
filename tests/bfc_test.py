#!/usr/bin/env python3
"""sdk/brainfuck/bfc.py: the parts that can be checked without a wasm runtime.

What runs in the game is covered in tests/run_all.sh, which builds the example
and drives every hook through odmod-check. This covers the compiler's own
decisions: hook splitting, the manifest agreement, bracket errors, and that the
text generator writes exactly the bytes it was asked for -- checked against a
plain Brainfuck interpreter, so the generator cannot agree with itself.
"""

import os
import sys

sys.dont_write_bytecode = True   # importing from sdk/ must leave nothing there

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "sdk", "brainfuck"))
import bfc  # noqa: E402

failures = 0
checks = 0


def check(name, ok, detail=""):
    global failures, checks
    checks += 1
    if ok:
        print(f"  ok    {name}")
    else:
        failures += 1
        print(f"  FAIL  {name}" + (f": {detail}" if detail else ""))


def run(code, data=b""):
    """A reference interpreter: 8-bit wrapping cells, 0 at end of input."""
    tape = [0] * 32768
    p = 0
    out = bytearray()
    jump = {}
    stack = []
    for i, c in enumerate(code):
        if c == "[":
            stack.append(i)
        elif c == "]":
            j = stack.pop()
            jump[i], jump[j] = j, i
    i = 0
    k = 0
    steps = 0
    while i < len(code):
        steps += 1
        if steps > 10_000_000:
            raise RuntimeError("runaway")
        c = code[i]
        if c == "+": tape[p] = (tape[p] + 1) % 256
        elif c == "-": tape[p] = (tape[p] - 1) % 256
        elif c == ">": p = (p + 1) % 32768
        elif c == "<": p = (p - 1) % 32768
        elif c == ".": out.append(tape[p])
        elif c == ",":
            tape[p] = data[k] if k < len(data) else 0
            k += 1
        elif c == "[" and tape[p] == 0: i = jump[i]
        elif c == "]" and tape[p] != 0: i = jump[i]
        i += 1
    return bytes(out)


def raises(fn):
    try:
        fn()
    except bfc.BfError as e:
        return str(e)
    return None


print("bfc")

for s in ["Hello from Brainfuck!\n", "?turn\n", "", "zz~ \x01\x7f", "Ωmega"]:
    got = run(bfc.text_to_bf(s))
    check(f"--text writes {s!r}", got == s.encode("utf-8"), repr(got))

# The example's own text runs must say what their comments say.
with open(os.path.join(ROOT, "sdk", "brainfuck", "hello.bf"), encoding="utf-8") as f:
    hello = f.read()
sections, title = bfc.split_hooks(hello)
check("hello.bf: title", title == "Hello from Brainfuck", title)
check("hello.bf: hooks", sorted(sections) == ["draw", "load", "post_turn"], sorted(sections))
code = lambda h: "".join(c for _, _, c in sections[h])
check("hello.bf: load writes its line", run(code("load")) == b"Hello from Brainfuck!\n")
check("hello.bf: post_turn echoes the turn",
      run(code("post_turn"), b"7\n") == b"Brainfuck saw turn 7\n")
check("hello.bf: draw asks, then echoes the answers",
      # Each answer is queued when its question is asked, so the first echo
      # runs dry (reads 0) before the second answer exists.
      run(code("draw"), b"42\n\x003\n") ==
      b"Written in Brainfuck.\n?turn\nTurn: 42\n?countries\nCountries: 3\n")

plain, _ = bfc.split_hooks("++[>+<-]>.")
check("code before any hook is @load", list(plain) == ["load"])

full = ["Core", "UI", "GameState.Read"]
check("] without [", "no matching [" in (raises(lambda: bfc.compile_bf("+]", ["Core"])) or ""))
check("[ never closed", "never closed" in (raises(lambda: bfc.compile_bf("@load\n[+", ["Core"])) or ""))
check("unknown directive", "unknown directive" in (raises(lambda: bfc.compile_bf("@lod\n+", ["Core"])) or ""))
check("@draw without UI is refused",
      "does not declare UI" in (raises(lambda: bfc.compile_bf("@draw\n.", ["Core"])) or ""))
check("UI without @draw is refused",
      "has no @draw" in (raises(lambda: bfc.compile_bf("+.", ["Core", "UI"])) or ""))

wat = bfc.compile_bf(hello, full)
check("imports only what the manifest grants",
      '"gearbox:ui"' in wat and '"gearbox:gamestate.read"' in wat)
core_only = bfc.compile_bf("+.", ["Core"])
check("a Core-only program imports Core only",
      '"gearbox:ui"' not in core_only and '"gearbox:gamestate.read"' not in core_only)
check("hooks are exported only when written",
      '"mod_post_turn"' in wat and '"mod_pre_turn"' not in wat)
check("[-] is one store", bfc.fold([(1, 1, "["), (1, 2, "-"), (1, 3, "]")])[0][0] == "zero")

print(f"\n{checks} checks, {failures} failed")
sys.exit(1 if failures else 0)
