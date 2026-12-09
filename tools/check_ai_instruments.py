#!/usr/bin/env python3
"""Every OD_* instrument LOOP.md names must actually exist.

WHY THIS GUARD EXISTS (journal 527). `docs/ai/LOOP.md` is the document the next
iteration plans FROM, so a switch named there that no code reads is worse than a
missing one: somebody designs an experiment around it. This project has the
failure already -- journal 480 wrote a `[WIDTHPROBE]` that printed nothing
because it sat in a function gated off by default, the fourth instance of
"wiring checks are not execution".

SCOPE, deliberately narrow. Only LOOP.md. The journal and the backlog are
HISTORY and legitimately name gates that were built, measured and reverted
without ever being committed -- journal 527 verified three of them
(OD_PAC_COOL_LOSING, OD_RECRUIT_RESERVE, OD_RESEARCH_GUARD_OVERRUN) have zero
commits touching src/, which is the loop working as intended. Checking those
would be a guard that cries wolf, and a noisy check is worse than none.

A token counts as real if ANY source or tool file mentions it: harness gates
like OD_BENCH_SEEDS live in tools/*.py, not in src/ -- journal 527's first pass
reported 18 phantoms because it scanned src/ alone.
"""
import glob, os, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# Prose placeholders, not instruments: "OD_X=0 switches X OFF", "e.g. OD_SOMETHING_OFF".
PLACEHOLDERS = {"OD_X", "OD_SOMETHING_OFF"}
_UPPER_DIGITS = frozenset("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789")


def tokens(text):
    """Every OD_NAME in text, in order: a whole word that is OD_ followed by
    upper-case/digit runs joined by single underscores (OD_FOO, OD_FOO_2)."""
    found = []
    i, n = 0, len(text)
    while i < n:
        if not (text[i].isalnum() or text[i] == "_"):
            i += 1
            continue
        j = i
        while j < n and (text[j].isalnum() or text[j] == "_"):
            j += 1
        word = text[i:j]
        if word.startswith("OD_"):
            parts = word[3:].split("_")
            if all(p and all(c in _UPPER_DIGITS for c in p) for p in parts):
                found.append(word)
        i = j
    return found

# The accessor every gate in the codebase reads through; the canary below.
CANARY = "OD_ENV"
# THE HAYSTACK: code and harness only. **docs/ MUST NEVER BE ADDED HERE**, and
# the loop below refuses outright if a pattern reaches it -- see
# DOCS_IS_NOT_A_HAYSTACK at the read. Adding it looks reasonable (the harness
# gates ARE documented in docs/ai/) and it would kill this check silently.
HAYSTACK = ("src/*.cpp", "src/*.h", "src/ai/*.cpp", "src/ai/*.h",
            "src/*/*.cpp", "src/*/*.h", "tools/*.py", "tools/*.sh")


