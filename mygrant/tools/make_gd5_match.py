#!/usr/bin/env python3
"""Turn a Dragoman GD5 map bundle into a GD5 world an OD match can start from.

Dragoman converts the MAP (provinces, owners, buildings, flags). It does not know
the bridge, so what is left in its bundle is not enough to play: nobody holds a
core, nobody has the techs for the buildings and ships they own, OD's armies are
named for a unit GD5 does not have, and OD's fleet is not on the sea. This tool
adds exactly those, reading everything from the .odmap, and invents no rule:

  cores       every owner holds what it owns as its own (OD has no cores)
  research    GD5 techs set from how far each OD research line is done, by the
              same line-to-category table the bridge uses (research_lines.json)
  armies      OD's armies as GD5 ground units tagged od-army-<province>-<cid>
  ships       OD's fleet as GD5 naval units tagged od-ship-<index>, in the GD5
              province under each ship (the tag is how the bridge reads orders
              back; see bridge.cpp)
  stocks      treasury -> materials, population -> manpower, at a stated rate

Usage:
  make_gd5_match.py --odmap data/STDmaps/map.odmap --bundle /tmp/mygrant_gd5_map \
      --gd5 ~/CLionProjects/bench-competitors/gd5-release --out /tmp/mygrant_gd5_match
"""

import argparse
import json
import shutil
import sys
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import make_nation_map  # noqa: E402  (province_keys, write_geo)

LINES = json.loads((HERE.parent / "data" / "research_lines.json").read_text())

# OD's starting research: Game::initResearchTrees, tier by country (mirrored; the
# test in tests/research_map_test.py checks it against Game_Research.cpp).
TIER1 = ["USA", "CHN", "GBR", "FRA", "DEU", "JPN"]
TIER2 = ["ITA", "BRA", "RUS", "CAN", "MEX", "IDN", "ESP", "TUR", "THA", "CHE", "POL", "NLD", "SAU", "AUS",
         "KOR", "SWE", "NOR", "DNK", "BEL", "AUT", "CZE", "FIN", "PRT", "GRC", "IRL"]
TIER1_NODES = ["fort1", "fort2", "fort3", "ind1", "ind2", "ind3", "ind4", "ind5", "port1", "port2", "port3",
               "basic_training", "navy1", "navy2", "arty1"]
TIER2_NODES = ["fort1", "fort2", "ind1", "ind2", "ind3", "port1", "port2", "basic_training", "navy1", "arty1"]
TIER3_NODES = ["ind1", "basic_training"]


def start_nodes(iso):
    if iso in TIER1:
        return set(TIER1_NODES)
    if iso in TIER2:
        return set(TIER2_NODES)
    return set(TIER3_NODES)


def line_fraction(line, done):
    nodes = LINES["od_lines"][line]
    return sum(1 for n in nodes if n in done) / len(nodes)


def tech_line(tech, category):
    t = LINES["tech_line"].get(tech)
    if t:
        return t
    return LINES["category_line"][category]


def req_met(research, req):
    """GD5's own requirement shapes: {tech: level}, {'OR': [...]}, {'AND': [...]}, 'MATCH_LEVEL'."""
    for key, val in req.items():
        if key == "OR":
            if not any(req_met(research, r) for r in val):
                return False
        elif key == "AND":
            if not all(req_met(research, r) for r in val):
                return False
        elif val == "MATCH_LEVEL":
            continue
        elif research.get(key, 0) < val:
            return False
    return True


def research_for(done, tree, year_lo, year_hi):
    """GD5 research levels for a country whose OD research holds the nodes in `done`.

    Industry is matched level to level (OD ind1..indN lets a province reach industry
    N, GD5's `factory` level N lets it build Factory Lvl N, and its chain of older
    techs is what `factory` requires). Everything else is matched by how far the
    OD line is done, spread over the GD5 years year_lo..year_hi.
    """
    research = {}
    ind_done = sum(1 for n in LINES["od_lines"]["industry"] if n in done and n.startswith("ind") and n[3:].isdigit())
    for _ in range(len(tree) + 1):
        changed = False
        for tech, data in tree.items():
            line = tech_line(tech, data["category"])
            if line == "industry" and data["category"] == "INDUSTRY":
                if tech == "factory":
                    level = min(ind_done, data.get("max_lvl", ind_done))
                else:
                    level = 1 if ind_done > 0 else (1 if tech == "basic_factory" else 0)
            else:
                year = year_lo + line_fraction(line, done) * (year_hi - year_lo)
                level = sum(1 for y in data.get("years", []) if y <= year)
                if tech in ("infantry_type", "cavalry"):
                    level = max(level, 1)
                level = min(level, data.get("max_lvl", level))
            if level and not req_met(research, data.get("req", {})):
                level = 0
            if level != research.get(tech, 0):
                research[tech] = level
                changed = True
        if not changed:
            break
    return research


