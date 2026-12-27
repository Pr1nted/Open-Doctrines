#!/usr/bin/env python3
"""sdk/examples/malbolge-hello: the program and the interpreter it was made with.

  * The interpreter runs the published cat program (esolangs.org/wiki/Malbolge),
    which nothing here wrote: every one of its characters has to decode as an
    instruction through the same table, and it has to echo its input. That is
    what makes the translation tables trustworthy rather than self-consistent.
  * make_hello.py still produces the committed hello.mal, byte for byte, so the
    file in the repository is the output of the tool next to it.
  * hello.mal prints exactly "Hello from Malbolge!" and a newline, and halts.

tests/esolang_mod_test.sh then runs the mod's own C interpreter on it.
"""
import os
import sys

sys.dont_write_bytecode = True   # importing from sdk/ must leave nothing there

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HERE = os.path.join(ROOT, "sdk", "examples", "malbolge-hello")
sys.path.insert(0, HERE)
import make_hello  # noqa: E402

fail = 0


def check(name, ok, detail=""):
    global fail
    print(("  ok    " if ok else "  FAIL  ") + name + ("" if ok else f": {detail}"))
    fail |= not ok


def read(name):
    with open(os.path.join(HERE, name), encoding="ascii") as f:
        return f.read()


print("malbolge")
cat = read("cat.mal")
try:
    got = make_hello.interpret(cat, b"Gearbox!", max_steps=100000, must_halt=False)
    # It does not stop at end of input (the page says so), and EOF reads as
    # 59048, which it echoes as byte 168 (59048 % 256) for as long as it runs.
    check("the published cat program echoes its input",
          got.startswith(b"Gearbox!") and set(got[8:]) <= {168}, repr(got[:20]))
except Exception as e:  # a decode error is the interesting failure here
    check("the published cat program echoes its input", False, str(e))

src = make_hello.build("Hello from Malbolge!")
committed = "".join(read("hello.mal").split())
check("make_hello.py reproduces hello.mal", src == committed)
got = make_hello.interpret(read("hello.mal"))
check("hello.mal prints its line and halts", got == b"Hello from Malbolge!\n", repr(got))
sys.exit(1 if fail else 0)
