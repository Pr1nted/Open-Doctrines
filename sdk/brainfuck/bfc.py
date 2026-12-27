#!/usr/bin/env python3
"""bfc -- compile a Brainfuck program into a Gearbox mod.

    python3 bfc.py hello.bf -o mod.wat [--manifest MANIFEST.json]
    python3 bfc.py --text "Hello"        # print Brainfuck that writes "Hello"

Brainfuck has eight commands and two of them are I/O: `.` writes the byte
under the head and `,` reads one. That is enough for a mod, if the bytes mean
something on the other side. Here they do (the full contract is README.md):

  * Output is cut into lines. A finished line (byte 10) is written to the game
    log -- or, inside @draw, drawn on the mod's panel, one row per line.
  * A line that starts with `?` is a question to the game, not output:
    `?turn` and `?countries`. The answer is queued as input, decimal and
    newline-terminated, for `,` to read. Needs GameState.Read in the manifest.
  * In @pre_turn and @post_turn the input starts with the turn number.
  * `,` with nothing left to read gives 0, so `,[.,]` echoes everything queued.

A file is divided into hooks by lines that start with `@`:

    @title My Panel      the panel's title (with @draw)
    @load                runs once, when the mod is enabled
    @pre_turn            before each turn
    @post_turn           after each turn
    @draw                every frame the panel is on screen

Code before the first hook belongs to @load, so a classic Brainfuck program
with no `@` lines at all is already a working mod that writes once, at load.

The tape is 32768 cells of one byte, wrapping at both ends and kept between
hooks, so a program can count turns. The game's fuel limit is the only thing
that stops a loop that never ends; a mod that runs out is disabled.

Output is WebAssembly text. build.sh assembles it with wat2wasm or wasm-tools,
the same as sdk/wat, and packs the .odmod.
"""

import json
import sys

HOOKS = ("load", "pre_turn", "post_turn", "draw")
TAPE = 32768            # cells; a power of two so a move is one AND
TAPE_BASE = 32768       # the tape is the upper half of the one memory page
OUT_BASE, OUT_MAX = 1024, 511
IN_BASE, IN_MAX = 1536, 511
NUM_BASE = 2048         # scratch for writing a number's digits
TITLE_BASE = 0
WORDS = {"turn": 256, "countries": 272}


class BfError(Exception):
    pass


def split_hooks(text):
    """Return ({hook: [(line, col, char)]}, title)."""
    sections = {}
    title = "Brainfuck"
    current = "load"
    for lineno, line in enumerate(text.split("\n"), 1):
        stripped = line.lstrip()
        if stripped.startswith("@"):
            word, _, rest = stripped[1:].partition(" ")
            word = word.strip()
            if word == "title":
                title = rest.strip() or title
                continue
            if word not in HOOKS:
                raise BfError(f"line {lineno}: unknown directive @{word} "
                              f"(expected @title or one of: "
                              + ", ".join("@" + h for h in HOOKS) + ")")
            if word in sections and sections[word]:
                raise BfError(f"line {lineno}: @{word} appears twice")
            current = word
            sections.setdefault(current, [])
            continue
        for col, ch in enumerate(line, 1):
            if ch in "+-<>[].,":
                sections.setdefault(current, []).append((lineno, col, ch))
    return sections, title


def fold(code):
    """Brainfuck commands to ops: runs merged, [-] and [+] made one store."""
    ops = []
    i = 0
    while i < len(code):
        line, col, ch = code[i]
        if ch == "[" and i + 2 < len(code) and code[i + 1][2] in "+-" \
                and code[i + 2][2] == "]":
            ops.append(("zero", 0, line, col))
            i += 3
            continue
        if ch in "+-<>":
            step = 0
            kind = "add" if ch in "+-" else "move"
            while i < len(code) and code[i][2] in ("+-" if kind == "add" else "<>"):
                step += 1 if code[i][2] in "+>" else -1
                i += 1
            if step:
                ops.append((kind, step, line, col))
            continue
        ops.append((ch, 0, line, col))
        i += 1
    return ops


