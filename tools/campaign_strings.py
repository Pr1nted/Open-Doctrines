#!/usr/bin/env python3
"""What a campaign shows the player outside its dialogue, for translation.

The dialogue is translated as whole files (dialog/<code>/*.oddlg, checked by
tools/dialog_check.py). Everything else a campaign says comes out of its
script and its cast: objectives, meter labels, endings, messages, and the
speakers' names and roles -- and the campaign's card on the Campaigns screen
(name, date, country, description), which generate_scenario.py copies from
lang/<code>.json into data/STDmaps/campaigns_index.json. Those are looked up, as written in English, in the
campaign's lang/<code>.json (Game::mapText), so a translation is a table from
the exact English to the translation.

    python3 tools/campaign_strings.py paraguay1864          # list the strings
    python3 tools/campaign_strings.py paraguay1864 --check  # every lang/*.json:
                                                            # missing, stale, and
                                                            # broken {placeholders}
    python3 tools/campaign_strings.py --all --check

A string with {var.x} in it is looked up BEFORE the value goes in, so the
translation keeps the placeholder, spelled exactly the same.
"""

import argparse
import glob
import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CAMPAIGNS = os.path.join(ROOT, "tools", "data", "campaigns")

# The statements whose text the player reads. `print` is a log line, not shown.
QUOTED = re.compile(r'"((?:[^"\\]|\\.)*)"')
STMT = re.compile(r'^\s*(objective|meter|win|lose|message)\b(.*)$')
PLACEHOLDER = re.compile(r"\{[^{}]+\}")


def script_strings(path):
    out = []
    with open(path, encoding="utf-8") as fh:
        for line in fh:
            m = STMT.match(line)
            if not m:
                continue
            kw, rest = m.groups()
            q = QUOTED.findall(rest)
            if kw == "objective":
                # objective KEY "text"; objective KEY done|failed|remove
                out += q[:1]
            elif kw == "meter":
                out += q[:1]                       # meter KEY "label" V [MAX]
            elif kw in ("win", "lose"):
                out += q[:1]
            elif kw == "message":
                out += q[:2]
    return out


def card_strings(cid):
    """The Campaigns screen's card: name, date, country, description."""
    p = os.path.join(ROOT, "tools", "data", "scenarios", cid + ".json")
    if not os.path.exists(p):
        return []
    with open(p, encoding="utf-8") as fh:
        scen = json.load(fh)
    camp = scen.get("campaign", {})
    return [scen.get("name", ""), scen.get("date", ""),
            camp.get("player_name", camp.get("player", "")), scen.get("description", "")]


def strings(cid):
    base = os.path.join(CAMPAIGNS, cid)
    found = card_strings(cid)
    for p in sorted(glob.glob(os.path.join(base, "scripts", "*.txt"))):
        found += script_strings(p)
    cast = os.path.join(base, "comms", "cast.json")
    if os.path.exists(cast):
        with open(cast, encoding="utf-8") as fh:
            for c in json.load(fh).get("characters", {}).values():
                for k in ("display", "role"):
                    if c.get(k):
                        found.append(c[k])
    seen, uniq = set(), []
    for s in found:
        if s and s not in seen:
            seen.add(s)
            uniq.append(s)
    return uniq


def check(cid):
    want = strings(cid)
    problems = 0
    for p in sorted(glob.glob(os.path.join(CAMPAIGNS, cid, "lang", "*.json"))):
        code = os.path.basename(p)[:-5]
        with open(p, encoding="utf-8") as fh:
            have = json.load(fh)
        missing = [s for s in want if not have.get(s)]
        stale = [s for s in have if s not in want and not s.startswith("_")]
        broken = [s for s in want if have.get(s) and
                  sorted(PLACEHOLDER.findall(s)) != sorted(PLACEHOLDER.findall(have[s]))]
        if missing or stale or broken:
            problems += 1
            print(f"{cid}/{code}: {len(missing)} missing, {len(stale)} stale, {len(broken)} broken placeholders")
            for s in broken:
                print(f"    placeholders differ: {s[:70]}")
    return problems


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("campaign", nargs="?")
    ap.add_argument("--all", action="store_true")
    ap.add_argument("--check", action="store_true")
    a = ap.parse_args()
    ids = sorted(os.listdir(CAMPAIGNS)) if a.all else [a.campaign]
    if not ids or ids == [None]:
        ap.error("name a campaign, or --all")
    if a.check:
        bad = sum(check(c) for c in ids)
        print(f"{len(ids)} campaign(s), {bad} language file(s) with problems")
        return 1 if bad else 0
    for c in ids:
        ss = strings(c)
        print(json.dumps({s: "" for s in ss}, ensure_ascii=False, indent=1))
        print(f"{c}: {len(ss)} strings, {sum(len(s.split()) for s in ss)} words", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
