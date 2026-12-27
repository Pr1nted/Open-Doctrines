#!/usr/bin/env python3
"""Write a Malbolge program that prints one line, and prove it does.

    python3 make_hello.py "Hello from Malbolge!" > hello.mal

Nobody writes Malbolge by hand. The first program that printed anything,
Andrew Cooke's in 1998, was found by a beam search over the interpreter. A
beam search does not work well from scratch, though, and the reason says how
to do better: Malbolge starts with its code pointer and its data pointer on
the same cell, so the first instruction that touches data overwrites the
instruction running it, and almost every program dies within a few steps.

So this builds the program instead of searching for all of it:

1. Nops until position k, then `j`, which sets the data pointer to the value
   of the cell it sits in. k is picked so that value is as far ahead of k as
   possible. From then on both pointers advance together, so code cell k+t
   always works on data cell D+t: a fresh cell each step, never shared.
2. A data cell can hold any of the eight characters that are a valid
   instruction at its position, which gives each step 16 moves -- rotate one
   of eight values into A, or crazy-op A with one of eight. A breadth-first
   search finds the shortest run of moves that leaves A % 256 equal to the
   next character, then `<` prints it.
3. After the newline, `v` halts, so this is a complete program that stops
   cleanly in any Malbolge interpreter, not only in the mod.

Then the program is run by the reference interpreter below, from the source
text, and must print exactly the line -- the construction is not trusted.
"""

import sys

XLAT1 = ("+b(29e*j1VMEKLyC})8&m#~W>qxdRp0wkrUo[D7,XTcA\"lI.v%{gJh4G\\-=O@5`_3i<?Z';"
         "FNQuY]szf$!BS/|t:Pn6^Ha")
XLAT2 = ("5z]&gqtyfr$(we4{WP)H-Zn,[%\\3dL+Q;>U!pJS72FhOA1CB6v^=I_0/8|jsb9m<.TVac`uY*MK'X"
         "~xDl}REokN:#?G\"i@")
MEM = 59049
T = ((1, 0, 0), (1, 0, 2), (2, 2, 1))      # crazy op, T[trit of d][trit of a]


def crazy(a, d):
    r, p = 0, 1
    for _ in range(10):
        r += T[d // p % 3][a // p % 3] * p
        p *= 3
    return r


def rot(v):
    return v // 3 + v % 3 * 19683


def raw_for(op, i):
    """The one character that decodes to instruction op at position i."""
    for x in range(33, 127):
        if XLAT1[(x - 33 + i) % 94] == op:
            return x
    raise ValueError(op)


def data_values(pos):
    """The eight characters a cell at pos may hold: one per instruction."""
    return [raw_for(op, pos) for op in "ji*p</vo"]


def interpret(src, data=b"", max_steps=1_000_000, must_halt=True):
    """The reference interpreter (Ben Olmstead, 1998). Returns the output.

    Input comes from data; reading past its end gives EOF (59048)."""
    mem = [0] * MEM
    n = 0
    for ch in src:
        if ch.isspace():
            continue
        x = ord(ch)
        if not 33 <= x <= 126 or XLAT1[(x - 33 + n) % 94] not in "ji*p</vo":
            raise ValueError(f"invalid character at {n}")
        mem[n] = x
        n += 1
    for i in range(n, MEM):
        mem[i] = crazy(mem[i - 1], mem[i - 2])
    a = c = d = 0
    k = 0
    out = bytearray()
    for _ in range(max_steps):
        x = mem[c]
        if not 33 <= x <= 126:
            raise RuntimeError(f"executed a non-instruction at {c}")
        op = XLAT1[(x - 33 + c) % 94]
        if op == "j": d = mem[d]
        elif op == "i": c = mem[d]
        elif op == "*": a = mem[d] = rot(mem[d])
        elif op == "p": a = mem[d] = crazy(a, mem[d])
        elif op == "<": out.append(a % 256)
        elif op == "/":
            a = data[k] if k < len(data) else 59048
            k += 1
        elif op == "v": return bytes(out)
        mem[c] = ord(XLAT2[mem[c] - 33])
        c = (c + 1) % MEM
        d = (d + 1) % MEM
    if must_halt:
        raise RuntimeError("did not halt")
    return bytes(out)


def moves_to(a, target, code_pos, data_pos, depth=5):
    """Shortest list of (op, value) taking A to A % 256 == target.

    Breadth first over A, the only state that matters: each step's data cell
    is fresh, so the moves open at step s depend only on its position."""
    frontier = {a: []}
    seen = {a}
    for s in range(depth):
        nxt = {}
        vals = data_values(data_pos + s)
        for acc, path in frontier.items():
            for v in vals:
                for op, res in (("*", rot(v)), ("p", crazy(acc, v))):
                    if res in seen:
                        continue
                    seen.add(res)
                    p2 = path + [(op, v)]
                    if res % 256 == target:
                        return p2, res
                    nxt[res] = p2
        frontier = nxt
    return None, a


def build(line):
    text = (line + "\n").encode("utf-8")
    best = None
    for k in range(94):
        gap = raw_for("j", k) - k
        if best is None or gap > best[0]:
            best = (gap, k)
    gap, k = best
    D = raw_for("j", k)
    code = {i: raw_for("o", i) for i in range(k)}
    code[k] = raw_for("j", k)
    data = {}
    c, d, a = k + 1, D + 1, 0
    for b in text:
        if a % 256 != b:
            moves, _ = moves_to(a, b, c, d)
            if moves is None:
                raise RuntimeError(f"no short path to {b!r}")
            for op, v in moves:
                code[c] = raw_for(op, c)
                data[d] = v
                a = rot(v) if op == "*" else crazy(a, v)
                c += 1
                d += 1
        code[c] = raw_for("<", c)
        c += 1
        d += 1
    code[c] = raw_for("v", c)
    last_code = c
    if last_code >= D + 1:
        raise RuntimeError(f"code ({last_code + 1} cells) runs into its data at {D + 1}; "
                           "the line is too long for one data run")
    end = max(max(data) if data else 0, last_code) + 1
    cells = []
    for i in range(end):
        if i in code:
            cells.append(code[i])
        elif i in data:
            cells.append(data[i])
        else:
            cells.append(raw_for("o", i))
    return "".join(map(chr, cells))


def main():
    line = " ".join(sys.argv[1:]) or "Hello from Malbolge!"
    src = build(line)
    got = interpret(src)
    want = (line + "\n").encode("utf-8")
    if got != want:
        print(f"construction is wrong: printed {got!r}, wanted {want!r}", file=sys.stderr)
        return 1
    for i in range(0, len(src), 72):
        print(src[i:i + 72])
    print(f"{len(src)} characters; the reference interpreter prints {got!r} and halts",
          file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
