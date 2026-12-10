#!/usr/bin/env python3
"""Write each shipped map's starting air forces as an air.json member.

Phase 6 of docs/design/military-budget-and-air-plan.md. The file is
DECLARATIVE -- research per country, structures per province, aircraft by role
and count -- and the game makes the designs at load with odair::autoDesign
(Game_Loading.cpp, "THE MAP'S AIR FORCES"). So there is one copy of the design
rules, in C++, and nothing here can ship an aircraft the catalogue refuses.

PROJECT-AUTHORED ONLY. No air-base dataset is read: like the oil fields and
ethnic groups that replaced GREG and ACOR (NOTICE.md), the placement is derived
from what the map already holds -- an army's size says how big an air force it
fields, and a country's most industrial provinces are where it has one.

  * how many airfields: the larger of sqrt(troops / 200,000) and
    sqrt(industry levels above 2, summed), capped by era
  * where: the country's highest-industry provinces, ties by population then id
  * AA sites: about half as many, at the next most industrial provinces
  * what it flies: by ERA, a table below keyed by map file, because the maps
    carry no date the tool could read reliably

  python3 tools/generate_air.py                 # every shipped map, in place
  python3 tools/generate_air.py --check         # exit 1 if any map is stale
  python3 tools/generate_air.py --dry-run 1939  # print, write nothing
"""
import argparse
import json
import math
import os
import sys
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MAPS = os.path.join(ROOT, "data", "STDmaps")
sys.path.insert(0, os.path.join(ROOT, "tools"))
from update_odmap_member import update  # noqa: E402

PISTON = ["air1", "air2", "air3", "aa1", "aa2",
          "ap_trainer", "ap_fighter1", "ap_fighter2", "ap_bomber1", "ap_bomber2", "ap_transport1",
          "ap_engine1", "ap_engine2", "ap_engine3", "ap_tank1", "ap_tank2", "ap_tank3",
          "ap_armour1", "ap_armour2", "ap_gun1", "ap_gun2", "ap_gun3", "ap_rack1", "ap_rack2", "ap_rack3",
          "ap_rack4"]
LATE_WAR = PISTON + ["ap_engine4", "ap_fighter3", "ap_armour3"]
JET = LATE_WAR + ["aa3", "ap_engine5", "ap_bomber3", "ap_transport2", "ap_tank4", "ap_gun4"]
EARLY = ["air1", "air2", "ap_trainer", "ap_fighter1", "ap_engine1", "ap_tank1", "ap_gun1", "ap_rack1"]

# era: (research, troops per airfield^2, cap, main field level, other level, AA level or 0, roles by level)
ERAS = {
    "none": None,
    "early": (EARLY, 2_000_000, 1, 2, 2, 0, {2: [("intercept", 6)]}),
    "piston": (PISTON, 200_000, 5, 3, 2, 1,
               {2: [("intercept", 8), ("escort", 4)],
                3: [("intercept", 10), ("escort", 6), ("bombing", 8), ("paradrop", 4)]}),
    "late_war": (LATE_WAR, 200_000, 6, 3, 2, 2,
                 {2: [("intercept", 10), ("escort", 6)],
                  3: [("intercept", 12), ("escort", 8), ("bombing", 10), ("paradrop", 6)]}),
    "jet": (JET, 200_000, 6, 3, 3, 3,
            {3: [("intercept", 14), ("escort", 8), ("bombing", 8), ("ship_strike", 6), ("paradrop", 6)]}),
}
ERA_OF = {
    "1914": "none", "rome50bc": "none", "mars": "none", "tutorial": "none",
    "1918": "early",
    "1936cp": "piston", "1939": "piston",
    "1945": "late_war",
    "1962": "jet", "1962ax": "jet", "1984": "jet", "1990": "jet", "map": "jet",
    # The campaigns: left out until Dec 2026, so every one of them started
    # with no air force at all, 2021 and 1990 included.
    "campaign_carthage149bc": "none", "campaign_constantinople1453": "none",
    "campaign_doggerland6150bc": "none", "campaign_paraguay1864": "none",
    "campaign_waterline1672": "none",
    "campaign_britain1919": "early",
    "campaign_poland1939": "piston", "campaign_yellowriver1938": "piston",
    "campaign_tibet1950": "late_war",
    "campaign_ussr1990": "jet", "campaign_ukraine2021": "jet",
}

