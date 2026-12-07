import os, sys
ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PATHS = os.path.join(ROOT, "tools", "campaign_builders", "paths")
os.chdir(ROOT)
# Doggerland: flood paths per stage, places in the scenario, and the script.
import sys, io, json, zipfile, os
sys.path.insert(0, "tools")
import generate_scenario as g, numpy as np
from PIL import Image

SCEN = "tools/data/scenarios/doggerland6150bc.json"
scen = json.load(open(SCEN))
p = g.raise_land("data/STDmaps/map.odmap", scen)
z = zipfile.ZipFile(p)
prov = json.loads(z.read("provinces.json"))
a = np.array(Image.open(io.BytesIO(z.read("provinces.png"))).convert("RGB")).astype(np.uint32)
ids = (a[:, :, 0] << 16) | (a[:, :, 1] << 8) | a[:, :, 2]
h, w = ids.shape
byname = {v["name"]: int(k) for k, v in prov.items() if v["iso_a3"] == "DGL"}
os.unlink(p)

STAGES = {
    "south": ["Leman Bank", "Broad Fourteens", "Brown Bank"],
    "east": ["Horns Reef", "Frisian Fens"],
    "west": ["Outer Silver Pit", "Silver Pit"],
    "plain": ["Well Bank", "Oyster Ground", "Elbow"],
    "hills": ["Dogger Hills", "Tail End"],
}
lon = lambda x: round(x * 360 / w - 180, 4)
lat = lambda y: round(90 - y * 180 / h, 4)


def runs(pids):
    m = np.isin(ids, list(pids))
    ys, xs = np.nonzero(m)
    out = []
    for y in range(ys.min(), ys.max() + 1):
        row = np.nonzero(m[y])[0]
        if not len(row):
            continue
        start = prev = row[0]
        for x in list(row[1:]) + [None]:
            if x is not None and x == prev + 1:
                prev = x
                continue
            out.append(f"M {lon(start)} {lat(y)} L {lon(prev + 1)} {lat(y)} L {lon(prev + 1)} {lat(y + 1)} L {lon(start)} {lat(y + 1)} Z")
            if x is not None:
                start = prev = x
    return " ".join(out)


def inside(pid):
    ys, xs = np.nonzero(ids == pid)
    cx, cy = xs.mean(), ys.mean()
    i = ((xs - cx) ** 2 + (ys - cy) ** 2).argmin()
    return [lon(xs[i] + 0.5), lat(ys[i] + 0.5)]


paths = {k: runs(byname[n] for n in v) for k, v in STAGES.items()}
places = {"$comment": "Longitude, latitude. Doggerland's provinces do not exist on the base map; these points are inside them as tools/generate_scenario.py raises them (written by the campaign's build script)."}
for k, v in STAGES.items():
    places[k] = [inside(byname[n]) for n in v]
places["doggerland"] = "DGL"
places["silverpit"] = inside(byname["Silver Pit"])
places["frisia"] = [6.2, 53.2]
places["jutland"] = [8.6, 56.2]
places["north"] = [5.8, 58.9]
scen["campaign"]["places"] = places
json.dump(scen, open(SCEN, "w"), indent=2, ensure_ascii=False)
open(SCEN, "a").write("\n")
print({k: len(v) for k, v in paths.items()})

FENS = "M -0.35 53.62 L 0.2 53.62 L 0.42 53.1 L 0.36 52.72 L -0.3 52.72 Z"

