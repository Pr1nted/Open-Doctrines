# Hello from Malbolge

**Verified.** `tests/run_all.sh` builds it, loads it, and checks that it logs
`Hello from Malbolge!`.

A Malbolge interpreter, in C, compiled to WebAssembly as an ordinary Gearbox
mod. At load it runs [`hello.mal`](hello.mal), which prints one line and halts,
and writes each line the program prints to the game log.

```bash
./build.sh                                   # -> malbolge-hello.odmod
python3 make_hello.py "Any line you like" > hello.mal
```

This is a joke with a working punchline, not a binding. Malbolge was designed
to be as hard to program in as possible, and the only program it can
practically run is one a tool wrote. Nothing here calls anything but the log.

## Where hello.mal came from

Nobody writes Malbolge by hand. The first program that printed anything was
found in 1998 by a beam search over the interpreter. A plain search does badly
from scratch, though, and the reason says how to do better: Malbolge starts
with its code pointer and data pointer on the same cell, so the first
instruction that touches data overwrites the instruction running it, and
almost every program dies within a few steps.

[`make_hello.py`](make_hello.py) therefore builds the program rather than
searching for all of it:

1. Nops, then one `j` placed where it throws the data pointer furthest ahead.
   From then on both pointers advance together, so every instruction gets a
   data cell of its own that nothing else touches.
2. Each data cell may hold any of the eight characters that are a valid
   instruction at its position. That gives every step 16 moves: rotate one of
   eight values into the accumulator, or crazy-op it with one of eight. A
   breadth-first search finds the shortest run that makes the accumulator
   equal the next character, and `<` prints it.
3. `v` halts after the newline, so the program stops cleanly in any Malbolge
   interpreter, not only this one.

Then it runs the result through its own copy of the reference interpreter and
refuses to print it unless it says exactly the line. The program is 196
characters; most of them are data.

## The interpreter

`mod.c` follows the reference interpreter (Ben Olmstead, 1998): whitespace is
skipped on load, memory past the program is filled with the crazy operation,
every instruction is encrypted after it runs (a jump encrypts its target, the
reference's quirk), and EOF reads as 59048. Two differences, both about
stopping: memory past the program is filled only as far as anything reads it,
which gives the same values later, and a run stops after a million steps or
on a cell that is not an instruction, where the reference would spin forever.

`tests/malbolge_test.py` checks the translation tables against a program
nothing here wrote: [`cat.mal`](cat.mal), the cat program from
[esolangs.org](https://esolangs.org/wiki/Malbolge) (public domain), has to
load and echo its input. It also checks that `make_hello.py` still produces
the committed `hello.mal`.
