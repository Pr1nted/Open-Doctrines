#!/usr/bin/env python3
"""Keep the TempleOS build honest about the C++ one.

── WHAT THIS CAN AND CANNOT DO ──

It cannot port C++ to HolyC. There is no transpiler here and writing one for
tens of thousands of lines of raylib-flavoured C++ would be a larger project
than the game. Anybody promising that two independent implementations will
stay equal by themselves is promising something nobody delivers.

What it CAN do is make divergence loud, which is the part that actually
protects you. Two kinds of drift matter and they fail differently:

  * NUMBERS drift silently. If combat width is retuned in Game.h and the
    HolyC copy keeps the old figure, both builds run, neither complains, and
    the TempleOS game is quietly playing a different game. So the constants
    are GENERATED from the C++ and checked in; --check fails the build when
    they no longer match their source.

  * FEATURES drift visibly, but only if somebody looks. The C++ owns a list of
    map views with stable ids (kViewName[] in Game_Render.cpp). This reads
    that list, compares it with what the HolyC client implements, and names
    what is missing -- so adding a view to the desktop game fails CI until the
    TempleOS one has it too, or until it is explicitly recorded as skipped.

    python3 tools/templeos_sync.py            # regenerate
    python3 tools/templeos_sync.py --check    # fail if stale or diverged
"""
from __future__ import annotations

import argparse
import json
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
RENDER = ROOT / "src" / "Game_Render.cpp"
RESEARCH = ROOT / "src" / "Game_Research.cpp"
AITRAIN = ROOT / "src" / "Game_AITrain.cpp"
DATA = ROOT / "templeos" / "game.odd"
ODMAP = ROOT / "data" / "STDmaps" / "map.odmap"
VERSION_FILE = ROOT / "VERSION"
GAMEH = ROOT / "src" / "Game.h"
CLIENT = ROOT / "templeos" / "ODGame.HC"
OUT = ROOT / "templeos" / "Sync.HH"

# The constants the HolyC rules depend on, and what they are called in C++.
# Each is (holyc name, c++ name, scale) -- scaled because HolyC's rules work in
# integers and percent where the engine works in floats.
CONSTANTS = [
    ("SY_WIDTH_MIN",       "COMBAT_WIDTH_MIN",       1),
    ("SY_WIDTH_PER_AREA",  "COMBAT_WIDTH_PER_AREA",  1),
    ("SY_FORT_NARROW_PCT", "COMBAT_WIDTH_FORT_PCT",  1),
    ("SY_DEPTH_PER_DBL",   "DEPTH_PER_DOUBLING",     100),
    ("SY_DEPTH_MAX",       "DEPTH_MAX",              100),
]

# Views the TempleOS build deliberately does not have, with the reason. An
# entry here is a decision on the record; an absence from both lists is a bug.
SKIPPED = {
    # A decision, not an oversight. The monuments view is the one that draws a
    # figure standing in a province, and its whole point on the desktop is that
    # the figure is a 3D shape on the globe. The TempleOS client draws a flat
    # 640x480 map in sixteen colours and has no globe at all, so what it could
    # show is a letter in a province -- which is what the province panel
    # already says in words. The MECHANIC is in the port: game.odd carries the
    # monument research nodes, so a TempleOS game can research them; what is
    # absent is a map view whose content would be a duplicate.
    "view.monuments": "no globe, and a flat 16-colour map has nothing to add "
                      "to what the province panel already says",
    # Airfields and AA sites (src/AirStructures.h) are not in the port at all:
    # nothing there builds one and no rule there reads one, so the view would
    # draw an empty map. When the port gains the structures it gains the view.
    "view.air": "the port has no airfields or AA sites to draw",
}

# ── THE 39 ACTIONS ──
#
# Game_AITrain.cpp names every action the game offers, in four menus. That is
# the canonical list -- the agent door prints from it and the benchmark scores
# against it -- so it is the right thing to hold this build to.
#
# An action here is either implemented or recorded with the reason it cannot
# be. Anything in neither list fails the build, which is the point: adding an
# action to the desktop game should not quietly leave the TempleOS one a
# smaller game that looks complete.
ACTION_ARRAYS = {
    "war": "WN",
    "econ": "ECON_NAME",
    "pol": "POL_NAME",
    "navy": "NAVY_NAME",
}

ACTIONS_SKIPPED = {
}