def emit_body(ops, hook):
    out = []
    depth = 0
    opened = []
    label = 0
    pad = "    "
    cell = f"(i32.load8_u offset={TAPE_BASE} (global.get $p))"
    for kind, n, line, col in ops:
        ind = pad * (depth + 2)
        if kind == "add":
            out.append(f"{ind}(i32.store8 offset={TAPE_BASE} (global.get $p) "
                       f"(i32.add {cell} (i32.const {n % 256})))")
        elif kind == "move":
            out.append(f"{ind}(global.set $p (i32.and (i32.add (global.get $p) "
                       f"(i32.const {n % TAPE})) (i32.const {TAPE - 1})))")
        elif kind == "zero":
            out.append(f"{ind}(i32.store8 offset={TAPE_BASE} (global.get $p) (i32.const 0))")
        elif kind == ".":
            out.append(f"{ind}(call $put {cell})")
        elif kind == ",":
            out.append(f"{ind}(i32.store8 offset={TAPE_BASE} (global.get $p) (call $get))")
        elif kind == "[":
            opened.append((label, line, col))
            out.append(f"{ind}(block $b{label} (loop $l{label}")
            out.append(f"{ind}{pad}(br_if $b{label} (i32.eqz {cell}))")
            label += 1
            depth += 1
        elif kind == "]":
            if not opened:
                raise BfError(f"@{hook}, line {line} col {col}: ] with no matching [")
            l, _, _ = opened.pop()
            depth -= 1
            ind = pad * (depth + 2)
            out.append(f"{ind}{pad}(br $l{l})))")
    if opened:
        _, line, col = opened[-1]
        raise BfError(f"@{hook}, line {line} col {col}: [ is never closed")
    return out


def wat_string(s):
    out = []
    for b in s.encode("utf-8"):
        if 32 <= b < 127 and b not in (34, 92):
            out.append(chr(b))
        else:
            out.append("\\%02x" % b)
    return "".join(out)


