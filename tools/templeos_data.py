#!/usr/bin/env python3
"""Bake the tables the TempleOS build needs: research, policies, claims.

Three sources, three shapes, one file:

  * RESEARCH comes from C++ SOURCE. buildResearchNodes() in Game_Research.cpp
    is eighty-odd add() calls, not a data file, so this parses them. That is
    deliberate rather than lazy: the desktop game's tree stays the one
    definition, and tools/templeos_sync.py fails the build when the count here
    stops matching it.
  * POLICIES come from policies.json inside the .odmap.
  * CLAIMS come from claims.json, which is {ISO: [province ids]}.

Claims are kept as province IDS, not indices. The world file's indices depend
on the raster resolution it was baked at, and two files that must be baked at
the same resolution to agree is exactly the sort of coupling that breaks
quietly six months later. The guest maps ids to indices on load.

    python3 tools/templeos_data.py data/STDmaps/map.odmap templeos/game.odd
"""
from __future__ import annotations

import argparse
import json
import pathlib
import os
import struct
import sys
import zipfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
RESEARCH_SRC = ROOT / "src" / "Game_Research.cpp"

MAGIC, VERSION = b"ODTD", 3
MAX_DEPS = 4

# The five categories the research tree uses, as fixed slots so the guest can
# group without carrying strings it would only compare.
CATS = ["buildings", "army", "formations", "population", "efficiency", "misc"]

# ── THE LEVERS THIS BUILD HONOURS ──
#
# A policy in the desktop game pulls up to twenty different levers. The
# TempleOS rules are income, recruitment, combat and population, so these
# eight are the ones with something to act on -- and each is applied, not
# merely displayed.
#
# Everything else is listed below it, with the reason. That list is not
# decoration: templeos_sync.py fails the build when policies.json grows a
# lever that appears in neither, so a new effect cannot be silently ignored
# by a build that still charges you for the policy.
LEVERS = [
    "popGrowthPct",         # population growth, per turn
    "passiveIncome",        # flat money per turn
    "resourceModPct",       # scales province income
    "armyAtkPct",           # assault strength
    "armyDefPct",           # defence strength
    "conscriptionPct",      # how much of a population can be raised
    "conscriptionCostPct",  # what raising it costs
    "maintenanceCostPct",   # what keeping it costs
    "navyAtkPct",           # bombardment
    "navyDefPct",           # a fleet defending its harbour
    "navyCostPct",          # what a hull costs to lay down
    "navySpeedPct",         # how far a fleet sails in a turn
]
LEVER_SCALE = 10            # stored as tenths, so 0.5 survives as an integer

# ── ARTILLERY ──
#
# The eight shell types, their effects and their prices, transcribed from the
# desktop game rather than invented: ALL_ARTY in Game_Render.cpp for what each
# one does, artyCosts beside it for what it costs, and getNodeId for the
# research that unlocks it. Numbers this specific are worth copying exactly --
# a Nuclear shell that kills 70% instead of 75% is a different game quietly.
ARTY = [
    # name,          node,     troopKill, popKill, fortDmg, indDmg, fortChance, cost
    ("Mortar",       "arty1",   5,  0, 0, 0,  0,  5),
    ("Light Arty",   "arty2",  10,  0, 0, 0,  0, 10),
    ("Heavy Arty",   "arty3",  20,  5, 0, 0,  0, 20),
    ("Napalm",       "arty4a", 25, 15, 0, 0,  0, 30),
    ("Carpet Bomb",  "arty4b", 15, 10, 0, 0, 50, 25),
    ("Chemical",     "arty5",  50, 30, 0, 0,  0, 40),
    ("Nuclear",      "arty6a", 75,  0, 2, 3,  0, 80),
    ("Biological",   "arty6b", 80, 95, 0, 0,  0, 60),
]

