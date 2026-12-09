#!/usr/bin/env python3
"""Wrap drawn string literals in T(), so they go through the language table.

Extracting the strings is only half of it. `DrawText("Play Singleplayer", ...)`
still draws the English literal however complete the German file is -- the call
has to ask. This does that edit mechanically, on the files it is given:

    DrawText("Back", x, y, s, c)      ->  DrawText(T("Back"), x, y, s, c)
    MeasureText("Back", s)            ->  MeasureText(T("Back"), s)

Only literals that are already keys in data/lang/en.json are touched, so a
filename or a format string that happens to sit in a drawing call is left
exactly as it was. Anything already wrapped is skipped, so this is safe to run
twice.

    python3 tools/i18n_wrap.py src/Game_Menus.cpp [more files...]
    python3 tools/i18n_wrap.py --dry src/Game_Menus.cpp
"""

import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)

CALLS = ("DrawText", "MeasureText")


def is_word(c):
    return c.isalnum() or c == "_"


def literal_end(line, j):
    """Index just past the C string literal that opens at line[j], or -1."""
    if line[j:j + 1] != '"':
        return -1
    j += 1
    while j < len(line):
        if line[j] == '"':
            return j + 1
        if line[j] == "\\":
            if j + 1 >= len(line) or line[j + 1] == "\n":
                return -1
            j += 2
        else:
            j += 1
    return -1


def replace_calls(line, sub):
    """Each CALL( "literal" in line, where CALL starts a word, replaced by
    sub(call, literal, whole_match); scans left to right, no overlaps."""
    out, done, i = [], 0, 0
    while i < len(line):
        end = -1
        if i == 0 or not is_word(line[i - 1]):
            for call in CALLS:
                if line.startswith(call + "(", i):
                    j = i + len(call) + 1
                    while j < len(line) and line[j].isspace():
                        j += 1
                    end = literal_end(line, j)
                    if end >= 0:
                        break
        if end < 0:
            i += 1
            continue
        out.append(line[done:i])
        out.append(sub(call, line[j:end], line[i:end]))
        done = i = end
    out.append(line[done:])
    return "".join(out)


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    dry = "--dry" in sys.argv
    if not args:
        print(__doc__)
        return 2

    en = json.load(open(os.path.join(ROOT, "data", "lang", "en.json"), encoding="utf-8"))

    # DrawText( "literal"  -- the literal must be the FIRST argument, because
    # that is the one that is drawn. A literal later in the call is a font name
    # or a fallback and none of this applies to it.

    total = 0
    for path in args:
        text = open(path, encoding="utf-8").read()
        out_lines = []
        n = 0
        for line in text.split("\n"):
            stripped = line.lstrip()
            if stripped.startswith(("//", "*", "/*")):
                out_lines.append(line)
                continue

            def sub(call, lit, whole):
                nonlocal n
                try:
                    value = json.loads(lit)
                except ValueError:
                    return whole
                if value not in en:
                    return whole
                n += 1
                return f"{call}(T({lit})"

            out_lines.append(replace_calls(line, sub))
        if n and not dry:
            open(path, "w", encoding="utf-8").write("\n".join(out_lines))
        print(f"{'would wrap' if dry else 'wrapped'} {n:4d}  {os.path.relpath(path, ROOT)}")
        total += n
    print(f"{total} call(s)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
