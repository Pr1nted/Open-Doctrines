import os, sys
ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PATHS = os.path.join(ROOT, "tools", "campaign_builders", "paths")
os.chdir(ROOT)
# Writes tools/data/campaigns/ussr1990/scripts/campaign.txt: eleven republics
# have the same secession block, which is not worth typing eleven times.
G = [  # group key, meter label, start loyalty, monthly drift, republics
    ("ukraine", "Ukraine", 50, 4, [("ukraine", "UKR", "Ukraine", "#d9b43a")]),
    ("west", "Belarus and Moldova", 50, 4, [("belarus", "BLR", "Belarus", "#b04a4a"), ("moldova", "MDA", "Moldova", "#3a62a8")]),
    ("caucasus", "The Caucasus", 30, 4, [("georgia", "GEO", "Georgia", "#a8322d"), ("armenia", "ARM", "Armenia", "#d08a2a"), ("azerbaijan", "AZE", "Azerbaijan", "#2a8aa8")]),
    ("asia", "Central Asia", 70, 3, [("kazakhstan", "KAZ", "Kazakhstan", "#3aa8c8"), ("uzbekistan", "UZB", "Uzbekistan", "#4aa86a"),
                                      ("turkmenistan", "TKM", "Turkmenistan", "#3a8a4a"), ("tajikistan", "TJK", "Tajikistan", "#c84a4a"),
                                      ("kyrgyzstan", "KGZ", "Kyrgyzstan", "#d8503a")]),
]
REPS = [r for g in G for r in g[4]]
o = []
w = o.append
w('''#OD/MapEngine/6
# The Union Treaty -- the Soviet Union, August 1990.
#
# One turn is a month. Every republic has a loyalty that the economy wears
# down, month by month; a republic whose loyalty runs out declares
# independence. Russia's runs out and there is no Union left to save.
# The hardliners' patience falls with every concession, and when it is gone,
# they move.
#
# Every way out:
#
#   sign a Union Treaty with Russia, Ukraine and seven more   a renewed Union
#   hold every republic by force for two years                 the old Union
#   a Commonwealth of the republics that left in peace         the managed divorce
#   two years, and Russia, Ukraine and seven more still in     a smaller Union
#
# and every way to lose: Russia leaves, or the coup succeeds without you.
#
# A republic garrisoned by the army loses loyalty more slowly: the map is a
# lever, not only a board. A republic that leaves at war can be taken back,
# and counts as in again once it has no province left.
include "places"

# ── The board, at turn zero ──────────────────────────────────────────────────
# Nobody fights the Soviet Union but the republics it loses. The Gulf is
# someone else's war.
foreach country in world
    if country.iso != "SOV"
        truce SOV country.iso 999
    endif
next

set var.reform = 0
set var.force = 0
set var.treaty = 0
set var.coup = 0
set var.junta = 0
set var.hard_gone = 0
set var.cw = 0
set var.peaceful_gone = 0
set var.signed = 0
''')
for g, label, start, drift, reps in G:
    w(f'set var.lo_{g} = {start}')
    for r, iso, name, col in reps:
        w(f'set var.in_{r} = 1')
        w(f'set var.war_{r} = 0')
w('set var.lo_russia = 55')
w('set var.hard = 60')
w('')
w('objective union "Keep the Union together"')
w('meter russia "Russia" var.lo_russia 100')
for g, label, start, drift, reps in G:
    w(f'meter {g} "{label}" var.lo_{g} 100')