def compile_bf(text, modules):
    sections, title = split_hooks(text)
    ui = "draw" in sections
    gs = "GameState.Read" in modules
    if ui and "UI" not in modules:
        raise BfError("the program has a @draw section but MANIFEST.json does "
                      "not declare UI; add \"UI\" to its modules")
    if "UI" in modules and not ui:
        raise BfError("MANIFEST.json declares UI but the program has no @draw "
                      "section; remove \"UI\" from its modules, or add @draw")
    title_bytes = title.encode("utf-8")[:200]
    w = []
    a = w.append
    a(";; Generated by sdk/brainfuck/bfc.py. Edit the .bf file, not this one.")
    a("(module")
    a('  (import "gearbox:core" "log" (func $log (param i32 i32 i32)))')
    if ui:
        a('  (import "gearbox:ui" "panel_register" (func $panel_register (param i32 i32 i32 i32) (result i32)))')
        a('  (import "gearbox:ui" "draw_text" (func $draw_text (param i32 i32 i32 i32 i32 i32)))')
    if gs:
        a('  (import "gearbox:gamestate.read" "turn_number" (func $turn_number (result i32)))')
        a('  (import "gearbox:gamestate.read" "country_count" (func $country_count (result i32)))')
    a("  (memory (export \"memory\") 1)")
    a(f'  (data (i32.const {TITLE_BASE}) "{wat_string(title_bytes.decode("utf-8", "ignore"))}")')
    for word, at in WORDS.items():
        a(f'  (data (i32.const {at}) "{word}")')
    for g in ("p", "outlen", "inpos", "inlen", "panel", "drawing", "row"):
        a(f"  (global ${g} (mut i32) (i32.const 0))")

    # put: one output byte. A newline finishes the line.
    a("  (func $put (param $b i32)")
    a("    (if (i32.eq (local.get $b) (i32.const 10)) (then (call $flush) (return)))")
    a(f"    (if (i32.lt_u (global.get $outlen) (i32.const {OUT_MAX})) (then")
    a(f"      (i32.store8 offset={OUT_BASE} (global.get $outlen) (local.get $b))")
    a("      (global.set $outlen (i32.add (global.get $outlen) (i32.const 1))))))")

    # get: one input byte, 0 once the queue is empty.
    a("  (func $get (result i32) (local $b i32)")
    a("    (if (i32.ge_u (global.get $inpos) (global.get $inlen)) (then (return (i32.const 0))))")
    a(f"    (local.set $b (i32.load8_u offset={IN_BASE} (global.get $inpos)))")
    a("    (global.set $inpos (i32.add (global.get $inpos) (i32.const 1)))")
    a("    (local.get $b))")

    # push: append one byte to the input queue, compacting it first if drained.
    a("  (func $push (param $b i32)")
    a("    (if (i32.ge_u (global.get $inpos) (global.get $inlen)) (then")
    a("      (global.set $inpos (i32.const 0)) (global.set $inlen (i32.const 0))))")
    a(f"    (if (i32.lt_u (global.get $inlen) (i32.const {IN_MAX})) (then")
    a(f"      (i32.store8 offset={IN_BASE} (global.get $inlen) (local.get $b))")
    a("      (global.set $inlen (i32.add (global.get $inlen) (i32.const 1))))))")

    # answer: queue an unsigned number in decimal, then a newline.
    a("  (func $answer (param $n i32) (local $k i32)")
    a("    (loop $digits")
    a(f"      (i32.store8 offset={NUM_BASE} (local.get $k)")
    a("        (i32.add (i32.const 48) (i32.rem_u (local.get $n) (i32.const 10))))")
    a("      (local.set $k (i32.add (local.get $k) (i32.const 1)))")
    a("      (local.set $n (i32.div_u (local.get $n) (i32.const 10)))")
    a("      (br_if $digits (i32.ne (local.get $n) (i32.const 0))))")
    a("    (loop $copy")
    a("      (local.set $k (i32.sub (local.get $k) (i32.const 1)))")
    a(f"      (call $push (i32.load8_u offset={NUM_BASE} (local.get $k)))")
    a("      (br_if $copy (i32.ne (local.get $k) (i32.const 0))))")
    a("    (call $push (i32.const 10)))")

    # is: does the finished line, after its "?", equal the word at $at?
    a("  (func $is (param $at i32) (param $len i32) (result i32) (local $i i32)")
    a("    (if (i32.ne (global.get $outlen) (i32.add (local.get $len) (i32.const 1)))")
    a("      (then (return (i32.const 0))))")
    a("    (block $done (loop $each")
    a("      (br_if $done (i32.ge_u (local.get $i) (local.get $len)))")
    a(f"      (if (i32.ne (i32.load8_u offset={OUT_BASE + 1} (local.get $i))")
    a("                  (i32.load8_u (i32.add (local.get $at) (local.get $i))))")
    a("        (then (return (i32.const 0))))")
    a("      (local.set $i (i32.add (local.get $i) (i32.const 1)))")
    a("      (br $each)))")
    a("    (i32.const 1))")

    # flush: a finished line is a question, a panel row or a log line.
    a("  (func $flush")
    a(f"    (if (i32.and (i32.ne (global.get $outlen) (i32.const 0))")
    a(f"                 (i32.eq (i32.load8_u (i32.const {OUT_BASE})) (i32.const 63))) (then")
    if gs:
        a(f"      (if (call $is (i32.const {WORDS['turn']}) (i32.const 4))")
        a("        (then (call $answer (call $turn_number)))")
        a(f"        (else (if (call $is (i32.const {WORDS['countries']}) (i32.const 9))")
        a("          (then (call $answer (call $country_count)))")
        a("          (else (call $push (i32.const 63)) (call $push (i32.const 10))))))")
    else:
        a("      (call $push (i32.const 63)) (call $push (i32.const 10))")
    a("      (global.set $outlen (i32.const 0)) (return)))")
    if ui:
        a("    (if (i32.ne (global.get $drawing) (i32.const 0)) (then")
        a("      (call $draw_text (global.get $drawing) (i32.const 8)")
        a("        (i32.add (i32.const 8) (i32.mul (global.get $row) (i32.const 18)))")
        a(f"        (i32.const 0xE6E6E6FF) (i32.const {OUT_BASE}) (global.get $outlen))")
        a("      (global.set $row (i32.add (global.get $row) (i32.const 1)))")
        a("      (global.set $outlen (i32.const 0)) (return)))")
    a("    (if (i32.ne (global.get $outlen) (i32.const 0)) (then")
    a(f"      (call $log (i32.const 1) (i32.const {OUT_BASE}) (global.get $outlen))))")
    a("    (global.set $outlen (i32.const 0)))")

    # A hook that ends mid-line still says what it had: flush the remainder.
    a("  (func $finish (if (i32.ne (global.get $outlen) (i32.const 0)) (then (call $flush))))")
    a("  (func $fresh (global.set $inpos (i32.const 0)) (global.set $inlen (i32.const 0)))")

    for hook in HOOKS:
        if hook not in sections:
            continue
        a(f"  (func $run_{hook}")
        w.extend(emit_body(fold(sections[hook]), hook))
        a("  )")

    a("  (func (export \"mod_load\") (result i32)")
    if ui:
        a(f"    (global.set $panel (call $panel_register (i32.const {TITLE_BASE}) "
          f"(i32.const {len(title_bytes)}) (i32.const 260) (i32.const 140)))")
    a("    (call $fresh)")
    if "load" in sections:
        a("    (call $run_load) (call $finish)")
    a("    (i32.const 0))")
    for hook in ("pre_turn", "post_turn"):
        if hook in sections:
            a(f"  (func (export \"mod_{hook}\") (param $turn i32)")
            a(f"    (call $fresh) (call $answer (local.get $turn)) (call $run_{hook}) (call $finish))")
    if ui:
        a("  (func (export \"mod_draw_panel\") (param $panel i32) (param $w i32) (param $h i32)")
        a("    (global.set $drawing (local.get $panel)) (global.set $row (i32.const 0))")
        a("    (call $fresh) (call $run_draw) (call $finish)")
        a("    (global.set $drawing (i32.const 0)))")
    a(")")
    return "\n".join(w) + "\n"


