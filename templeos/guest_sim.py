#!/usr/bin/env python3
"""A stand-in for the TempleOS client: reads turn.txt, writes orders.txt.

Two jobs.

**It is the reference client.** Whatever OpenDoc.HC ends up doing, it has to do
what this does: notice a turn it has not answered, parse the menus out of the
text, choose inside the budget, and write a line naming the turn it is for. This
is that contract in forty lines of Python, so the HolyC can be checked against
something executable rather than against prose.

**It is how the bridge is tested without TempleOS.** The bridge's own
--stub-player proves the engine side; this proves the part that matters more --
that a SEPARATE PROCESS, sharing nothing but a directory, can play a game. That
is exactly the guest's situation, minus the disk image.

    python3 templeos/guest_sim.py --dir /tmp/odbridge --turns 6
"""
from __future__ import annotations

import argparse
import os
import pathlib
import random
import sys
import time

def _digits_end(s, i):
    """End of the run of digits starting at i (i itself if there is none)."""
    while i < len(s) and s[i].isdecimal():
        i += 1
    return i


def find_items(s):
    """Every `L:N name` menu item, as (L, N, name) strings, left to right.

    L is one of e/p/w/n and N is digits. The name runs to the first point where
    two whitespace characters are followed by the next `L:` and a digit, or
    where only whitespace is left; it never crosses a newline.
    """
    out, i = [], 0
    while i < len(s):
        n_end = _digits_end(s, i + 2)
        if (s[i] in "epwn" and s.startswith(":", i + 1) and n_end > i + 2
                and s.startswith(" ", n_end)):
            start = n_end + 1
            p = start + 1
            while p <= len(s) and s[p - 1] != "\n":
                if ((s[p:p + 2].isspace() and len(s[p:p + 2]) == 2
                     and s[p + 2:p + 3] in ("e", "p", "w", "n")
                     and s.startswith(":", p + 3) and s[p + 4:p + 5].isdecimal())
                        or not s[p:].strip()):
                    break
                p += 1
            if p <= len(s) and s[p - 1] != "\n":
                out.append((s[i], s[i + 2:n_end], s[start:p]))
                i = p
                continue
        i += 1
    return out


def match_menu(line):
    """("economy" etc., the rest) for "[AGENT] <menu> <items>", or None."""
    for name in ("economy", "politics", "war", "navy"):
        head = "[AGENT] " + name
        if line.startswith(head):
            i = j = len(head)
            while j < len(line) and line[j].isspace():
                j += 1
            rest = line[j:]
            if rest.endswith("\n"):
                rest = rest[:-1]
            if j > i and "\n" not in rest:
                return name, rest
            return None
    return None


def match_budget(line):
    """The four digit strings of "[AGENT] budget e:N p:N w:N n:N", or None."""
    head = "[AGENT] budget"
    if not line.startswith(head):
        return None
    i, got = len(head), []
    for letter in "epwn":
        if not line.startswith(" " + letter + ":", i):
            return None
        j = _digits_end(line, i + 3)
        if j == i + 3:
            return None
        got.append(line[i + 3:j])
        i = j
    return tuple(got)


def match_head(head):
    """The digits of "#  turn  N", or None."""
    if not head.startswith("#"):
        return None
    i = 1
    while i < len(head) and head[i].isspace():
        i += 1
    if not head.startswith("turn", i):
        return None
    i = j = i + 4
    while j < len(head) and head[j].isspace():
        j += 1
    k = _digits_end(head, j)
    return head[j:k] if j > i and k > j else None

LETTER = {"economy": "e", "politics": "p", "war": "w", "navy": "n"}


def read_turn(path: pathlib.Path):
    """The turn on offer, or None if there is not a complete one to answer.

    Anything half-written reads as "not yet": the bridge renames turn.txt into
    place so this should not happen, but a guest reading a filesystem image the
    host is writing underneath it is exactly where it would.
    """
    try:
        text = path.read_text(encoding="ascii", errors="replace")
    except (FileNotFoundError, PermissionError):
        return None
    head, _, body = text.partition("\n")
    m = match_head(head.strip())
    if not m or "[AGENT] waiting" not in body:
        return None
    menus, budget = {}, {"e": 3, "p": 3, "w": 3, "n": 3}
    for line in body.splitlines():
        if mm := match_menu(line):
            menus[mm[0]] = [(int(n), name.strip()) for _, n, name in find_items(mm[1])]
        elif bm := match_budget(line):
            budget = dict(zip("epwn", (int(x) for x in bm)))
    return int(m), menus, budget


def choose(menus, budget, rng) -> str:
    picks = []
    for key, letter in LETTER.items():
        items = menus.get(key, [])
        doing = [n for n, _ in items if n != 0]
        if not items:
            continue
        if not doing or rng.random() < 0.2:
            if any(n == 0 for n, _ in items):
                picks.append(f"{letter}:0")
            continue
        take = min(len(doing), budget.get(letter, 3), rng.randint(1, 2))
        picks += [f"{letter}:{n}" for n in rng.sample(doing, take)]
    return ", ".join(picks)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--dir", required=True)
    ap.add_argument("--turns", type=int, default=6, help="stop after this many")
    ap.add_argument("--seed", type=int, default=7)
    ap.add_argument("--timeout", type=float, default=120.0)
    ap.add_argument("--quiet", action="store_true")
    ap.add_argument("--plant-stale", action="store_true",
                    help="before each real answer, drop an orders.txt for a turn "
                         "that is not on offer -- the bridge must ignore it")
    a = ap.parse_args()

    d = pathlib.Path(a.dir)
    turn_file, order_file = d / "turn.txt", d / "orders.txt"
    rng = random.Random(a.seed)
    answered: set[int] = set()
    deadline = time.time() + a.timeout

    while len(answered) < a.turns and time.time() < deadline:
        got = read_turn(turn_file)
        if got is None or got[0] in answered:
            time.sleep(0.05)
            continue
        turn_no, menus, budget = got

        # ── THE STALE FILE, PLANTED WHERE IT CAN ACTUALLY BE READ ──
        #
        # Planting one before the game starts proves nothing: the bridge clears
        # orders.txt when it starts, so it is gone before the first turn. It has
        # to land DURING a turn the bridge is waiting on. The pause is longer
        # than the bridge's poll so the file is guaranteed to be seen rather
        # than raced past -- a test that only sometimes exercises the thing it
        # is named after is worse than no test.
        if a.plant_stale:
            tmp = order_file.with_suffix(".part")
            tmp.write_text("# turn 9999\nSTALE:0\n", encoding="ascii")
            os.replace(tmp, order_file)
            time.sleep(0.4)

        tokens = choose(menus, budget, rng)
        # Named with its turn, and renamed into place: the bridge refuses a file
        # for a turn it is not on, which is the whole defence against replaying
        # a leftover answer.
        tmp = order_file.with_suffix(".part")
        tmp.write_text(f"# turn {turn_no}\n{tokens}\n", encoding="ascii")
        os.replace(tmp, order_file)
        answered.add(turn_no)
        if not a.quiet:
            print(f"guest: turn {turn_no} -> {tokens!r}")

    if len(answered) < a.turns:
        print(f"guest: only answered {len(answered)}/{a.turns} before the timeout",
              file=sys.stderr)
        return 1
    print(f"guest: answered {len(answered)} turn(s)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