LEVERS_SKIPPED = {
    "indoctrinationPct":   "no minority or alignment model",
    "industryCostPct":     "industry cannot be built here",
    "industryUpkeepPct":   "industry cannot be built here",
    "migrationRate":       "no migration model",
    "popModPct":           "no per-province population modifier",
    "specSubsidyRoomPct":  "no industry specialisation",
    "specTaxRoomPct":      "no industry specialisation",
    "warDeclarations":     "one war at a time, by construction",
    # The military budget (src/MilitaryBudget.h). The port has no Army panel
    # and every country pays exactly its bill, which is the point at which all
    # of these act on nothing.
    "desertionPct":           "no military budget: every army is paid in full",
    "navyDecayPct":           "no military budget: every navy is paid in full",
    "navyOverfundDamagePct":  "no military budget: every navy is paid in full",
    "navyOverfundRepairPct":  "no military budget: every navy is paid in full",
    "overfundAtkWeight":      "no military budget: every army is paid in full",
    "overfundDefWeight":      "no military budget: every army is paid in full",
    "overfundManpowerWeight": "no military budget: every army is paid in full",
}


def fixed(s: str, n: int) -> bytes:
    return s.encode("ascii", "replace")[: n - 1].ljust(n, b"\0")


def _strip_comments(body: str) -> str:
    """C++ source without // and /* */ comments (string contents not exempt)."""
    body = "\n".join(line.split("//", 1)[0] for line in body.split("\n"))
    out, i = [], 0
    while True:
        a = body.find("/*", i)
        if a == -1:
            break
        b = body.find("*/", a + 2)
        if b == -1:
            break
        out.append(body[i:a])
        i = b + 2
    out.append(body[i:])
    return "".join(out)


def _skip_ws(s: str, i: int) -> int:
    while i < len(s) and s[i].isspace():
        i += 1
    return i


def _match_seq(s: str, i: int, spec):
    """Match `spec` at s[i:]. Returns (captures, end) or None.

    Tokens: "ws" skips whitespace; ("lit", text) must follow; "word" captures
    one or more identifier characters; "digits" captures one or more digits;
    "str" captures the contents of a "..." string; "brace" the contents of a
    {...} with no nested closing brace.
    """
    caps = []
    for tok in spec:
        if tok == "ws":
            i = _skip_ws(s, i)
        elif tok in ("word", "digits"):
            j = i
            while j < len(s) and (s[j].isdecimal() if tok == "digits"
                                  else s[j].isalnum() or s[j] == "_"):
                j += 1
            if j == i:
                return None
            caps.append(s[i:j])
            i = j
        elif tok in ("str", "brace"):
            open_, close = ('"', '"') if tok == "str" else ("{", "}")
            if not s.startswith(open_, i):
                return None
            j = s.find(close, i + 1)
            if j == -1:
                return None
            caps.append(s[i + 1:j])
            i = j + 1
        else:
            if not s.startswith(tok[1], i):
                return None
            i += len(tok[1])
    return caps, i


def _find_all(s: str, head: str, spec):
    """Captures of every non-overlapping `head` + `spec`, left to right."""
    i = s.find(head)
    while i != -1:
        r = _match_seq(s, i + len(head), spec)
        if r:
            yield r[0]
            i = s.find(head, r[1])
        else:
            i = s.find(head, i + 1)


def _quoted(s: str):
    """Every non-empty "..." string, in order."""
    out, i = [], s.find('"')
    while i != -1:
        j = s.find('"', i + 1)
        if j == -1:
            break
        if j == i + 1:
            i = j                 # "" is not one; its closing quote may open one
            continue
        out.append(s[i + 1:j])
        i = s.find('"', j + 1)
    return out