w('meter hard "Hardliners\' patience" var.hard 100')
w('''
spawn loyalty
jump diary

# ── Loyalty: the economy wears every republic down, every month ─────────────
label loyalty
wait 1 turns
if campaign.outcome != ""
    stop
endif
# The economy gets worse every half-year; the market plan takes a point off.
set var.drift = 3 + floor(map.turn / 6)
if var.reform == 1
    set var.drift = var.drift - 1
endif
# Russia: its own parliament, its own president, its own ambitions -- held
# down, once Moscow has shown it will use them, by the army standing in it.
set var.rgarrison = 0
if var.force == 1
    set var.men = 0
    foreach province in array.russia
        if province.owner == "SOV"
            set var.men = var.men + province.troops
        endif
    next
    set var.rgarrison = min(round(var.men / 1000000), var.drift)
endif
set var.lo_russia = clamp(var.lo_russia - var.drift - 1 + var.rgarrison, 0, 100)
meter russia var.lo_russia
if var.lo_russia <= 0
    jump russia_leaves
endif
if var.hard_gone == 0 and var.junta == 0
    set var.hard = clamp(var.hard - 1, 0, 100)
    meter hard var.hard
endif''')
for g, label, start, drift, reps in G:
    cond = " or ".join(f"var.in_{r} == 1" for r, *_ in reps)
    w(f'''# {label}
set var.men = 0''')
    for r, *_ in reps:
        w(f'''foreach province in array.{r}
    if province.owner == "SOV"
        set var.men = var.men + province.troops
    endif
next''')
    w(f'''# Soldiers steady a republic only once Moscow has shown it will use them.
set var.garrison = 0
if var.force == 1
    set var.garrison = min(round(var.men / 300000), var.drift - 1)
endif
if {cond}
    set var.lo_{g} = clamp(var.lo_{g} - var.drift{'' if drift == 4 else (' + ' + str(4 - drift) if drift < 4 else ' - ' + str(drift - 4))} + var.garrison, 0, 100)
    meter {g} var.lo_{g}
endif''')
    for r, iso, name, col in reps:
        w(f'''if var.in_{r} == 1 and var.lo_{g} <= 0
    jump sec_{r}
endif
label back_{r}
if var.in_{r} == 0 and var.war_{r} == 1 and country.{iso}.province_count == 0
    set var.in_{r} = 1
    set var.war_{r} = 0
    set var.lo_{g} = max(var.lo_{g}, 20)
    meter {g} var.lo_{g}
    print "{name} is back in the Union, by force"
endif''')
w('''set var.count = 1''')
for r, *_ in REPS:
    w(f'set var.count = var.count + var.in_{r}')
