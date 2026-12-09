#!/usr/bin/env python3
"""Catch the campaign-script mistakes the engine only reports at run time.

    python3 tools/campaign_builders/lint.py                 # every campaign
    python3 tools/campaign_builders/lint.py path/campaign.txt ...

  * a `wait`, `waitUntil` or `dialog ... wait` inside an if/foreach/while
    block -- allowed only at a flow's top level
  * a `jump` or `spawn` to a label that does not exist
  * a label defined twice (a jump goes to the first; the second is dead)
  * blocks left open at the end of the file
  * a `dialog.choice == "key"` after `dialog NAME wait` naming a key that
    NAME.oddlg does not offer -- a typo there silently takes the first option
  * a `dialog NAME` with no dialog/en/NAME.oddlg

Exits 1 if any script has a problem, so tests/run_all.sh can gate on it.
"""
import glob
import os
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))

OPEN = {"if", "foreach", "while", "repeat"}
CLOSE = {"endif", "next", "endwhile"}


def is_word(c):
    return c.isalnum() or c == "_"


def first_word(s):
    """The run of word characters s starts with ("" if none)."""
    k = 0
    while k < len(s) and is_word(s[k]):
        k += 1
    return s[:k]


def skip(s, j, space):
    """Index of the first character at or after j that is not (space=True)
    or is (space=False) whitespace."""
    while j < len(s) and s[j].isspace() == space:
        j += 1
    return j


def opens_block(s):
    return first_word(s) in OPEN


def is_wait(s):
    """waitUntil..., wait N turn(s)..., dialog NAME wait..."""
    if first_word(s) == "waitUntil":
        return True
    for head, tails in (("wait", ("turns", "turn")), ("dialog", ("wait",))):
        if not s.startswith(head):
            continue
        a = len(head)
        b = skip(s, a, True)            # spaces
        c = skip(s, b, False)           # the word in the middle
        d = skip(s, c, True)            # spaces
        if a < b < c < d:
            for tail in tails:
                end = d + len(tail)
                if s.startswith(tail, d) and (end >= len(s) or not is_word(s[end])):
                    return True
    return False


def choice_keys(s):
    """Every key in a `dialog.choice == "key"` / `!= "key"` test in s."""
    keys = []
    tag = "dialog.choice"
    i = s.find(tag)
    while i >= 0:
        j = skip(s, i + len(tag), True)
        nxt = i + 1
        if s[j:j + 1] in ("!", "=") and s[j + 1:j + 2] == "=":
            j = skip(s, j + 2, True)
            close = s.find('"', j + 1) if s[j:j + 1] == '"' else -1
            if close > j + 1:
                keys.append(s[j + 1:close])
                nxt = close + 1
        i = s.find(tag, nxt)
    return keys


def option_target_after(text, j):
    """(target, end) if text[j:] is spaces, one word, then spaces up to the end
    of a line -- the spaces may be line breaks, so a target left alone on the
    next line still counts. end is where that line ends. None otherwise."""
    a = skip(text, j, True)
    b = skip(text, a, False)
    if a == b:
        return None
    c, last_newline = b, -1
    while c < len(text) and text[c].isspace():
        if text[c] == "\n":
            last_newline = c
        c += 1
    if c == len(text):
        return text[a:b], c
    if last_newline >= 0:
        return text[a:b], last_newline
    return None


def option_targets(text):
    """The target of every "> Label -> target" line: the word after the last
    "->" on the line that is followed by nothing but that one word."""
    targets = []
    start = 0                                   # of the current line
    while start <= len(text):
        end = text.find("\n", start)
        if end < 0:
            end = len(text)
        hit = None
        if text.startswith(">", start):
            k = text.rfind("->", start + 1, end)
            while k >= 0 and not hit:
                hit = option_target_after(text, k + 2)
                k = text.rfind("->", start + 1, k + 1)
        if hit:
            targets.append(hit[0])
            # The match may have run on past this line; carry on from the
            # first line that starts at or after where it stopped.
            stop = hit[1]
            if stop == 0 or text[stop - 1] == "\n":
                start = stop
                continue
            end = text.find("\n", stop)
            if end < 0:
                break
        start = end + 1
    return targets


def offered(path, name):
    """The option keys dialog/en/NAME.oddlg offers, or None if it is missing."""
    d = os.path.join(os.path.dirname(os.path.dirname(path)), "dialog", "en", name + ".oddlg")
    if not os.path.exists(d):
        return None
    with open(d, encoding="utf-8") as fh:
        return set(option_targets(fh.read()))


def lint(path):
    problems, labels, jumps, depth = [], {}, [], 0
    last_dialog = None
    with open(path, encoding="utf-8") as fh:
        for i, line in enumerate(fh, 1):
            s = line.split("#", 1)[0].strip() if not line.lstrip().startswith("#OD") else ""
            if not s:
                continue
            if s.startswith("label "):
                name = s.split()[1]
                if name in labels:
                    problems.append(f"{path}:{i}: label {name} already defined on line {labels[name]}")
                labels.setdefault(name, i)
            if s.startswith(("jump ", "spawn ")):
                jumps.append((i, s.split()[1]))
            if s.startswith("dialog "):
                name = s.split()[1]
                opts = offered(path, name)
                if opts is None and os.path.isdir(os.path.join(os.path.dirname(os.path.dirname(path)), "dialog")):
                    problems.append(f"{path}:{i}: no dialog/en/{name}.oddlg")
                last_dialog = (name, opts)
            elif s.startswith("label "):
                last_dialog = None       # a choice after a label may be any dialogue's
            for key in choice_keys(s):
                if last_dialog and last_dialog[1] is not None and key not in last_dialog[1]:
                    problems.append(f"{path}:{i}: {last_dialog[0]}.oddlg offers no '{key}' "
                                    f"(it offers {', '.join(sorted(last_dialog[1])) or 'nothing'})")
            if opens_block(s):
                depth += 1
            elif s in CLOSE:
                depth -= 1
            elif depth > 0 and is_wait(s):
                problems.append(f"{path}:{i}: wait inside a block (top level only): {s}")
    for i, t in jumps:
        if t not in labels:
            problems.append(f"{path}:{i}: no label {t}")
    if depth != 0:
        problems.append(f"{path}: {depth} block(s) left open at the end")
    return problems


def main():
    paths = sys.argv[1:] or sorted(glob.glob(os.path.join(
        ROOT, "tools", "data", "campaigns", "*", "scripts", "*.txt")))
    problems = []
    for p in paths:
        problems += lint(p)
    for p in problems:
        print(p)
    print(f"{len(paths)} campaign script(s), {len(problems)} problem(s)")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