def text_to_bf(s):
    """Brainfuck that writes s, using one cell and relative steps.

    Not the shortest possible program, and not meant to be: it is the plain
    one, each character reached from the last by a run of + or -, with a
    multiply loop where the step is large. Good enough to write lines for a
    mod, and readable enough to edit afterwards.
    """
    out = []
    cur = 0
    for b in s.encode("utf-8"):
        d = (b - cur) % 256
        if d > 128:
            d -= 256
        n = abs(d)
        sign = "+" if d > 0 else "-"
        if n >= 16:
            # cell[1] = q; loop q times adding f; then the remainder
            f = 1
            best = None
            for f in range(2, 17):
                q, r = divmod(n, f)
                cost = q + f + r + 6
                if best is None or cost < best[0]:
                    best = (cost, f, q, r)
            _, f, q, r = best
            out.append(">" + "+" * q + "[<" + sign * f + ">-]<" + sign * r)
        else:
            out.append(sign * n)
        out.append(".")
        cur = b
    return "".join(out)


def main(argv):
    if len(argv) >= 2 and argv[0] == "--text":
        print(text_to_bf(" ".join(argv[1:]).replace("\\n", "\n")))
        return 0
    src = None
    out = None
    manifest = None
    i = 0
    while i < len(argv):
        if argv[i] == "-o" and i + 1 < len(argv):
            out = argv[i + 1]; i += 2
        elif argv[i] == "--manifest" and i + 1 < len(argv):
            manifest = argv[i + 1]; i += 2
        elif src is None and not argv[i].startswith("-"):
            src = argv[i]; i += 1
        else:
            print(__doc__.strip().split("\n\n")[1], file=sys.stderr)
            return 2
    if src is None:
        print(__doc__.strip().split("\n\n")[1], file=sys.stderr)
        return 2
    modules = ["Core"]
    if manifest:
        with open(manifest, encoding="utf-8") as f:
            modules = json.load(f).get("modules", ["Core"])
    with open(src, encoding="utf-8") as f:
        text = f.read()
    try:
        wat = compile_bf(text, modules)
    except BfError as e:
        print(f"{src}: {e}", file=sys.stderr)
        return 1
    if out:
        with open(out, "w", encoding="utf-8") as f:
            f.write(wat)
    else:
        sys.stdout.write(wat)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
