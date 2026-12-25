#!/usr/bin/env python3
"""Every OD_* environment variable the code reads is listed in docs/env-vars.md.

There were 373 of them, read from 80-odd files, and no list anywhere. Each one
is a hidden second version of the game -- the bench only exercises the
default -- and most were AI experiments that outlived their result. The list
is the one place to look up what a variable does; this check keeps it from
going stale the way the code did.

    python3 tools/check_env_vars.py            # fail on unlisted or stale names
    python3 tools/check_env_vars.py --list     # print every name the code reads

A variable counts as read when its name is a string literal passed to one of
READERS. No regex (see AGENTS.md): the scan is str.find over each file.
"""
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DOC = os.path.join(ROOT, "docs", "env-vars.md")
SCAN = ["src", "tests", "tools", "net/src", "main.cpp"]
SKIP = ("/.claude/", "/build", "/cmake-build", "/node_modules", "/_deps", "/mygrant/")
EXTS = (".cpp", ".h", ".c", ".hpp", ".mm")
READERS = ("OD_ENV(", "getenv(", "devEnv(", "warmupOverride(")


def source_files():
    for top in SCAN:
        path = os.path.join(ROOT, top)
        if os.path.isfile(path):
            yield path
            continue
        for root, _, files in os.walk(path):
            if any(s in root + "/" for s in SKIP):
                continue
            for f in files:
                if f.endswith(EXTS):
                    yield os.path.join(root, f)


def names_read():
    """name -> first 'file:line' it is read at."""
    found = {}
    for path in sorted(source_files()):
        try:
            text = open(path, encoding="utf-8", errors="ignore").read()
        except OSError:
            continue
        rel = os.path.relpath(path, ROOT)
        for reader in READERS:
            i = 0
            while True:
                i = text.find(reader, i)
                if i < 0:
                    break
                j = i + len(reader)
                while j < len(text) and text[j] in " \t":
                    j += 1
                i = j
                if not text.startswith('"OD_', j):
                    continue
                end = text.find('"', j + 1)
                name = text[j + 1:end]
                if end < 0 or not name.replace("_", "").isalnum():
                    continue
                found.setdefault(name, f"{rel}:{text.count(chr(10), 0, j) + 1}")
    return found


def names_documented():
    """Names in the doc's tables: lines starting '| `OD_...` |', up to the
    "Removed" section, which records names nothing reads any more."""
    out = set()
    for line in open(DOC, encoding="utf-8"):
        if line.startswith("## Removed"):
            break
        if not line.startswith("| `OD_"):
            continue
        out.add(line[3:].split("`", 1)[0])
    return out


def main():
    read = names_read()
    if "--list" in sys.argv:
        for name in sorted(read):
            print(name, read[name])
        return 0
    if not os.path.exists(DOC):
        print("FAIL  docs/env-vars.md is missing")
        return 1
    documented = names_documented()
    missing = sorted(set(read) - documented)
    stale = sorted(documented - set(read))
    for name in missing:
        print(f"FAIL  {name} is read at {read[name]} but not listed in docs/env-vars.md")
    for name in stale:
        print(f"FAIL  {name} is listed in docs/env-vars.md but nothing reads it")
    if missing or stale:
        return 1
    print(f"ok    every OD_* variable the code reads is documented ({len(read)})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
