#!/usr/bin/env python3
"""No two research nodes may overlap in the tree that draws them.

    python3 tools/check_research_layout.py

WHY THIS EXISTS

The research screen draws each node as a box of baseNodeW x baseNodeH at the
(x, y) written in buildResearchNodes(). Nothing checked that two boxes in the
same tree were far enough apart, and the monuments tree had three nodes on one
row at x = 380, 480 and 640 -- a 100-point gap between 160-point boxes. Two of
them overlapped outright and the third sat flush against its neighbour. It
looked, in the player's words, "very funky", and no test could see it because
the coordinates are literals in a function that needs the whole game to link.

So this reads the literals. It is a lint over source text, which is a weaker
instrument than linking the real function -- but it is the one available
without pulling Game.h into a test binary, and it catches exactly the mistake
that was made.

GUARDED AGAINST ITS OWN REGEX ROTTING. A parser that silently stops matching
reports a clean tree forever, which is worse than no check. If the node count
falls below what the file plainly contains, this fails and says so rather than
passing on nothing.
"""
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "src", "Game_Research.cpp")
RENDER = os.path.join(ROOT, "src", "Game_Research.cpp")

# If the file ever holds fewer than this, the parse has broken rather than the
# trees having shrunk by two thirds.
MIN_NODES = 70


class _Fail(Exception):
    pass


class _Cursor:
    """Reads one call's arguments left to right; any mismatch raises _Fail."""

    def __init__(self, text, i):
        self.t, self.i = text, i

    def ws(self):
        while self.i < len(self.t) and self.t[self.i].isspace():
            self.i += 1
        return self

    def lit(self, s):
        if not self.t.startswith(s, self.i):
            raise _Fail
        self.i += len(s)
        return self

    def plain(self):
        """`"..."` with no quote inside and at least one character: the text."""
        self.lit('"')
        end = self.t.find('"', self.i)
        if end <= self.i:
            raise _Fail
        v, self.i = self.t[self.i:end], end + 1
        return v

    def escaped(self):
        """`"..."` with backslash escapes, possibly empty."""
        self.lit('"')
        t, i = self.t, self.i
        while i < len(t) and t[i] != '"':
            i += 2 if t[i] == "\\" else 1
        if i >= len(t):
            raise _Fail
        self.i = i + 1

    def braces(self):
        """`{...}` with no closing brace inside."""
        self.lit("{")
        end = self.t.find("}", self.i)
        if end < 0:
            raise _Fail
        self.i = end + 1

    def int(self):
        """-?<digits>"""
        start = self.i
        if self.t.startswith("-", self.i):
            self.i += 1
        d = self.i
        while self.i < len(self.t) and self.t[self.i].isdecimal():
            self.i += 1
        if self.i == d:
            raise _Fail
        return int(self.t[start:self.i])

    def word(self):
        start = self.i
        while self.i < len(self.t) and (self.t[self.i].isalnum() or self.t[self.i] == "_"):
            self.i += 1
        if self.i == start:
            raise _Fail
        return self.t[start:self.i]


def _calls(txt, lead, parse):
    """parse(cursor) after every `lead`, never overlapping an earlier hit."""
    out, i = [], 0
    while True:
        i = txt.find(lead, i)
        if i < 0:
            return out
        c = _Cursor(txt, i + len(lead))
        try:
            out.append(parse(c))
            i = c.i
        except _Fail:
            i += 1


def _add_args(c):
    # add("id", "name", "desc" ["more desc" ...], "cat", "subcat", {deps}, cost, x, y)
    nid = c.ws().plain()
    c.ws().lit(",").ws().escaped()
    c.ws().lit(",").ws().escaped()
    c.ws()
    while c.t.startswith('"', c.i):
        c.escaped()
        c.ws()
    c.lit(",").ws()
    cat = c.plain()
    c.ws().lit(",").ws()
    sub = c.plain()
    c.ws().lit(",").ws().braces()
    c.ws().lit(",").ws().int()
    c.ws().lit(",").ws()
    x = c.int()
    c.ws().lit(",").ws()
    y = c.int()
    c.ws().lit(")")
    return (nid, cat, sub, x, y)


def _mon_args(c):
    # mon(odmon::Kind::K, "subcat", {deps}, cost, x, y)
    kind = c.ws().lit("odmon::Kind::").word()
    c.ws().lit(",").ws()
    sub = c.plain()
    c.ws().lit(",").ws().braces()
    c.ws().lit(",").ws().int()
    c.ws().lit(",").ws()
    x = c.int()
    c.ws().lit(",").ws()
    y = c.int()
    c.ws().lit(")")
    return (kind, "monuments", sub, x, y)


def _const_int(txt, name):
    """The digits of the first `const int <name> = <digits>`, or None."""
    lead = "const int " + name
    i = 0
    while True:
        i = txt.find(lead, i)
        if i < 0:
            return None
        c = _Cursor(txt, i + len(lead))
        i += 1
        try:
            c.ws().lit("=").ws()
            if c.t.startswith("-", c.i):
                raise _Fail
            return c.int()
        except _Fail:
            continue


def node_box():
    """baseNodeW / baseNodeH, read from the drawing rather than assumed."""
    txt = open(RENDER, encoding="utf-8").read()
    w = _const_int(txt, "baseNodeW")
    h = _const_int(txt, "baseNodeH")
    if w is None or h is None:
        print("FAIL  could not read baseNodeW/baseNodeH from Game_Research.cpp")
        sys.exit(1)
    return w, h


def nodes():
    """(id, category, subcategory, x, y) for every add() in the file."""
    txt = open(SRC, encoding="utf-8").read()
    out = []
    # add("id", "name", "desc", "cat", "subcat", {deps}, cost, x, y)
    out += _calls(txt, "add(", _add_args)
    # The monuments helper names its node from the catalogue, so its id is not
    # a literal -- the Kind is, and it is unique, which is all this needs.
    out += _calls(txt, "mon(", _mon_args)
    return out


def main():
    w, h = node_box()
    ns = nodes()
    print("node box %dx%d, %d nodes parsed" % (w, h, len(ns)))
    if len(ns) < MIN_NODES:
        print("FAIL  only %d nodes parsed; expected at least %d -- the parser has "
              "stopped matching, which would report a clean tree for ever"
              % (len(ns), MIN_NODES))
        return 1

    # Trees are drawn one category at a time, so only nodes sharing a category
    # can collide on screen.
    bad = 0
    by_cat = {}
    for n in ns:
        by_cat.setdefault(n[1], []).append(n)
    for cat, group in sorted(by_cat.items()):
        hits = 0
        for i in range(len(group)):
            for j in range(i + 1, len(group)):
                a, b = group[i], group[j]
                if abs(a[3] - b[3]) < w and abs(a[4] - b[4]) < h:
                    print("  FAIL  %s: %s (%d,%d) overlaps %s (%d,%d)"
                          % (cat, a[0], a[3], a[4], b[0], b[3], b[4]))
                    hits += 1
        bad += hits
        # Only when there were none. Printing "ok, no overlaps" straight after
        # listing one is the kind of report that gets believed over its own
        # evidence.
        if not hits:
            print("  ok    %-12s %2d nodes, no overlaps" % (cat, len(group)))

    if bad:
        print("\n%d overlapping pair(s). Boxes are %dx%d, so nodes need that much "
              "clear between them." % (bad, w, h))
        return 1
    print("\nok  no research node overlaps another in its tree")
    return 0


if __name__ == "__main__":
    sys.exit(main())
