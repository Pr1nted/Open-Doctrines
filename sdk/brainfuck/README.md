# Brainfuck

**Verified.** `tests/run_all.sh` builds the example, loads it, draws its
panel, runs two turns through it and checks every line it says. It also checks
that a plain Brainfuck program with no hooks still works as a mod, and that a
loop that never ends is stopped.

Brainfuck has eight commands, and two of them are I/O: `.` writes the byte
under the head and `,` reads one. `bfc.py` compiles a program to WebAssembly
and gives those two bytes a meaning on the other side. It is a novelty, but
not a joke binding: the mod it makes is an ordinary Gearbox mod, held to the
same sandbox, capabilities and fuel limit as one written in Rust.

```bash
./build.sh                                  # hello.bf -> hello-brainfuck.odmod
./build.sh mine.bf MANIFEST.json mine.odmod
python3 bfc.py --text "Hello"               # Brainfuck that writes "Hello"
```

`build.sh` needs `python3` and a WebAssembly text assembler: `wat2wasm` (wabt)
or `wasm-tools`, the same as [`sdk/wat`](../wat).

## What the bytes mean

**Output is lines.** Bytes collect until a newline (10). A finished line is
written to the game log, or, inside `@draw`, drawn on the mod's panel, one
row per line. A hook that ends mid-line still sends what it had.

**A line that starts with `?` is a question, not output.** The answer is
queued as input, in decimal, ending in a newline:

| Question | Answer |
|---|---|
| `?turn` | the current turn |
| `?countries` | how many countries the world has |
| anything else | `?` |

Questions need `GameState.Read` in the manifest. Without it, every question
is answered `?`.

**Input is that queue.** In `@pre_turn` and `@post_turn` it starts with the
turn number. `,` with nothing left gives 0, so `,[.,]` echoes everything
queued, newline included, and stops.

## Hooks

A line starting with `@` is a directive. Everything else follows Brainfuck's
own rule: the eight commands are code and every other character is a comment.

```
@title My Panel    the panel's title
@load              once, when the mod is enabled
@pre_turn          before each turn
@post_turn         after each turn
@draw              every frame the panel is on screen
```

Code before the first hook belongs to `@load`. So a classic Brainfuck program
with no `@` lines at all is already a mod: it writes once, at load.

## The machine

- 32768 cells of one byte, wrapping on overflow. The head wraps at both ends.
- **The tape is kept between hooks.** That is how a program counts turns. It
  is also why every text run in `hello.bf` begins `[-]`: the cell it starts
  on holds whatever the last hook left there.
- `--text` output uses the cell to the right as a loop counter. It must be
  zero, and is zero again afterwards.
- The manifest's `fuelPerTurn` caps each call. A loop that never ends is
  stopped with "instruction limit exceeded", and the game disables the mod.

## The manifest decides the imports

`bfc.py` reads `MANIFEST.json` and imports only what it declares:

- `UI` exactly when the program has a `@draw` section. Either one without the
  other is refused at compile time, so revoking UI in the mod menu really
  does refuse the mod rather than leave it holding a capability it never used.
- `GameState.Read` when declared, for the questions.

Core is always there: it is where the log is.

## Writing one

Text is tedious to write by hand, so `bfc.py --text` writes it for you, and
`hello.bf` was put together that way: each run of `+`, `-` and loops came
from `--text`, and the comments around them say what they write. Comments
cannot use `.` `,` `-` `+` `<` `>` `[` `]`, since those are all commands.
`hello.bf` avoids them; it is the place to look first.
