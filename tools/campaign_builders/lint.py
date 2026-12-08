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
import re
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))

OPEN = re.compile(r"(if|foreach|while|repeat)\b")
CLOSE = {"endif", "next", "endwhile"}
WAIT = re.compile(r"(waitUntil\b|wait\s+\S+\s+turns?\b|dialog\s+\S+\s+wait\b)")


CHOICE = re.compile(r'dialog\.choice\s*[!=]=\s*"([^"]+)"')
OPTION = re.compile(r"^>.*->\s*(\S+)\s*$", re.M)


def offered(path, name):
    """The option keys dialog/en/NAME.oddlg offers, or None if it is missing."""
    d = os.path.join(os.path.dirname(os.path.dirname(path)), "dialog", "en", name + ".oddlg")
    if not os.path.exists(d):
        return None
    with open(d, encoding="utf-8") as fh:
        return set(OPTION.findall(fh.read()))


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
            for key in CHOICE.findall(s):
                if last_dialog and last_dialog[1] is not None and key not in last_dialog[1]:
                    problems.append(f"{path}:{i}: {last_dialog[0]}.oddlg offers no '{key}' "
                                    f"(it offers {', '.join(sorted(last_dialog[1])) or 'nothing'})")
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