def bare_dollars() -> list[str]:
    """Every bare currency sign in the HolyC sources.

    ── WHY THIS IS A BUILD FAILURE AND NOT A STYLE NOTE ──
    A lone dollar opens a DolDoc command wherever it appears. In a string it
    is a visible parse error; in a character literal or a COMMENT the compiler
    stops reading the file, prints nothing, and reports success -- every
    function after it silently ceases to exist, and the first sign is a call
    site failing with a parse error that makes no sense.

    This cost an afternoon once, was written up in the file it happened in,
    and then happened again a thousand lines later. A note in a comment is not
    a control; this is. Write the sign as %c with 0x24.
    """
    bad = []
    for f in sorted((ROOT / "templeos").glob("*.H[CH]")):
        for i, line in enumerate(f.read_text(errors="replace").splitlines(), 1):
            stripped = line.replace("$$", "")
            if "$" in stripped:
                bad.append(f"{f.relative_to(ROOT)}:{i}: {line.strip()[:60]}")
    return bad


def cpp_actions() -> list[str]:
    """Every action the desktop game names, as menu/name."""
    src = AITRAIN.read_text(errors="replace")
    src = re.sub(r"//[^\n]*", "", src)
    out = []
    for menu, arr in ACTION_ARRAYS.items():
        m = re.search(re.escape(arr) + r"\[[^\]]*\]\s*=\s*\{(.*?)\};", src, re.S)
        if not m:
            raise SystemExit(f"{arr}[] not found in Game_AITrain.cpp -- the "
                             f"action list has moved and this tool must follow")
        for name in re.findall(r'"([^"]+)"', m[1]):
            out.append(f"{menu}/{name}")
    return out


def client_actions() -> set:
    """What the HolyC client claims, one assignment per line."""
    src = CLIENT.read_text(errors="replace")
    return set(re.findall(r'g_act_ids\[\d+\]\s*=\s*"([^"]+)"', src))


def cpp_views() -> list[str]:
    src = RENDER.read_text(errors="replace")
    m = re.search(r"kViewName\[\]\s*=\s*\{(.*?)\};", src, re.S)
    if not m:
        raise SystemExit("kViewName[] not found in Game_Render.cpp -- the "
                         "view list has moved and this tool must follow it")
    return re.findall(r'"([^"]+)"', m[1])


def cpp_constants() -> dict[str, float]:
    src = GAMEH.read_text(errors="replace")
    out = {}
    for _, cpp, _ in CONSTANTS:
        m = re.search(r"constexpr\s+\w+\s+" + cpp + r"\s*=\s*([0-9.]+)f?\s*;", src)
        if not m:
            raise SystemExit(f"{cpp} not found in Game.h")
        out[cpp] = float(m[1])
    return out


def client_views() -> set[str]:
    """Which views the HolyC client claims, by the ids it names in one table."""
    src = CLIENT.read_text(errors="replace")
    # Read as one assignment per line, not as a brace initialiser: HolyC does
    # not accept those for arrays of pointers, so the client cannot write the
    # list in the shape a C programmer would reach for first.
    return set(re.findall(r'g_view_ids\[\d+\]\s*=\s*"([^"]+)"', src))


def game_version() -> str:
    """The one the rest of the build stamps.

    CMakeLists reads this same file into OD_VERSION_STRING, so the TempleOS
    menu shows what the desktop game shows rather than a number somebody
    remembered to update twice.
    """
    return VERSION_FILE.read_text().strip()