# Belligerents with an army and no aircraft: movements, not states.
NO_AIR = {"map": {"MLC", "RCD", "UNI", "SPL"}}


def build(archive, era):
    spec = ERAS[era]
    if spec is None:
        return None
    research, perField, cap, mainLvl, otherLvl, aaLvl, roles = spec
    with zipfile.ZipFile(archive) as z:
        names = set(z.namelist())
        provinces = json.loads(z.read("provinces.json"))
        armies = json.loads(z.read("armies.json")) if "armies.json" in names else {}
        resources = json.loads(z.read("resources.json")) if "resources.json" in names else {}
        population = json.loads(z.read("population.json")) if "population.json" in names else {}
    owner = {int(k): int(v.get("country_id", 0)) for k, v in provinces.items()}
    grounded = {int(v["country_id"]) for v in provinces.values()
                if v.get("iso_a3") in NO_AIR.get(os.path.basename(archive)[:-len(".odmap")], ())}
    troops = {}
    for pid, units in armies.items():
        for u in units:
            troops[u["country_id"]] = troops.get(u["country_id"], 0) + int(u.get("count", 0))

    def industry(pid):
        r = resources.get(str(pid), {})
        return int((r.get("industry") or {}).get("level", 0))

    def pop(pid):
        v = population.get(str(pid), 0)
        return int(v if isinstance(v, (int, float)) else (v.get("population", 0) if isinstance(v, dict) else 0))

    # Industry above the level-2 floor most provinces sit at, so it measures
    # an industrial base rather than how much land a country has.
    works = {}
    for pid, cid in owner.items():
        works[cid] = works.get(cid, 0) + max(0, industry(pid) - 2)

    out = {"version": 1, "research": {}, "structures": {}, "aircraft": {}}
    for cid in sorted(set(troops) | set(works)):
        if cid <= 0 or cid in grounded:
            continue
        # Whichever says more: the army, or the industry. Neither alone covers
        # every map -- Modern Day places troops only where there is a war or a
        # standoff, so the USA, France and Japan have none, and 1939's Soviet
        # Union has an army of five million on industry that barely registers.
        n = min(cap, max(int(math.sqrt(troops.get(cid, 0) / perField)),
                         int(math.sqrt(works.get(cid, 0)))))
        if n <= 0:
            continue
        mine = [p for p, c in owner.items() if c == cid]
        if not mine:
            continue
        mine.sort(key=lambda p: (-industry(p), -pop(p), p))
        aa = (n // 2) if aaLvl else 0
        fields, guns = mine[:n], mine[n:n + aa]
        out["research"][str(cid)] = research
        for i, pid in enumerate(fields):
            lvl = mainLvl if i == 0 else otherLvl
            out["structures"][str(pid)] = {"k": "airfield", "l": lvl}
            wing = roles.get(lvl) or roles.get(max(k for k in roles if k <= lvl), [])
            out["aircraft"][str(pid)] = [{"role": r, "n": c} for r, c in wing]
        for pid in guns:
            out["structures"][str(pid)] = {"k": "aa", "l": aaLvl}
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("maps", nargs="*", help="map names (default: every map in the era table)")
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--dry-run", action="store_true")
    a = ap.parse_args()
    stale = []
    for name in (a.maps or sorted(ERA_OF)):
        archive = os.path.join(MAPS, name + ".odmap")
        if not os.path.exists(archive):
            continue
        era = ERA_OF.get(name, "none")
        doc = build(archive, era)
        payload = (json.dumps(doc, indent=1, sort_keys=True) + "\n").encode() if doc else None
        with zipfile.ZipFile(archive) as z:
            have = z.read("air.json") if "air.json" in z.namelist() else None
        summary = ("none" if doc is None else
                   "%d countries, %d structures, %d aircraft" % (
                       len(doc["research"]), len(doc["structures"]),
                       sum(e["n"] for v in doc["aircraft"].values() for e in v)))
        print("%-9s %-9s %s" % (name, era, summary))
        if a.dry_run:
            continue
        if payload is None:
            continue    # an era with no air forces ships no air.json at all
        if have == payload:
            continue
        if a.check:
            stale.append(name)
            continue
        update(archive, "air.json", payload)
    if stale:
        print("stale air.json in: " + ", ".join(stale) + " -- run tools/generate_air.py")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
