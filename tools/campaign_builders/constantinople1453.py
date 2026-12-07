import os, sys
ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PATHS = os.path.join(ROOT, "tools", "campaign_builders", "paths")
os.chdir(ROOT)
S=PATHS
eu=open(S+"/path_eu.txt").read(); asia=open(S+"/path_as.txt").read()
txt = r'''#OD/MapEngine/6
# The Queen of Cities -- Constantinople, October 1452.
#
# One turn is a month. The siege begins in April whatever the player does,
# unless they give the city up first. It is fought by this script, not by the
# armies on the map: the walls, the garrison and the Sultan's patience are
# numbers, and the player's choices move them. Three clocks:
#
#   the walls              the guns take them down; the masons put them back
#   the city's heart       what makes eight thousand men fight like twenty
#   the Sultan's patience  every assault thrown back spends it; at 0, he goes
#
# Every way out:
#
#   exhaust the Sultan's patience                  the siege is lifted
#   Hungary marches, and the walls hold 3 months   relief
#   accept the Sultan's terms before the siege     the Morea, as his friend
#   sail for the Morea, and hold it 8 months       Rome is wherever the Emperor is
#
# and every way to lose: the city falls with the Emperor in it, or the Morea
# falls after him.
include "places"

# ── The board, at turn zero ──────────────────────────────────────────────────
# The walled city is a few pixels of the base map's Istanbul province. Carve it
# out: the rest of Thrace to the Thracian province, the Asian shore to
# Bithynia, both the Sultan's. Crete joins Venice's islands.
morph var.thrace svg "EU_PATH"
morph var.bithynia svg "AS_PATH"
morph var.islands svg "M 23.4 35.75 L 26.4 35.75 L 26.4 34.8 L 23.4 34.8 Z"
set province.{var.city}.population 50000
set province.{var.city}.troops 7000
set province.{var.morea}.troops 3000
set province.{var.city}.fortification 5
set province.{var.morea}.fortification 3

# Nobody fights anybody. The siege is the script's; the Sultan may not start
# it early, and the Emperor may not start it at all.
foreach country in world
    if country.iso != "BYZ"
        truce BYZ country.iso 999
    endif
    if country.iso != "OTT"
        truce OTT country.iso 999
    endif
next

set var.siege = 0
set var.siege_start = 0
set var.founder = 0
set var.union = 0
set var.captain = 0
set var.asked = 0
set var.hungary_turn = 0
set var.hungary_in = 0
set var.hungary_since = 0
set var.fleet = 0
set var.sailed = 0
set var.sail_turn = 0
set var.sail_offered = 0
set var.gcap = 10000

objective winter "Find friends before the spring"
objective city "The City must not fall"
meter walls "The walls" 100 100
meter heart "The city's heart" 60 100
meter sultan "The Sultan's patience" 100 100
meter venice "Venice's interest" 20 100

spawn garrison
jump diary

# ── The garrison: only so many men fit on the walls, or can be fed ──────────
label garrison
wait 1 turns
if campaign.outcome != "" or var.sailed == 1
    stop
endif
# The garrison is the script's: exactly as many men as the walls can hold and
# the city can feed, whatever the armies on the map have been doing.
if province.{var.city}.owner == "BYZ"
    set province.{var.city}.troops var.gcap
endif
# Venetian and Genoese credit: the Empire is broke, and has been for a century,
# but the bankers keep the garrison paid while there is a city to lend to. A
# bankrupt Empire would otherwise disband its own walls, and the Morea revolt.
if country.BYZ.treasury < 150
    set country.BYZ.treasury 150
endif
set var.cowner = province.{var.city}.owner
set var.cmen = province.{var.city}.troops
set var.mmen = province.{var.morea}.troops
print "month {map.turn}: city {var.cowner}, {var.cmen} men; Morea {var.mmen}"
jump garrison

# ── The siege, month by month ────────────────────────────────────────────────
label siege
set var.siege = 1
set var.siege_start = map.turn
objective winter remove
label siege_month
wait 1 turns
if campaign.outcome != "" or var.sailed == 1
    stop
endif
# The guns, and the night's work.
set var.bombard = 12
if var.founder == 2
    set var.bombard = 20
endif
set var.repair = 3
if var.captain == 1
    set var.repair = 6
endif
meter walls clamp(meter.walls - var.bombard + var.repair, 0, 100)
set province.{var.city}.fortification clamp(round(meter.walls / 20), 0, 5)
# The assault.
set var.men = var.gcap
set var.defence = round(var.men / 250 * meter.heart / 100)
if var.founder == 1
    set var.defence = var.defence + 6
endif
set var.attack = round(meter.sultan * (0.1 + 0.9 * (100 - meter.walls) / 100))
print "month {map.turn}: walls {meter.walls}; heart {meter.heart}; sultan {meter.sultan}; men {var.men}; attack {var.attack} vs defence {var.defence}"
if var.attack > var.defence
    jump fallen
endif
# Thrown back. Every assault that fails costs him more than men.
set var.cost = 4 + round(var.defence / 8)
if var.hungary_in == 1
    set var.cost = var.cost + 5
endif
if var.fleet == 1
    set var.cost = var.cost + 3
endif
meter sultan clamp(meter.sultan - var.cost, 0, 100)
# And every month inside the walls costs bread.
meter heart clamp(meter.heart - 2, 0, 100)
if meter.sultan <= 0
    peace OTT BYZ truce 60
    objective city done
    win "The Sultan has burned his siege engines and marched for Edirne. His viziers said it could not be done, and the army agreed with them. Rome has outlasted another conqueror -- for now, which is how Rome has always done it."
    stop
endif
if var.hungary_in == 1 and map.turn - var.hungary_since >= 3
    peace OTT BYZ truce 60
    objective relief done
    objective city done
    win "With the Hungarians burning his Danube forts, the Sultan cannot stay in front of the walls. He goes north to save his own empire, and the City is still the City."
    stop
endif
if map.turn >= 24
    peace OTT BYZ truce 60
    objective city done
    win "Two years, and the walls still stand. No sultan can keep an army in the field that long; this one goes home to explain why."
    stop
endif
jump siege_month

label fallen
cede var.city to OTT
objective city failed
lose "The Turks came through a postern somebody had left open, at the Kerkoporta, on the morning of the third assault. The Emperor was last seen in the breach by the Romanus gate. Rome ended where it began, in a single city, after two thousand years."
stop

# ── The Morea, after the City ────────────────────────────────────────────────
label morea
set var.sailed = 1
set var.sail_turn = map.turn
cede var.city to OTT
objective city remove
objective morea "Hold the Morea for eight months"
meter walls remove
meter heart remove
meter sultan "The Sultan's attention" 60 100
truce OTT BYZ 0
set country.OTT.at_war_with BYZ true
set province.{var.morea}.fortification 4
reinforce BYZ 10000 as militia at var.morea
spawn morea_front
spawn morea_cap
dialog sailed wait
stop

label morea_front
wait 1 turns
if campaign.outcome != ""
    stop
endif
if country.BYZ.province_count == 0
    objective morea failed
    lose "The Isthmus wall fell in a day. The last Emperor's brothers fled to Rome and Corfu, and sold the title to the first king who would pay for it."
    stop
endif
meter sultan clamp(meter.sultan - 5, 0, 100)
if map.turn - var.sail_turn >= 8
    peace OTT BYZ truce 60
    objective morea done
    win "The Sultan has a new capital to build, and an empire to run from it. The Morea is a little Rome on a mountain, and it is still Rome."
    stop
endif
reinforce BYZ 3000 as militia at var.morea
jump morea_front

# What the Sultan sends south, from a capital he has only just taken.
label morea_cap
wait 1 turns
if campaign.outcome != ""
    stop
endif
set var.omen = 0
foreach province in array.greece
    if province.owner == "OTT"
        set var.omen = var.omen + province.troops
    endif
next
set var.ocap = round(max(province.{var.morea}.troops, 8000) * (0.6 + meter.sultan / 100))
set var.mg = province.{var.morea}.troops
print "morea: OTT {var.omen} in Greece, cap {var.ocap}; Morea garrison {var.mg}"
if var.omen > var.ocap
    foreach province in array.greece
        if province.owner == "OTT"
            set province.troops round(province.troops * var.ocap / var.omen)
        endif
    next
endif
jump morea_cap

# ── One conversation a month, at most ───────────────────────────────────────
label diary
waitUntil campaign.started
dialog briefing wait
label diary_month
wait 1 turns
if campaign.outcome != "" or var.sailed == 1
    stop
endif
set var.m = map.turn
if var.m == 1
    jump founder
endif
if var.m == 2
    jump union
endif
if var.m == 3
    jump captain
endif
if var.m == 4
    jump hungary
endif
if var.m == 5
    jump terms
endif
if var.m == 6
    jump siege_begins
endif
if var.m == 7
    jump ships
endif
if var.m == 8
    jump omen
endif
if var.m == 9
    jump venice
endif
if var.m == 10
    jump albania
endif
label diary_late
if var.asked == 1 and var.hungary_in == 0 and var.m >= var.hungary_turn
    jump hungary_marches
endif
if var.siege == 1 and var.sail_offered == 0 and (meter.walls <= 60 or meter.heart <= 25)
    jump sail
endif
jump diary_month

label founder
dialog founder wait
if dialog.choice == "pay"
    jump founder_paid
endif
set var.founder = 2
dialog founder_gone wait
jump diary_month

label founder_paid
set var.founder = 1
set country.BYZ.treasury round(country.BYZ.treasury / 2)
dialog founder_ours wait
jump diary_month

label union
dialog union wait
if dialog.choice == "proclaim"
    set var.union = 1
    meter venice clamp(meter.venice + 30, 0, 100)
    meter heart clamp(meter.heart - 20, 0, 100)
    jump diary_month
endif
if dialog.choice == "defer"
    meter venice clamp(meter.venice + 10, 0, 100)
    meter heart clamp(meter.heart - 5, 0, 100)
    jump diary_month
endif
meter heart clamp(meter.heart + 10, 0, 100)
meter venice clamp(meter.venice - 10, 0, 100)
jump diary_month

label captain
dialog captain wait
if dialog.choice == "lemnos"
    set var.captain = 1
    set var.gcap = var.gcap + 3000
    reinforce BYZ 3000 as assault at var.city
    meter heart clamp(meter.heart + 5, 0, 100)
endif
jump diary_month

label hungary
dialog hungary wait
if dialog.choice != "ask"
    jump diary_month
endif
if var.union == 0
    jump hungary_refuses
endif
set var.asked = 1
set var.hungary_turn = map.turn + 6
objective hungary "Hold until the Hungarians are across the Danube"
dialog hungary_yes wait
jump diary_month

label hungary_refuses
dialog hungary_no wait
jump diary_month

label terms
dialog terms wait
if dialog.choice == "accept"
    cede var.city to OTT
    peace OTT BYZ truce 60
    puppet BYZ of OTT
    objective winter done
    objective city remove
    win "The Emperor rode out of the Golden Gate with his court and his relics, and the Sultan rode in without a shot. Rome is a despotate in the Peloponnese, the Sultan's friend for as long as he finds it useful. Its people are alive. Its city is not its own."
    stop
endif
jump diary_month

label siege_begins
spawn siege
dialog siege wait
jump diary_month

label ships
dialog ships wait
if dialog.choice == "fireships"
    set var.gcap = max(var.gcap - 1000, 0)
    set province.{var.city}.troops var.gcap
    meter heart clamp(meter.heart - 3, 0, 100)
    meter sultan clamp(meter.sultan - 3, 0, 100)
    jump diary_late
endif
meter heart clamp(meter.heart - 8, 0, 100)
jump diary_late

label omen
dialog omen wait
if dialog.choice == "bread"
    set country.BYZ.treasury round(country.BYZ.treasury / 2)
    meter heart clamp(meter.heart - 3, 0, 100)
    jump diary_late
endif
meter heart clamp(meter.heart - 8, 0, 100)
jump diary_late

label venice
if meter.venice >= 50
    jump venice_fleet
endif
dialog no_fleet wait
jump diary_late

label venice_fleet
set var.fleet = 1
set var.gcap = var.gcap + 5000
reinforce BYZ 5000 as assault at var.city
meter sultan clamp(meter.sultan - 10, 0, 100)
meter heart clamp(meter.heart + 10, 0, 100)
dialog fleet wait
jump diary_late

label albania
dialog albania wait
if dialog.choice == "pay"
    set country.BYZ.treasury 0
    truce OTT ALB 0
    set country.ALB.at_war_with OTT true
    meter sultan clamp(meter.sultan - 10, 0, 100)
endif
jump diary_late

label hungary_marches
set var.hungary_in = 1
set var.hungary_since = map.turn
truce OTT HUN 0
truce OTT WAL 0
set country.HUN.at_war_with OTT true
join WAL HUN against OTT
reinforce HUN 30000 at array.hungary_border
meter sultan clamp(meter.sultan - 15, 0, 100)
objective hungary done
objective relief "Hold the walls three months more"
dialog hungary_marches wait
jump diary_month

label sail
set var.sail_offered = 1
dialog sail wait
if dialog.choice == "sail"
    jump morea
endif
meter heart clamp(meter.heart + 12, 0, 100)
dialog stayed wait
jump diary_month
'''
txt = txt.replace("EU_PATH", eu).replace("AS_PATH", asia)
open("tools/data/campaigns/constantinople1453/scripts/campaign.txt","w").write(txt)