def parse_research(src: str):
    """Every add(...) call in buildResearchNodes, in order.

    Matched on the call's first six arguments, which is all that is needed and
    all that can be relied on: several nodes chain a `.fortLevel=` or similar
    onto the end and some span three lines.
    """
    body = src[src.index("void buildResearchNodes"):]

    # ── COMMENTS OUT FIRST ──
    #
    # Arguments are separated by whitespace in the happy case and by a
    # paragraph of explanation in at least one: assault_doctrine carries a
    # comment between its description and its category, and a pattern that
    # only tolerates whitespace there silently drops it. Eighty-five nodes
    # where the source has eighty-six is exactly the kind of near-miss nobody
    # notices.
    body = _strip_comments(body)

    nodes = []
    # ── THE MONUMENT NODES GO THROUGH A HELPER, NOT THROUGH add() ──
    #
    # buildResearchNodes writes the eleven monuments as `mon(odmon::Kind::X,
    # ...)`, because their ids and names come from the catalogue rather than
    # being typed twice -- which is what stops a monument existing with a node
    # id nothing checks. A parser that only knows add() sees one monument node
    # instead of twelve, and templeos_sync then reports a count that is wrong
    # in a way that looks like a missing node rather than a missing PARSER.
    #
    # So the two switches in src/Monuments.cpp are read for the key and the
    # name, which is the same source the C++ derives them from.
    mon_keys, mon_names = {}, {}
    try:
        mon_src = open(os.path.join(ROOT, "src", "Monuments.cpp"), encoding="utf-8").read()
        # NOT `body`: that name holds the research source this whole function
        # is parsing, and shadowing it here made every add() call afterwards
        # run against Monuments.cpp instead -- "no research nodes parsed", from
        # a loop variable.
        for switch, table in ((mon_src.split("const char* kindKey")[1], mon_keys),
                              (mon_src.split("const char* kindName")[1], mon_names)):
            switch = switch.split("}")[0]
            for kind, value in _find_all(switch, "case Kind::",
                                         ["word", ("lit", ":"), "ws",
                                          ("lit", "return "), "str"]):
                table[kind] = value
    except (OSError, IndexError):
        pass

    mon_spec = ["ws", ("lit", "odmon::Kind::"), "word", "ws", ("lit", ","), "ws", "str",
                "ws", ("lit", ","), "ws", "brace", "ws", ("lit", ","), "ws", "digits"]
    for caps in _find_all(body, "mon(", mon_spec):
        m = [None] + caps
        kind = m[1]
        key = mon_keys.get(kind)
        if not key:
            continue          # a kind this parser cannot name is not invented
        nodes.append({"id": "mon_" + key, "name": mon_names.get(kind, kind),
                      "cat": "monuments", "sub": m[2],
                      "deps": _quoted(m[3]), "cost": int(m[4])})

    sep = ["ws", ("lit", ","), "ws"]
    add_spec = ["ws", "str", *sep, "str", *sep, "str", *sep, "str", *sep, "str", *sep,
                "brace", *sep, "digits"]
    for caps in _find_all(body, "add(", add_spec):
        m = [None, caps[0], caps[1], caps[3], caps[4], caps[5], caps[6]]
        deps = _quoted(m[5])
        # The SUBcategory matters as much as the category: the naval ladder is
        # category "army", subcategory "navy", so "focus navy" finds nothing
        # if only the category is carried across.
        nodes.append({"id": m[1], "name": m[2], "cat": m[3], "sub": m[4],
                      "deps": deps, "cost": int(m[6])})
    return nodes


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("odmap")
    ap.add_argument("out")
    a = ap.parse_args()

    nodes = parse_research(RESEARCH_SRC.read_text(errors="replace"))
    if not nodes:
        print("no research nodes parsed -- has buildResearchNodes moved?",
              file=sys.stderr)
        return 1
    index = {n["id"]: i for i, n in enumerate(nodes)}

    z = zipfile.ZipFile(a.odmap)
    policies = json.loads(z.read("policies.json"))["policies"]
    claims = json.loads(z.read("claims.json"))
    countries = json.loads(z.read("countries.json"))
    iso_to_cid = {str(c.get("iso_a3", "")): int(k) for k, c in countries.items()}

    rows = []
    for iso, pids in claims.items():
        cid = iso_to_cid.get(iso)
        if cid is not None and pids:
            rows.append((cid, [int(p) for p in pids]))
    rows.sort()

    blob = bytearray()
    blob += MAGIC
    # ── MINORITIES ──
    #
    # Who lives where. The desktop game carries a full composition per
    # province; this keeps the four largest groups, which is enough to name
    # who is unhappy and to weight it, and turns 451 KB of JSON into 16.
    try:
        mins = json.loads(z.read("minorities.json"))
    except KeyError:
        mins = {}
    gname, gindex = [], {}
    mrows = []
    for pid, groups in sorted(mins.items(), key=lambda kv: int(kv[0])):
        if not isinstance(groups, list):
            continue
        top = sorted((g for g in groups if isinstance(g, dict)),
                     key=lambda g: -float(g.get("p", 0)))[:4]
        ent = []
        for g in top:
            nm = str(g.get("n", ""))[:19]
            if nm not in gindex:
                gindex[nm] = len(gname)
                gname.append(nm)
            ent.append((gindex[nm], min(int(float(g.get("p", 0))), 255)))
        while len(ent) < 4:
            ent.append((0xFF, 0))
        mrows.append((int(pid), ent))

    blob += struct.pack("<HHHHHH", VERSION, len(nodes), len(policies),
                        len(rows), len(gname), len(mrows))

    for n in nodes:
        cat = CATS.index(n["cat"]) if n["cat"] in CATS else 0xFF
        deps = [index[d] for d in n["deps"] if d in index][:MAX_DEPS]
        blob += fixed(n["id"], 12) + fixed(n["name"], 24) + fixed(n["sub"], 10)
        blob += struct.pack("<HBB", min(n["cost"], 0xFFFF), cat, len(deps))
        for i in range(MAX_DEPS):
            blob += struct.pack("<H", deps[i] if i < len(deps) else 0xFFFF)

    for p in policies:
        blob += fixed(str(p.get("id", "")), 16) + fixed(str(p.get("name", "")), 24)
        blob += fixed(str(p.get("category", "")), 10)
        blob += struct.pack("<HB B", min(int(p.get("cost_per_turn", 0) or 0), 0xFFFF),
                            min(int(p.get("implementation_turns", 0) or 0), 255), 0)
        lv = p.get("levers") or {}
        for name in LEVERS:
            v = int(round(float(lv.get(name, 0) or 0) * LEVER_SCALE))
            blob += struct.pack("<h", max(-32768, min(32767, v)))

    for cid, pids in rows:
        blob += struct.pack("<HH", cid, len(pids))
        for p in pids:
            blob += struct.pack("<I", p)

    for name, node, tk, pk, fd, idmg, fc, cost in ARTY:
        blob += fixed(name, 14) + fixed(node, 8)
        blob += struct.pack("<BBBBBBH", tk, pk, fd, idmg, fc, 0, cost)

    for nm in gname:
        blob += fixed(nm, 20)
    for pid, ent in mrows:
        blob += struct.pack("<I", pid)
        for gi, pct in ent:
            blob += struct.pack("<BB", gi & 0xFF, pct)

    pathlib.Path(a.out).write_bytes(blob)
    by_cat = {}
    for n in nodes:
        by_cat[n["cat"]] = by_cat.get(n["cat"], 0) + 1
    honoured = sum(1 for p in policies
                   if any(k in LEVERS for k in (p.get("levers") or {})))
    print(f"  {honoured} of {len(policies)} policies pull a lever this build "
          f"acts on; {len(LEVERS)} honoured, {len(LEVERS_SKIPPED)} recorded as "
          f"having nothing to act on")
    print(f"  {len(ARTY)} shell types, {len(gname)} ethnic groups across "
          f"{len(mrows)} provinces")
    print(f"{a.out}: {len(nodes)} research nodes, {len(policies)} policies, "
          f"{len(rows)} countries with claims "
          f"({sum(len(p) for _, p in rows)} provinces), {len(blob)/1024:.1f} KB")
    print("  research by category: " + ", ".join(f"{k} {v}" for k, v in sorted(by_cat.items())))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
