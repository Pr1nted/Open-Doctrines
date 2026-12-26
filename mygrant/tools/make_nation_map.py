#!/usr/bin/env python3
"""Derive the bridge's nation maps from an .odmap.

Writes two files the bridge reads at startup:
  mygrant_nation_map.json   ISO-A3 -> OD country id
  mygrant_cid_to_name.json  OD country id -> country name

The name is what GD5 keys its nation_data on, so it is the country_id the
bridge must report to a GD5 client.
"""

import json
import sys
import zipfile
from pathlib import Path


def build(odmap_path):
    with zipfile.ZipFile(odmap_path) as z:
        with z.open("countries.json") as f:
            countries = json.load(f)

    iso_to_cid = {}
    cid_to_name = {}
    for cid_str, c in countries.items():
        iso = c.get("iso_a3", "")
        name = c.get("name", "")
        if iso:
            iso_to_cid[iso] = int(cid_str)
        if name:
            cid_to_name[cid_str] = name
    return iso_to_cid, cid_to_name


def province_keys(bundle_dir):
    """GD5 province id -> json_key, from the converted GD5 map bundle."""
    with open(Path(bundle_dir) / "map_data.json") as f:
        map_data = json.load(f)
    return {str(p["id"]): key for key, p in map_data.items() if "id" in p}


def main(argv):
    odmap = argv[1] if len(argv) > 1 else "data/STDmaps/map.odmap"
    outdir = Path(argv[2]) if len(argv) > 2 else Path("/tmp")
    bundle = argv[3] if len(argv) > 3 else "/tmp/mygrant_gd5_map"

    iso_to_cid, cid_to_name = build(odmap)

    (outdir / "mygrant_nation_map.json").write_text(json.dumps(iso_to_cid))
    (outdir / "mygrant_cid_to_name.json").write_text(json.dumps(cid_to_name))
    print(f"{len(iso_to_cid)} ISO codes, {len(cid_to_name)} names -> {outdir}")

    # OD and GD5 share province ids (checked by id and name on the shipped
    # map), so the id is the join; the json_key is what GD5 snapshots use.
    keys = province_keys(bundle)
    (outdir / "mygrant_id_to_key.json").write_text(json.dumps(keys))
    print(f"{len(keys)} province keys -> {outdir}")

    write_geo(odmap, bundle, outdir)
    return 0


def write_geo(odmap, bundle, outdir):
    """What the bridge needs to put OD ships on the GD5 map and read orders back.

    mygrant_prov_center.txt  one line per GD5 province: "id lon lat"
    mygrant_sea_grid.txt     "w h cell" then h rows of w GD5 province ids, the id
                             under the middle of each cell (the layer is
                             8192x4096 equirectangular, as OD's ships use)
    mygrant_ships.txt        OD's starting fleet in OD order: "index type cid lat lon health"
    """
    import zipfile
    from PIL import Image

    W, H, CELL = 8192, 4096, 32
    with open(Path(bundle) / "map_data.json") as f:
        map_data = json.load(f)
    key_to_id = {}
    lines = []
    for key, prov in map_data.items():
        if "id" not in prov:
            continue
        # keys look like "(R, G, B)"; read them without a pattern.
        rgb = tuple(int(v) for v in key.strip("() ").split(","))
        key_to_id[rgb] = prov["id"]
        cx, cy = prov.get("center", [0, 0])
        lines.append(f"{prov['id']} {cx / W * 360.0 - 180.0:.4f} {90.0 - cy / H * 180.0:.4f}")
    (outdir / "mygrant_prov_center.txt").write_text("\n".join(lines) + "\n")
    # "id water n1 n2 ..." -- GD5 refuses a move that skips a province, so the
    # bridge walks neighbours itself (sea for ships, land for armies).
    nb = [f"{p['id']} {0 if p.get('terrain') == 'plains' else 1} " + " ".join(str(n) for n in p.get("neighbors", []))
          for p in map_data.values() if "id" in p]
    (outdir / "mygrant_neighbors.txt").write_text("\n".join(nb) + "\n")

    img = Image.open(Path(bundle) / "id_map.png").convert("RGB")
    px = img.load()
    cols, rows = W // CELL, H // CELL
    out = [f"{cols} {rows} {CELL}"]
    for r in range(rows):
        y = r * CELL + CELL // 2
        out.append(" ".join(str(key_to_id.get(px[c * CELL + CELL // 2, y], 0)) for c in range(cols)))
    (outdir / "mygrant_sea_grid.txt").write_text("\n".join(out) + "\n")

    with zipfile.ZipFile(odmap) as z:
        ships = json.loads(z.read("ships.json"))
    sl = [f"{i} {sh['type']} {sh['country_id']} {sh['lat']:.5f} {sh['lon']:.5f} {sh.get('health', 100)}"
          for i, sh in enumerate(ships)]
    (outdir / "mygrant_ships.txt").write_text("\n".join(sl) + "\n")
    print(f"geo: {len(lines)} centres, {cols}x{rows} grid, {len(sl)} ships -> {outdir}")


if __name__ == "__main__":
    sys.exit(main(sys.argv))