T = r'''#OD/MapEngine/6
# The Drowning Land -- Doggerland, 6150 BC.
#
# One turn is a month, and the sea keeps a faster calendar here than it did:
# what took the real North Sea centuries takes this one two and a half years.
# The land drowns in five stages, four of them on a schedule everybody can
# read in the tides:
#
#   month 4    the south: the marsh road to the River People
#   month 9    the east, all at once -- the wave nobody saw coming
#   month 15   the west: the walk to the Hill People
#   month 22   the plain
#   month 30   the Dogger Hills, and the end
#
# One number decides it: the People, a hundred now. Floods, hunger, the boats
# and every bargain cost some of them. At the end the Dogger folk need a home
# that is not under the sea, and enough of themselves left to live in it.
#
# Every way out:
#
#   go south with the River People, and pay their price     the Dogger name ends
#   settle the Fens beside the Hill People, and keep their welcome
#   take a shore from the Fjord People by boat
#   sail north to the empty fjords, with boats enough
#
# and every way to lose: the People run out, or the hills drown with them on.
include "places"

# ── The board, at turn zero ──────────────────────────────────────────────────
# Nobody fights anybody: there is nothing to fight for yet but the land that is
# going. What the Dogger folk take, they take in this script.
foreach country in world
    if country.iso != "DOG"
        truce DOG country.iso 999
    endif
    if country.iso != "BRI"
        truce BRI country.iso 999
    endif
    if country.iso != "RHI"
        truce RHI country.iso 999
    endif
    if country.iso != "JUT"
        truce JUT country.iso 999
    endif
next

set var.home = ""
set var.boats = 0
set var.raid = 0
set var.raid_turn = 0
set var.hill_asked = 0
set var.hill_spurned = 0
set var.river_spurned = 0
set var.reprisal = 0
set var.tongue = 0
set var.welcome_on = 0
set var.next = 4

objective home "Find the People a home the sea will not take"
meter people "The People" 100 100
meter sea "Months before the sea comes again" 4 4

jump opening

label opening
waitUntil campaign.started
dialog briefing wait

# ── Every month, in one flow: the sea, hunger, the bargains ─────────────────
# ONE flow for every conversation, because the engine has a single dialogue
# slot and two flows asking at once would take each other's answers.
label month
wait 1 turns
if campaign.outcome != ""
    stop
endif
set var.t = map.turn
set var.loss = 0
# Hunger: the less land, the less to eat, until there is somewhere to go.
if var.home == ""
    set var.n = 0
    foreach province in array.doggerland
        if province.owner == "DOG"
            set var.n = var.n + 1
        endif
    next
    if var.n <= 5
        set var.loss = var.loss + 1
    endif
    if var.n <= 2
        set var.loss = var.loss + 1
    endif
endif
# The price of every home.
if var.home == "river"
    set var.loss = var.loss + 1
endif
# The first winters anywhere new are hard; the north's are harder.
if var.home != "" and var.t - var.home_turn <= 6
    set var.loss = var.loss + 1
endif
if var.home == "north" and var.t - var.home_turn <= 6
    set var.loss = var.loss + 1
endif
if var.raid == 1
    set var.loss = var.loss + 2
endif
meter people clamp(meter.people - var.loss, 0, 100)
if var.next > var.t
    meter sea var.next - var.t
endif
print "month {var.t}: people {meter.people} (-{var.loss}); home {var.home}; boats {var.boats}; raid {var.raid}; DOG {country.DOG.province_count} provinces"
if meter.people <= 0
    objective home failed
    lose "There is nobody left to carry the stories. The sea took the land, and hunger and the long walks took the people, and the Dogger folk are a name nobody is left to say."
    stop
endif
# The Hill People's welcome: strangers wear it down, and crowds faster.
if var.home == "fens"
    set var.w = 2
    if meter.people > 60
        set var.w = 3
    endif
    meter welcome clamp(meter.welcome - var.w, 0, 100)
    if meter.welcome <= 0
        jump driven_out
    endif
endif
label after_welcome
# The raid on the Fjord People's shore.
if var.raid == 1
    set var.f = var.boats * 4 + round(meter.people / 10) - 10
    meter foothold clamp(meter.foothold + var.f, 0, 100)
    if meter.foothold >= 100
        jump raid_won
    endif
    if meter.people < 30
        jump raid_failed
    endif
endif
label after_raid
if var.t == 4
    jump flood_south
endif
if var.t == 9
    jump wave
endif
if var.t == 15
    jump flood_west
endif
if var.t == 22
    jump flood_plain
endif
if var.t >= 30
    jump the_end
endif

# ── What the month brings ────────────────────────────────────────────────────
label events
if var.t == 1
    jump river
endif
if var.t == 2 and var.home == ""
    jump fen_edge
endif
if var.t == 3 and var.home == "" and var.river_spurned == 1
    jump marsh_closing
endif
if var.t == 5 or var.t == 12 or var.t == 18
    jump boats
endif
if (var.t == 7 or var.t == 13 or var.t == 19) and var.home == "" and var.raid == 0
    jump fjord
endif
if var.t == 8 and var.home == "river"
    jump levy
endif
if (var.t == 10 or var.t == 16) and var.home == "" and var.hill_spurned == 0
    jump fen_edge
endif
if var.t == 11 and var.home == "fens"
    jump deer
endif
if var.t == 17 and var.home == "fens"
    jump ford
endif
if var.t == 20 and var.home == "" and var.boats >= 4
    jump north
endif
if var.t == 20 and var.home == "river"
    jump tongue
endif
if var.t == 23 and var.home == "fens"
    jump warband
endif
if var.t == 26 and var.home == ""
    jump hills_only
endif
if var.reprisal > 0 and var.t == var.reprisal
    jump reprisal
endif
jump month

# ── The sea ──────────────────────────────────────────────────────────────────
label flood_south
set var.next = 15
foreach province in array.south
    set province.troops 0
    set province.population 0
next
cede array.south to UNC
terrain sea svg "@SOUTH@"
meter people clamp(meter.people - 6, 0, 100)
meter sea 11 11
dialog flood_south wait
jump events

label wave
dialog omen wait
if dialog.choice == "drag"
    jump wave_drag
endif
if dialog.choice == "gather"
    jump wave_gather
endif
meter people clamp(meter.people - 5, 0, 100)
set var.boats = max(var.boats - 2, 0)
jump wave_hits

label wave_drag
meter people clamp(meter.people - 10, 0, 100)
jump wave_hits

label wave_gather
meter people clamp(meter.people - 25, 0, 100)
set var.boats = max(var.boats - 2, 0)

label wave_hits
foreach province in array.east
    set province.troops 0
    set province.population 0
next
cede array.east to UNC
terrain sea svg "@EAST@"
if var.boats > 0
    meter boats var.boats
endif
if var.boats == 0 and var.raid == 0
    meter boats remove
endif
dialog wave wait
jump events

label flood_west
set var.next = 22
foreach province in array.west
    if province.id != var.silverpit or var.home != "fens"
        set province.troops 0
        set province.population 0
    endif
next
cede var.outersilverpit to UNC
if var.home != "fens"
    cede var.silverpit to UNC
endif
terrain sea svg "@WEST@"
meter people clamp(meter.people - 8, 0, 100)
meter sea 7 7
dialog flood_west wait
jump events

label flood_plain
set var.next = 30
foreach province in array.plain
    set province.troops 0
    set province.population 0
next
cede array.plain to UNC
terrain sea svg "@PLAIN@"
meter people clamp(meter.people - 10, 0, 100)
meter sea 8 8
dialog flood_plain wait
jump events

# ── The end: the hills go under ──────────────────────────────────────────────
label the_end
foreach province in array.hills
    set province.troops 0
    set province.population 0
next
cede array.hills to UNC
terrain sea svg "@HILLS@"
meter sea remove
if var.home == "" or meter.people < 20
    jump end_lost
endif
objective home done
if var.home == "river" and var.tongue == 1
    win "There is no Doggerland any more, and no Dogger folk. There are River People who build their houses on mounds against the floods, and sing at weddings about a country under the sea that none of them has seen."
    stop
endif
if var.home == "river"
    win "The terp villages of the north shore are River People's country, and Dogger folk's. They speak their own tongue at home and the River tongue at market, and nobody remembers which was first."
    stop
endif
if var.home == "fens"
    win "The Fens are wet, flat and full of fowl, which is to say they are home. The Hill People call the newcomers the Sea People, and a generation from now will not be able to say where one people ends and the other begins."
    stop
endif
if var.home == "jutland"
    win "The shore of the Fjord People is the Dogger folk's now, bought with boats and blood. The middens grow higher every year. The sea is still rising, but here the land is rising faster."
    stop
endif
win "The fjords of the north are cold, steep and empty, and the fish do not know whose they are. The Dogger folk came in boats, and stayed a people of boats; their grandchildren will sail further still."
stop

label end_lost
objective home failed
if var.home != ""
    lose "The Dogger folk found a home, and too few of them lived to reach it. A handful of families on a strange shore do not make a people; in a generation they are somebody else's."
    stop
endif
lose "The last of the Dogger folk stood on the hills when the sea came over them. The fishermen of later ages pull up antler and flint in their nets from a hundred miles out, and wonder who left it there."
stop

# ── The River People ─────────────────────────────────────────────────────────
label river
dialog river wait
if dialog.choice == "south"
    set var.cross = 4
    jump go_south
endif
set var.river_spurned = 1
jump month

label marsh_closing
dialog marsh_closing wait
if dialog.choice == "south"
    set var.cross = 8
    jump go_south
endif
jump month

label go_south
set var.home = "river"
set var.home_turn = map.turn
cede var.frisia to DOG
meter people clamp(meter.people - var.cross, 0, 100)
objective home "Keep faith with the River People"
dialog went_south wait
jump month

label levy
dialog levy wait
if dialog.choice == "send"
    meter people clamp(meter.people - 8, 0, 100)
    jump month
endif
jump river_lost

label tongue
dialog tongue wait
if dialog.choice == "yes"
    set var.tongue = 1
    jump month
endif
jump river_lost

label river_lost
cede var.frisia to RHI
set var.home = ""
objective home "Find the People a home the sea will not take"
dialog river_lost wait
jump month

# ── The Hill People ──────────────────────────────────────────────────────────
label fen_edge
set var.hill_asked = var.hill_asked + 1
dialog fen_edge wait
if dialog.choice != "ask"
    if var.t >= 16
        set var.hill_spurned = 1
    endif
    jump month
endif
set var.home = "fens"
set var.home_turn = map.turn
morph var.silverpit svg "@FENS@"
cede var.silverpit to DOG
set country.DOG.treasury 0
set var.cross = 5
if var.t >= 15 and var.boats < 2
    set var.cross = 10
endif
meter people clamp(meter.people - var.cross, 0, 100)
set var.wel = 50
if var.hill_asked == 2
    set var.wel = 35
endif
if var.hill_asked >= 3
    set var.wel = 25
endif
meter welcome "The Hill People's welcome" var.wel 100
objective home "Keep the Hill People's welcome"
dialog fens_given wait
jump month

label deer
dialog deer wait
if dialog.choice == "share"
    meter welcome clamp(meter.welcome + 10, 0, 100)
    meter people clamp(meter.people - 3, 0, 100)
    jump month
endif
meter welcome clamp(meter.welcome - 12, 0, 100)
jump month

label ford
dialog ford wait
if dialog.choice == "pay"
    meter welcome clamp(meter.welcome + 6, 0, 100)
    meter people clamp(meter.people - 2, 0, 100)
    jump month
endif
meter welcome clamp(meter.welcome - 18, 0, 100)
jump month

label warband
dialog warband wait
if dialog.choice == "go"
    meter welcome clamp(meter.welcome + 15, 0, 100)
    meter people clamp(meter.people - 6, 0, 100)
    jump month
endif
meter welcome clamp(meter.welcome - 10, 0, 100)
jump month

label driven_out
set var.home = ""
set var.hill_spurned = 1
meter welcome remove
morph var.fensowner svg "@FENS@"
if province.{var.silverpit}.owner == "DOG" and var.t >= 15
    cede var.silverpit to UNC
endif
meter people clamp(meter.people - 8, 0, 100)
objective home "Find the People a home the sea will not take"
dialog driven_out wait
jump after_welcome

# ── Boats, and the Fjord People ──────────────────────────────────────────────
label boats
dialog boats wait
if dialog.choice != "build"
    jump month
endif
set var.boats = var.boats + 2
meter people clamp(meter.people - 3, 0, 100)
meter boats "Boats" var.boats 12
jump month

label fjord
dialog fjord wait
if dialog.choice != "raid"
    jump month
endif
if var.boats < 3
    jump too_few_boats
endif
set var.raid = 1
set var.raid_turn = map.turn
meter foothold "A foothold on the Fjord shore" 0 100
objective raid "Take a shore from the Fjord People"
jump month

label too_few_boats
dialog too_few_boats wait
jump month

label raid_won
set var.raid = 0
set var.home = "jutland"
set var.home_turn = map.turn
set var.reprisal = map.turn + 6
cede var.jutland to DOG
meter foothold remove
objective raid done
dialog raid_won wait
jump after_raid

label raid_failed
set var.raid = 0
meter foothold remove
objective raid failed
dialog raid_failed wait
jump after_raid

label reprisal
set var.reprisal = 0
meter people clamp(meter.people - 5, 0, 100)
dialog reprisal wait
jump month

label north
dialog north wait
if dialog.choice != "sail"
    jump month
endif
set var.home = "north"
set var.home_turn = map.turn
set var.cross = max(24 - var.boats * 3, 0)
meter people clamp(meter.people - var.cross, 0, 100)
cede var.north to DOG
dialog sailed_north wait
jump month

label hills_only
dialog hills_only wait
jump month
'''
# A second "places" entry for the Fens' owner, and Outer Silver Pit by name.
places["outersilverpit"] = inside(byname["Outer Silver Pit"])
places["fensowner"] = [-0.1, 53.1]
scen["campaign"]["places"] = places
json.dump(scen, open(SCEN, "w"), indent=2, ensure_ascii=False)
open(SCEN, "a").write("\n")

T = (T.replace("@SOUTH@", paths["south"]).replace("@EAST@", paths["east"])
      .replace("@WEST@", paths["west"]).replace("@PLAIN@", paths["plain"])
      .replace("@HILLS@", paths["hills"]).replace("@FENS@", FENS))
d = "tools/data/campaigns/doggerland6150bc/scripts"
os.makedirs(d, exist_ok=True)
open(d + "/campaign.txt", "w").write(T)
print("script", len(T))