def step_table(tree, year_lo, year_hi):
    """For each OD line and step k (the k-th node done), what GD5 must reach.

    Written as "line k tech level" for every tech whose level at step k is above
    its level at step k-1 and is a GD5 tech of that line. The bridge reads it to
    turn an OD research order into the GD5 techs that stand for it.
    """
    rows = []
    for line, nodes in LINES["od_lines"].items():
        prev = research_for(set(), tree, year_lo, year_hi)
        for k in range(1, len(nodes) + 1):
            cur = research_for(set(nodes[:k]), tree, year_lo, year_hi)
            for tech, level in cur.items():
                if level > prev.get(tech, 0) and tech_line(tech, tree[tech]["category"]) == line:
                    # "dep:N" needs that tech at level N; "dep:=" needs it one above this tech's own
                    # level (GD5's MATCH_LEVEL: level L+1 of this tech wants level L+1 of the other).
                    needs = " ".join("%s:%s" % (t, "=" if v == "MATCH_LEVEL" else v)
                                     for t, v in tree[tech].get("req", {}).items()
                                     if (isinstance(v, int) or v == "MATCH_LEVEL") and t not in ("OR", "AND"))
                    rows.append(("%s %d %s %d %s" % (line, k, tech, level, needs)).rstrip())
            prev = cur
    return rows