w('''print "month {map.turn}: union {var.count}/12; russia {var.lo_russia} ukraine {var.lo_ukraine} west {var.lo_west} caucasus {var.lo_caucasus} asia {var.lo_asia} hard {var.hard}; SOV {country.SOV.troops} men"
jump loyalty

# A republic goes: in peace, unless Moscow has shown it answers with tanks.
''')
for g, label, start, drift, reps in G:
    for r, iso, name, col in reps:
        w(f'''label sec_{r}
set var.in_{r} = 0
array create left_{r}
foreach province in array.{r}
    if province.owner == "SOV"
        array push left_{r} province.id
    endif
next
if array.left_{r}.length == 0
    jump back_{r}
endif
if var.force == 1
    set var.war_{r} = 1
    secede array.left_{r} as {iso} "{name}" color {col}
    truce SOV {iso} 0
else
    set var.peaceful_gone = var.peaceful_gone + 1
    secede array.left_{r} as {iso} "{name}" in peace color {col}
    truce SOV {iso} 999
endif
print "{name} declares independence"
jump back_{r}
''')
w('''label russia_leaves
objective union failed
lose "Russia has left the Union. There is a flag over the Kremlin that is not yours, and a President of the USSR who is president of nothing."
stop

# ── The diary: one conversation a month, at most ─────────────────────────────
label diary
waitUntil campaign.started
dialog briefing wait

label diary_month
wait 1 turns
if campaign.outcome != ""
    stop
endif
set var.m = map.turn
# The hardliners move when their patience is gone, or in August if it is
# running low. Russia decides whether they succeed.
if var.coup == 0 and var.hard_gone == 0 and (var.hard <= 0 or (var.m >= 12 and var.hard < 50))
    jump coup
endif
if var.m == 1
    jump five_hundred
endif
if var.m == 3
    jump georgia
endif
if var.m == 5
    jump vilnius
endif
if var.m == 7
    jump referendum
endif
if var.m == 9
    jump novo
endif
if var.m == 12 and var.coup == 0
    jump august_quiet
endif
label diary_late
if var.m >= 13 and var.signed == 0 and var.treaty > 0 and var.junta == 0
    jump signing
endif
if var.m >= 16 and var.cw == 0 and var.peaceful_gone >= 3 and var.force == 0
    jump commonwealth
endif
if var.m >= 24
    jump the_end
endif
jump diary_month

label august_quiet
dialog august_quiet wait
jump diary_late

label five_hundred
dialog five_hundred wait
if dialog.choice == "adopt"
    set var.reform = 1
    jump all_plus_10
endif
set var.hard = clamp(var.hard + 10, 0, 100)
set var.lo_russia = clamp(var.lo_russia - 10, 0, 100)
set var.lo_ukraine = clamp(var.lo_ukraine - 5, 0, 100)
jump show

label all_plus_10
set var.hard = clamp(var.hard - 20, 0, 100)
set var.lo_russia = clamp(var.lo_russia + 10, 0, 100)
set var.lo_ukraine = clamp(var.lo_ukraine + 10, 0, 100)
set var.lo_west = clamp(var.lo_west + 10, 0, 100)
set var.lo_caucasus = clamp(var.lo_caucasus + 10, 0, 100)
set var.lo_asia = clamp(var.lo_asia + 5, 0, 100)
jump show

label georgia
dialog georgia wait
if dialog.choice == "troops"
    set var.force = 1
    set var.hard = clamp(var.hard + 15, 0, 100)
    set var.lo_caucasus = clamp(var.lo_caucasus - 10, 0, 100)
    reinforce SOV 150000 at array.georgia
    jump show
endif
set var.hard = clamp(var.hard - 10, 0, 100)
set var.lo_caucasus = clamp(var.lo_caucasus + 15, 0, 100)
jump show

label vilnius
dialog vilnius wait
if dialog.choice == "storm"
    set var.force = 1
    set var.hard = clamp(var.hard + 25, 0, 100)
    set var.lo_russia = clamp(var.lo_russia - 10, 0, 100)
    set var.lo_ukraine = clamp(var.lo_ukraine - 10, 0, 100)
    set var.lo_west = clamp(var.lo_west - 10, 0, 100)
    set var.lo_caucasus = clamp(var.lo_caucasus - 10, 0, 100)
    truce SOV LTU 0
    set country.SOV.at_war_with LTU true
    reinforce SOV 200000 at var.vilnius
    jump stormed
endif
set var.hard = clamp(var.hard - 20, 0, 100)
set var.lo_ukraine = clamp(var.lo_ukraine + 5, 0, 100)
set var.lo_west = clamp(var.lo_west + 5, 0, 100)
set var.lo_caucasus = clamp(var.lo_caucasus + 5, 0, 100)
set var.lo_asia = clamp(var.lo_asia + 5, 0, 100)
dialog let_go wait
jump show

label stormed
dialog stormed wait
jump show

label referendum
dialog referendum wait
if dialog.choice != "hold"
    jump show
endif
set var.lo_russia = clamp(var.lo_russia + 15, 0, 100)
set var.lo_ukraine = clamp(var.lo_ukraine + 10, 0, 100)
set var.lo_west = clamp(var.lo_west + 10, 0, 100)
set var.lo_asia = clamp(var.lo_asia + 15, 0, 100)
set var.lo_caucasus = clamp(var.lo_caucasus - 5, 0, 100)
dialog referendum_held wait
jump show

label novo
dialog novo wait
if dialog.choice == "sovereign"
    set var.treaty = 1
    set var.hard = clamp(var.hard - 30, 0, 100)
    set var.lo_russia = clamp(var.lo_russia + 20, 0, 100)
    jump show
endif
if dialog.choice == "federation"
    set var.treaty = 2
    set var.hard = clamp(var.hard - 10, 0, 100)
    jump show
endif
if dialog.choice == "none"
    set var.hard = clamp(var.hard + 10, 0, 100)
    set var.lo_russia = clamp(var.lo_russia - 5, 0, 100)
    set var.lo_ukraine = clamp(var.lo_ukraine - 5, 0, 100)
    set var.lo_west = clamp(var.lo_west - 5, 0, 100)
    set var.lo_caucasus = clamp(var.lo_caucasus - 5, 0, 100)
    set var.lo_asia = clamp(var.lo_asia - 5, 0, 100)
    jump show
endif
set var.treaty = 3
set var.hard = clamp(var.hard + 20, 0, 100)
set var.lo_russia = clamp(var.lo_russia - 15, 0, 100)
set var.lo_ukraine = clamp(var.lo_ukraine - 10, 0, 100)
jump show

label show
meter russia var.lo_russia
meter ukraine var.lo_ukraine
meter west var.lo_west
meter caucasus var.lo_caucasus
meter asia var.lo_asia
if var.hard_gone == 0 and var.junta == 0
    meter hard var.hard
endif
jump diary_month

# ── August: the coup ─────────────────────────────────────────────────────────
label coup
set var.coup = 1
dialog coup wait
if dialog.choice == "join"
    set var.junta = 1
    set var.force = 1
    meter hard remove
    objective union "Hold the Union together, by force"
    reinforce SOV 500000
    set var.lo_russia = clamp(var.lo_russia - 10, 0, 100)
    set var.lo_ukraine = clamp(var.lo_ukraine - 20, 0, 100)
    set var.lo_west = clamp(var.lo_west - 20, 0, 100)
    set var.lo_caucasus = clamp(var.lo_caucasus - 30, 0, 100)
    set var.lo_asia = clamp(var.lo_asia - 10, 0, 100)
    jump junta
endif
# Without you: Russia decides.
if var.lo_russia < 40
    objective union failed
    lose "The Committee has the country, and you have a dacha in Crimea with the phones cut. The Union will last exactly as long as the tanks do."
    stop
endif
set var.hard_gone = 1
set var.treaty = 1
meter hard remove
set var.lo_russia = clamp(var.lo_russia + 10, 0, 100)
set var.lo_ukraine = clamp(var.lo_ukraine - 10, 0, 100)
set var.lo_west = clamp(var.lo_west - 10, 0, 100)
set var.lo_caucasus = clamp(var.lo_caucasus - 10, 0, 100)
set var.lo_asia = clamp(var.lo_asia - 5, 0, 100)
dialog coup_failed wait
jump show

label junta
dialog junta wait
jump show

# ── The signing: each republic signs only if it is loyal enough for the draft ─
label signing
set var.signed = 1
set var.need = 30
if var.treaty == 2
    set var.need = 45
endif
if var.treaty == 3
    set var.need = 60
endif
dialog signed wait
''')
for g, label, start, drift, reps in G:
    w(f'if var.lo_{g} < var.need')
    for r, iso, name, col in reps:
        w(f'''    if var.in_{r} == 1
        set var.lo_{g} = 0
    endif''')
    w('endif')
