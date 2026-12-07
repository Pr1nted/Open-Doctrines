#!/usr/bin/env python3
"""Catch the campaign-script mistakes the engine only reports at run time.

    python3 tools/campaign_builders/lint.py                 # every campaign
    python3 tools/campaign_builders/lint.py path/campaign.txt ...

  * a `wait`, `waitUntil` or `dialog ... wait` inside an if/foreach/while
    block -- allowed only at a flow's top level
  * a `jump` or `spawn` to a label that does not exist
  * a label defined twice (a jump goes to the first; the second is dead)
  * blocks left open at the end of the file

Exits 1 if any script has a problem, so tests/run_all.sh can gate on it.
"""
import glob
import os
import re
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))

OPEN = re.compile(r"(if|foreach|while|repeat)\b")
CLOSE = {"endif", "next", "endwhile"}
WAIT = re.compile(r"(waitUntil\b|wait\s+\S+\s+turns?\b|dialog\s+\S+\s+wait\b)")


def lint(path):
    problems, labels, jumps, depth = [], {}, [], 0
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
            if OPEN.match(s):
                depth += 1
            elif s in CLOSE:
                depth -= 1
            elif depth > 0 and WAIT.match(s):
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