def render(views, consts) -> str:
    lines = [
        "/* GENERATED by tools/templeos_sync.py -- do not edit.",
        " *",
        " * These are the desktop game's numbers, lifted from src/Game.h, so that",
        " * retuning combat there cannot leave this build quietly playing a",
        " * different game. tests/templeos_sync_test.sh fails if this file and its",
        " * source disagree.",
        " */",
        "",
    ]
    lines.append(f'#define SY_VERSION           "{game_version()}"')
    lines.append("")
    for holy, cpp, scale in CONSTANTS:
        v = consts[cpp] * scale
        unit = "" if scale == 1 else f"  /* x{scale}, as an integer */"
        lines.append(f"#define {holy:<20} {int(round(v))}{unit}")
    lines += ["", "/* The map views the C++ owns, in its order. */", ""]
    for i, v in enumerate(views):
        name = "SY_" + v.replace("view.", "VIEW_").upper()
        lines.append(f"#define {name:<20} {i}")
    lines.append(f"#define SY_VIEW_COUNT        {len(views)}")
    lines.append("")
    return "\n".join(lines)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--check", action="store_true")
    a = ap.parse_args()

    views = cpp_views()
    consts = cpp_constants()
    text = render(views, consts)

    problems = []
    if a.check:
        have = OUT.read_text() if OUT.exists() else ""
        if have != text:
            problems.append(f"{OUT.relative_to(ROOT)} is stale -- run "
                            f"tools/templeos_sync.py")
        mine = client_views()
        for v in views:
            if v not in mine and v not in SKIPPED:
                problems.append(f"the C++ has {v} and the TempleOS client does "
                                f"not implement it (add it, or record it in "
                                f"SKIPPED with a reason)")
        for v in SKIPPED:
            if v not in views:
                problems.append(f"{v} is recorded as skipped but the C++ no "
                                f"longer has it")
        # ── THE RESEARCH TREE, BY COUNT ──
        #
        # The tree is built in C++ code, not a data file, and templeos_data.py
        # parses those calls. If a node is added there and the baked table is
        # not rebuilt, the TempleOS build is simply missing a technology --
        # which nothing else here would notice.
        if DATA.exists():
            import struct as _s
            blob = DATA.read_bytes()
            if blob[:4] != b"ODTD":
                problems.append("templeos/game.odd is not a data file")
            else:
                baked = _s.unpack("<H", blob[6:8])[0]
                src = re.sub(r"//[^\n]*", "",
                             RESEARCH.read_text(errors="replace"))
                # add() plus the monument helper. The eleven monuments go
                # through `mon(odmon::Kind::X, ...)` so their ids come from the
                # catalogue rather than being typed twice -- see
                # buildResearchNodes. Counting only add() made the baked table
                # look eleven nodes too FAT, which reads as a stale bake and is
                # the opposite of the truth.
                want = (len(re.findall(r'add\(\s*"', src)) +
                        len(re.findall(r'mon\(\s*odmon::Kind::', src)))
                if baked != want:
                    problems.append(
                        f"the research tree has {want} nodes and "
                        f"templeos/game.odd has {baked} -- run "
                        f"tools/templeos_data.py")
        else:
            problems.append("templeos/game.odd is missing -- run "
                            "tools/templeos_data.py")

        # ── EVERY POLICY LEVER IS CLASSIFIED ──
        #
        # A policy that pulls a lever nobody has looked at still costs the
        # player money every turn and does nothing for it. Adding an effect to
        # the desktop game must therefore fail here until somebody decides
        # whether these rules can act on it -- honoured, or skipped with the
        # reason written down.
        try:
            import zipfile as _z
            pol = json.loads(_z.ZipFile(ODMAP).read("policies.json"))["policies"]
        except Exception as e:                      # noqa: BLE001
            problems.append(f"could not read policies.json ({e})")
            pol = []
        import importlib.util as _u
        spec = _u.spec_from_file_location("td", ROOT / "tools" / "templeos_data.py")
        td = _u.module_from_spec(spec)
        spec.loader.exec_module(td)
        known = set(td.LEVERS) | set(td.LEVERS_SKIPPED)
        seen = set()
        for x in pol:
            seen |= set((x.get("levers") or {}).keys())
        for lever in sorted(seen - known):
            problems.append(f"policies pull {lever!r} and nothing in "
                            f"tools/templeos_data.py says whether these rules "
                            f"act on it (add it to LEVERS or LEVERS_SKIPPED)")
        for lever in sorted(known - seen):
            problems.append(f"{lever!r} is classified but no policy pulls it "
                            f"any more")

        for d in bare_dollars():
            problems.append(f"a bare currency sign stops the HolyC compiler "
                            f"reading the file -- {d}")

        # ── ACTIONS ──
        acts = cpp_actions()
        have = client_actions()
        for a in acts:
            if a not in have and a not in ACTIONS_SKIPPED:
                problems.append(f"the C++ offers {a!r} and the TempleOS client "
                                f"does not (implement it, or record it in "
                                f"ACTIONS_SKIPPED with a reason)")
        for a in ACTIONS_SKIPPED:
            if a not in acts:
                problems.append(f"{a!r} is recorded as skipped but the C++ no "
                                f"longer offers it")
        for a in sorted(have - set(acts)):
            problems.append(f"the TempleOS client claims {a!r}, which the C++ "
                            f"does not offer")

        for v in sorted(mine - set(views)):
            problems.append(f"the TempleOS client implements {v}, which the "
                            f"C++ does not have")
        for p in problems:
            print("  " + p)
        if problems:
            print(f"templeos sync: {len(problems)} divergence(s)")
            return 1
        import struct as _s
        nodes = _s.unpack("<H", DATA.read_bytes()[6:8])[0]
        print(f"templeos sync: {len(views)} views, {len(CONSTANTS)} constants, "
              f"{nodes} research nodes, {len(seen)} policy levers, "
              f"{len(acts) - len(ACTIONS_SKIPPED)}/{len(acts)} actions, "
              f"{len(SKIPPED) + len(ACTIONS_SKIPPED)} skipped on the record")
        return 0

    OUT.write_text(text)
    print(f"{OUT.relative_to(ROOT)}: {len(CONSTANTS)} constants, {len(views)} views")
    for v in views:
        print(f"  {v}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