w('''# Those that would not sign leave at the next month's reckoning; count who signs.
set var.count = 1''')
for g, label, start, drift, reps in G:
    for r, *_ in reps:
        w(f'if var.in_{r} == 1 and var.lo_{g} >= var.need\n    set var.count = var.count + 1\nendif')
w('''print "treaty: {var.count} of 12 sign (need loyalty {var.need})"
if var.lo_russia >= var.need and var.in_ukraine == 1 and var.lo_ukraine >= var.need and var.count >= 9
    objective union done
    win "The Union Treaty is signed: {var.count} republics, one flag, and a centre that keeps the army and very little else. It is not the Union you inherited. It is a Union."
    stop
endif
objective treaty "The treaty failed. Keep Russia, Ukraine and seven more for two years"
jump show

# ── The Commonwealth: what is left of the ones that left in peace ───────────
label commonwealth
set var.cw = 1
dialog commonwealth wait
if dialog.choice != "accept"
    jump show
endif
set var.cwn = 1
''')
for r, iso, name, col in REPS:
    w(f'''if var.in_{r} == 1
    set var.cwn = var.cwn + 1
endif
if var.in_{r} == 0 and var.war_{r} == 0 and country.{iso}.province_count > 0
    puppet {iso} of SOV
    set var.cwn = var.cwn + 1
endif''')
w('''if var.cwn >= 9 and var.lo_russia > 0
    objective union done
    win "The Union is gone. In its place: a Commonwealth of {var.cwn} states, one army, one rouble for now, and nobody shooting. History will call it a collapse. It could have been so much worse."
    stop
endif
jump show

# ── Two years ────────────────────────────────────────────────────────────────
label the_end
set var.count = 1''')
for r, *_ in REPS:
    w(f'set var.count = var.count + var.in_{r}')
w('''if var.count >= 12
    objective union done
    win "Two years, and the Union stands, all twelve republics of it. It costs an army to hold it, and it will keep costing one."
    stop
endif
if var.count >= 9 and var.in_ukraine == 1
    objective union done
    win "Two years, and {var.count} republics are still in the Union. Smaller, poorer, and still the largest country on Earth."
    stop
endif
objective union failed
lose "Two years, and the Union is {var.count} republics that cannot agree what they are. The flag comes down on New Year's Eve; nobody can remember who ordered it."
stop
''')
open("tools/data/campaigns/ussr1990/scripts/campaign.txt", "w").write("\n".join(o))