def best_unit(tree, library, family, tech, level):
    """The highest unit of `family` whose research level is within `level`."""
    best, order = None, -1
    for name, u in library.items():
        meta = u.get("metadata", {})
        req = meta.get("research", {})
        lvl = req.get("level")
        if lvl is None:
            lvl = max(1, sum(1 for y in tree[tech].get("years", []) if y <= req.get("year", 0)))
        if meta.get("family") == family and req.get("tech") == tech and lvl <= level:
            if meta.get("tier_order", 0) > order:
                best, order = name, meta.get("tier_order", 0)
    return best


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--odmap", default="data/STDmaps/map.odmap")
    ap.add_argument("--bundle", default="/tmp/mygrant_gd5_map")
    ap.add_argument("--gd5", required=True, help="GD5 install (its data/json is read, nothing is imported)")
    ap.add_argument("--out", default="/tmp/mygrant_gd5_match")
    ap.add_argument("--no-units", action="store_true",
                    help="leave OD's armies and ships out: for an OD host, whose bridge sends them itself")
    ap.add_argument("--tables", default="/tmp", help="where the bridge's side tables go")
    ap.add_argument("--year-lo", type=int, default=1800)
    ap.add_argument("--year-hi", type=int, default=2000)
    ap.add_argument("--materials-per-treasury", type=float, default=1000.0)
    ap.add_argument("--fuel-per-material", type=float, default=0.05,
                    help="starting fuel as a share of materials: OD's map carries no fuel stock, and GD5 buildings cost fuel")
    ap.add_argument("--manpower-per-person", type=float, default=0.001)
    args = ap.parse_args()

    gd5 = Path(args.gd5)
    tree = json.loads((gd5 / "data/json/research_template.json").read_text())
    library = json.loads((gd5 / "data/json/unit_data.json").read_text())
    out = Path(args.out)
    if out.exists():
        shutil.rmtree(out)
    shutil.copytree(args.bundle, out)

    with zipfile.ZipFile(args.odmap) as z:
        countries = json.loads(z.read("countries.json"))
        armies = json.loads(z.read("armies.json"))
        ships = json.loads(z.read("ships.json"))
        pop = json.loads(z.read("population.json"))
    cid_name = {int(k): v["name"] for k, v in countries.items() if v.get("name")}
    cid_iso = {int(k): v.get("iso_a3", "") for k, v in countries.items()}

    map_data = json.loads((out / "map_data.json").read_text())
    meta = json.loads((out / "meta.json").read_text())
    nations = meta["nation_data"]
    # The mutable side of a province (owner, cores, units) is read from meta.json's
    # "provinces" overlay, over the static map_data.json: edit the overlay.
    prov = meta["provinces"]
    key_by_id = {str(p["id"]): k for k, p in map_data.items() if "id" in p}

    # -- cores ----------------------------------------------------------------
    cored = 0
    for p in prov.values():
        if p.get("owner") and not p.get("cores"):
            p["cores"] = [p["owner"]]
            cored += 1

    # -- research and stocks --------------------------------------------------
    people = {}
    for pid, e in pop.items():
        total = e if isinstance(e, (int, float)) else e.get("population", e.get("total", 0))
        owner = prov.get(key_by_id.get(str(pid), ""), {}).get("owner")
        if owner and isinstance(total, (int, float)):
            people[owner] = people.get(owner, 0) + total
    by_name_iso = {cid_name[c]: cid_iso[c] for c in cid_name}
    research = {}
    for name, nd in nations.items():
        iso = by_name_iso.get(name)
        if iso is None:
            continue
        nd["research"] = research_for(start_nodes(iso), tree, args.year_lo, args.year_hi)
        research[name] = nd["research"]
        if name in people:
            nd["manpower"] = round(people[name] * args.manpower_per_person, 1)
        nd["materials"] = round(nd.get("materials", 0) * args.materials_per_treasury, 1)
        nd["fuel"] = round(nd["materials"] * args.fuel_per_material, 1)

    # -- armies ---------------------------------------------------------------
    for p in prov.values():
        p["units"] = [u for u in p.get("units", []) if u.get("type") in library]
    if args.no_units:
        armies, ships = {}, []
    placed = 0
    for pid, lst in armies.items():
        key = key_by_id.get(str(pid))
        if key is None:
            continue
        for e in lst:
            name = cid_name.get(e["country_id"])
            if not name or name not in research:
                continue
            unit = best_unit(tree, library, "Infantry Type", "infantry_type", research[name].get("infantry_type", 1)) \
                or "Flintlock Infantry I"
            mx = library[unit]["health"]
            men = e["count"]
            n = max(1, -(-men // (mx * 1000)))
            for k in range(n):
                share = men / n / 1000.0
                prov[key]["units"].append({
                    "type": unit, "owner": name, "health": round(share, 3), "max_health": mx,
                    "speed": library[unit]["speed"], "attack": library[unit]["attack"],
                    "defense": library[unit]["defense"], "level": 0,
                    "order": {"type": "MOVE", "path": []}, "custom_name": "", "naval_unit": False,
                    "unit_id": "od-army-%s-%s" % (pid, e["country_id"]) + ("" if n == 1 else "-%d" % k)})
                placed += 1

    # -- ships ----------------------------------------------------------------
    make_nation_map.write_geo(args.odmap, str(out), out)
    grid = (out / "mygrant_sea_grid.txt").read_text().split()
    gw, gh = int(grid[0]), int(grid[1])
    cells = [int(v) for v in grid[3:]]
    hull = {"destroyer": "Destroyer I", "carrier": "Aircraft Carrier I", "boat": "Carrack I"}
    fleet = 0
    for idx, sh in enumerate(ships):
        name = cid_name.get(sh["country_id"])
        unit = hull.get(sh["type"], "Destroyer I")
        cx = min(gw - 1, max(0, int((sh["lon"] + 180.0) / 360.0 * gw)))
        cy = min(gh - 1, max(0, int((90.0 - sh["lat"]) / 180.0 * gh)))
        key = key_by_id.get(str(cells[cy * gw + cx]))
        if not name or key is None:
            continue
        lib = library[unit]
        prov[key]["units"].append({
            "type": unit, "owner": name, "health": float(lib["health"] * sh.get("health", 100) // 100),
            "max_health": lib["health"], "speed": lib["speed"], "attack": lib["attack"],
            "defense": lib["defense"], "level": 0, "order": {"type": "MOVE", "path": []},
            "unit_id": "od-ship-%d" % idx, "custom_name": "OD ship %d" % idx, "naval_unit": True})
        fleet += 1

    (out / "meta.json").write_text(json.dumps(meta))
    (out / "mygrant_research.json").write_text(json.dumps(research))
    # What the bridge reads: the research steps, and the unit names per tech level.
    rows = step_table(tree, args.year_lo, args.year_hi)
    units = []
    for name, u in library.items():
        meta = u.get("metadata", {})
        req = meta.get("research", {})
        if meta.get("family") in ("Infantry Type", "Destroyer", "Carrack", "Aircraft Carrier") and "tech" in req:
            level = req.get("level")
            if level is None:   # an equipment date: the level is how many of the tech's years it needs
                level = max(1, sum(1 for y in tree[req["tech"]].get("years", []) if y <= req.get("year", 0)))
            units.append("%s %d %s" % (req["tech"], level, name))
    tables = Path(args.tables)
    tables.mkdir(parents=True, exist_ok=True)
    (tables / "mygrant_research_steps.txt").write_text("\n".join(rows) + "\n")
    (tables / "mygrant_units.txt").write_text("\n".join(sorted(units)) + "\n")
    print("%d research steps, %d unit names -> %s" % (len(rows), len(units), tables))
    print("cores %d, research for %d nations, armies %d units, fleet %d -> %s"
          % (cored, len(research), placed, fleet, out))
    return 0


if __name__ == "__main__":
    sys.exit(main())