def main() -> int:
    loop = os.path.join(ROOT, "docs", "ai", "LOOP.md")
    if not os.path.exists(loop):
        print("check_ai_instruments: docs/ai/LOOP.md missing")
        return 1
    with open(loop, encoding="utf-8", errors="replace") as fh:
        named = {t for t in tokens(fh.read())
                 if not t.endswith("_") and t not in PLACEHOLDERS}
    # Trailing-underscore tokens are wrapped or globbed prefixes, not names.
    #
    # READ IN PYTHON, NOT THROUGH A SHELL. This was `bash -c "cat src/*.cpp
    # ... 2>/dev/null"`, which returns NOTHING on Windows -- the globs survive
    # Python's Windows command-line quoting into Git Bash unexpanded, `cat`
    # fails on the literal patterns, and `2>/dev/null` hides it. An empty
    # haystack makes every instrument look missing, so all three Windows jobs
    # reported all 33 of LOOP.md's switches as phantoms. A check that can
    # answer "none of them exist" because it read no files is worse than no
    # check: it is the exact failure it was written to catch, in itself.
    present = set()
    read = 0
    docs = os.path.join(ROOT, "docs") + os.sep
    for pattern in HAYSTACK:
        for path in glob.glob(os.path.join(ROOT, pattern)):
            if os.path.abspath(path) == os.path.abspath(__file__):
                continue      # never count this script's own mentions
            # DOCS_IS_NOT_A_HAYSTACK. The canary below only means anything
            # because the needles and the haystack are different files. The
            # needles come FROM docs/ai/LOOP.md, and OD_ENV is also written in
            # LOOP.md, BACKLOG.md and LOOP_JOURNAL.md -- so a haystack that
            # includes docs/ contains the canary AND every needle by
            # construction, and this check passes forever without reading a
            # line of code. That is not a theoretical edit: the harness gates
            # are documented in docs/ai/, so "scan the docs too" is a plausible
            # thing for somebody to add to HAYSTACK. Refuse loudly here rather
            # than skip quietly, so the mistake fails in CI on the commit that
            # makes it. tests/ai_instruments_check.py makes exactly this edit
            # to a copy of this file and requires the refusal.
            if os.path.abspath(path).startswith(docs):
                print(f"check_ai_instruments: {os.path.relpath(path, ROOT)} is "
                      f"in the haystack. docs/ names the instruments this "
                      f"check looks FOR, and docs/ai/*.md also contain the "
                      f"{CANARY} canary -- scanning docs/ makes the check "
                      f"self-satisfying and it would pass forever. Remove the "
                      f"docs pattern from HAYSTACK.")
                return 1
            with open(path, encoding="utf-8", errors="replace") as fh:
                present |= set(tokens(fh.read()))
            read += 1
    # A CANARY, because `read == 0` is too weak. The Windows bug read NO files,
    # which that catches -- but reading a wrong SUBSET passes it and still
    # reports phantoms: run this from a tree with docs/ai/LOOP.md and no src/
    # and it reads only itself, `read` is 1, and it names 32 switches as
    # missing. OD_ENV is the accessor every gate in the codebase goes through,
    # so if the haystack does not contain it the read is broken, whatever its
    # file count. This distinguishes "I looked and they are absent" from "I did
    # not look properly", which is the whole job of a check about absence.
    # The canary must not be satisfied by this script's OWN text. The first
    # version was: it names OD_ENV in this very comment, so a haystack
    # consisting of nothing but this file contained the canary and the guard
    # passed. Self-exclusion is right regardless -- the PLACEHOLDERS set and
    # these comments mention OD_ tokens, which could mask a real phantom.
    #
    # THE CANARY IS ONE-SIDED, and that is worth knowing before trusting it.
    # Of LOOP.md's 33 instruments, 28 live only in src/, 3 only in tools/
    # (OD_BENCH_SEEDS, OD_BENCH_TURNS, OD_MAX_GAMES) and 2 in both. OD_ENV is
    # in the src half and not the tools half. So a read that loses tools/ --
    # which would report those 3 harness knobs as phantoms -- is caught, while
    # a read that loses src/ -- which would report the other 28 -- is not. The
    # second direction is unreachable in practice rather than by construction:
    # this script lives in tools/ and excludes its own file from the count, so
    # you would need a tools/ holding nothing but this script beside a
    # populated src/. Not worth coding around; worth not rediscovering.
    if read and CANARY not in present:
        print(f"check_ai_instruments: read {read} file(s) but not {CANARY}, which "
              f"every gate uses -- the read is broken, so this is NOT a report "
              f"that the instruments are missing")
        return 1
    # And say so rather than reporting phantoms, if the haystack is empty.
    if read == 0:
        print("check_ai_instruments: read no source or tool files -- the check "
              "cannot run, and is not reporting that nothing exists")
        return 1
    missing = sorted(named - present)
    if missing:
        print("LOOP.md names instruments that no source or tool reads:")
        for t in missing:
            print(f"    {t}")
        print("  Either the switch was removed (update LOOP.md) or it never "
              "existed (do not plan an iteration around it).")
        return 1
    print(f"ai instruments: all {len(named)} OD_* switches named in LOOP.md "
          f"exist, across {read} source and tool files")
    return 0


if __name__ == "__main__":
    sys.exit(main())
