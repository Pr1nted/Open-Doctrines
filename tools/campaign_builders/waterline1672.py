import os, sys
ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PATHS = os.path.join(ROOT, "tools", "campaign_builders", "paths")
os.chdir(ROOT)
S=PATHS
rest=open(S+"/path_nl_rest.txt").read(); f1=open(S+"/path_nl_flood1.txt").read(); f2=open(S+"/path_nl_flood2.txt").read()
t = r'''#OD/MapEngine/6
# The Water Line -- the Dutch Republic, April 1672.
#
# One turn is a month. France, England, Münster and Cologne declare war at
# once. The Republic cannot beat the French army; it can drown its own land
# between Holland and the French, and outlast the King. Three numbers:
#
#   Holland's purse     the flood and the war empty it; at 0, the States sue
#   the King's patience every month Holland stands spends it; at 0, peace
#   England's war       the fleet's to win; at 0, England makes peace
#
# The war is fought by this script, not by the armies on the map: left to the
# AI, the French simply landed half a million men on the Holland coast in the
# first month. The French advance on Holland is a number; the inundation --
# real ground, opening the sluices sinks the strips between Holland and the
# rest to water (terrain sea) -- is what stops it filling. Holland is the
# western province; the rest of the Republic can fall.
#
# Every way out:
#
#   exhaust the King's patience, Holland held     peace on the old borders
#   accept the King's terms while Holland holds   a smaller Republic
#   two and a half years, Holland held            the King goes home
#
# and every way to lose: Holland falls, or its purse runs dry.
include "places"

# ── The board, at turn zero ──────────────────────────────────────────────────
# Holland, West Friesland and Zeeland are one province of the base map with
# Utrecht and Brabant: give those to the eastern province, so the line runs
# between provinces.
morph var.east svg "REST_PATH"

# The war is the script's. Nobody fights anybody on the map.
foreach country in world
    if country.iso != "NLD"
        truce NLD country.iso 999
    endif
    if country.iso != "FRA"
        truce FRA country.iso 999
    endif
    if country.iso != "MUN"
        truce MUN country.iso 999
    endif
next
set province.{var.holland}.fortification 3
set province.{var.north}.fortification 3

set var.flood = 0
set var.flood_turn = 0
set var.asked = 0
set var.prince = 0
set var.brd = 0
set var.allies = 0
set var.eng_out = 0
set var.fleet_home = 0
set var.east_fallen = 0
set var.north_fallen = 0

objective holland "Holland must not fall"
meter purse "Holland's purse" 70 100
meter king "The King's patience" 100 100
meter england "England's war" 100 100
meter advance "The French advance on Holland" 0 100

spawn months
jump diary

# ── Every month: the purse, the King, the end ───────────────────────────────
label months
wait 1 turns
if campaign.outcome != ""
    stop
endif
# The French: the Generality lands go in the first summer whatever the
# Republic does; Holland is what the water decides.
if var.east_fallen == 0 and map.turn >= 2
    set var.east_fallen = 1
    cede var.east to FRA
    print "The French are in Utrecht"
endif
set var.a = 0
if map.turn >= 2
    set var.a = 16
    if var.flood == 1
        set var.a = 6
    endif
    if var.flood == 2
        set var.a = -2
    endif
    if var.prince >= 1
        set var.a = var.a - 3
    endif
    if var.allies == 1
        set var.a = var.a - 5
    endif
    set var.a = var.a - round(min(province.{var.holland}.troops / 60000, 1) * 4)
endif
meter advance clamp(meter.advance + var.a, 0, 100)
if meter.advance >= 100
    cede var.holland to FRA
    objective holland failed
    lose "The French are in Amsterdam. The States General signed whatever was put in front of them, in a room with French officers at the door. The Republic was a hundred years old."
    stop
endif
# The purse: trade pays a little in; the flood drowns more.
set var.p = 1
if var.flood == 1
    set var.p = -1
endif
if var.flood == 2
    set var.p = -3
endif
if var.brd == 1
    set var.p = var.p - 1
endif
meter purse clamp(meter.purse + var.p, 0, 100)
if meter.purse <= 0
    objective holland failed
    lose "Holland is bankrupt. The banks of Amsterdam have closed their doors, the soldiers have not been paid since the spring, and the States have sent to the King to ask what he wants. He wants everything, and gets it."
    stop
endif
# The King: Holland standing behind the water is a war he cannot finish.
set var.k = 0
if var.flood >= 1
    set var.k = 2
endif
if var.flood == 2
    set var.k = 4
endif
if var.brd == 1
    set var.k = var.k + 2
endif
if var.allies == 1
    set var.k = var.k + 5
endif
if var.eng_out == 1
    set var.k = var.k + 2
endif
meter king clamp(meter.king - var.k, 0, 100)
print "month {map.turn}: advance {meter.advance} ({var.a}); flood {var.flood}; purse {meter.purse}; king {meter.king}; england {meter.england}; NLD {country.NLD.province_count} provinces, {country.NLD.troops} men; FRA {country.FRA.troops}"
if meter.king <= 0
    if var.east_fallen == 1
        cede var.east to NLD
    endif
    objective holland done
    win "The King has gone home. His generals say the war is won, and his treasury says it cannot be paid for. Peace on the old borders, and the Republic has learned to keep an army."
    stop
endif
if map.turn >= 30
    if var.east_fallen == 1
        cede var.east to NLD
    endif
    objective holland done
    win "Two and a half years, and Holland still stands behind its water. The King has other wars to fight; he signs, and calls it a victory."
    stop
endif
jump months

# ── The water ────────────────────────────────────────────────────────────────
label flood_north
set var.flood = 1
terrain sea svg "FLOOD1"
jump diary_after_flood

label flood_full
set var.flood = 2
terrain sea svg "FLOOD1"
terrain sea svg "FLOOD2"
jump diary_after_flood

# ── One conversation a month, at most ───────────────────────────────────────
label diary
waitUntil campaign.started
dialog briefing wait
label diary_month
wait 1 turns
if campaign.outcome != ""
    stop
endif
set var.m = map.turn
if var.m == 1
    jump sluices
endif
if var.m == 2 and var.flood == 0
    jump sluices_again
endif
if var.m == 2
    jump admiral
endif
if var.m == 3
    jump terms
endif
if var.m == 4
    jump orange
endif
if var.m == 5
    jump elector
endif
if var.m == 6
    jump groningen
endif
if var.m == 9 and var.flood >= 1
    jump frost
endif
if var.m == 12
    jump hague
endif
if var.m == 16 and var.eng_out == 0
    jump texel
endif
label diary_late
if var.m == 10 and var.north_fallen == 0
    jump groningen_held
endif
if var.eng_out == 0 and meter.england <= 0
    jump english_peace
endif
if var.fleet_home == 0 and var.eng_out == 0 and meter.england >= 70 and (var.m == 7 or var.m == 19)
    jump landing
endif
jump diary_month

label sluices
dialog sluices wait
if dialog.choice == "full"
    jump flood_full
endif
if dialog.choice == "north"
    jump flood_north
endif
jump diary_month

label sluices_again
dialog sluices_again wait
if dialog.choice == "full"
    jump flood_full
endif
if dialog.choice == "north"
    jump flood_north
endif
jump admiral

label diary_after_flood
dialog rising wait
if map.turn == 2
    jump admiral
endif
jump diary_month

label admiral
dialog admiral wait
if dialog.choice == "fight"
    meter england clamp(meter.england - 35, 0, 100)
    jump diary_late
endif
set var.fleet_home = 1
jump diary_late

label terms
dialog terms wait
if dialog.choice == "accept" and province.{var.holland}.owner == "NLD"
    cede var.east to FRA
    objective holland done
    win "Holland lives, on the King's sufferance: the Generality lands are French, the Catholic churches are open, and every year an embassy goes to Versailles to say thank you. It is a peace. It is not the Republic."
    stop
endif
jump diary_late

label orange
dialog orange wait
if dialog.choice == "prince"
    set var.prince = 1
    reinforce NLD 20000 at var.holland
    meter purse clamp(meter.purse - 5, 0, 100)
    jump diary_late
endif
set var.prince = 2
reinforce NLD 10000 at var.holland
meter purse clamp(meter.purse - 15, 0, 100)
dialog orange_regents wait
jump diary_late

label elector
dialog elector wait
if dialog.choice == "pay"
    set var.brd = 1
    meter purse clamp(meter.purse - 10, 0, 100)
endif
jump diary_late

label groningen
dialog groningen wait
if province.{var.north}.troops < 5000
    jump groningen_lost
endif
jump diary_late

label groningen_lost
set var.north_fallen = 1
cede var.north to MUN
meter purse clamp(meter.purse - 5, 0, 100)
jump diary_late

label frost
dialog frost wait
if dialog.choice == "break"
    jump frost_break
endif
meter purse clamp(meter.purse - 6, 0, 100)
meter advance clamp(meter.advance + 30, 0, 100)
set province.{var.holland}.troops round(province.{var.holland}.troops * 0.7)
dialog ice_crossed wait
jump diary_late

label frost_break
meter purse clamp(meter.purse - 12, 0, 100)
meter advance clamp(meter.advance + 5, 0, 100)
dialog thaw wait
jump diary_late

label groningen_held
meter king clamp(meter.king - 5, 0, 100)
dialog groningen_held wait
jump diary_month

label hague
if var.prince == 1 or var.brd == 1
    jump hague_signed
endif
jump diary_late

label hague_signed
set var.allies = 1
meter king clamp(meter.king - 10, 0, 100)
dialog hague_alliance wait
jump diary_late

label texel
dialog texel wait
if dialog.choice == "fight"
    meter england clamp(meter.england - 40, 0, 100)
    set var.fleet_home = 0
    jump diary_late
endif
set var.fleet_home = 1
meter england clamp(meter.england - 10, 0, 100)
jump diary_late

label english_peace
set var.eng_out = 1
meter england remove
dialog english_peace wait
jump diary_month

label landing
meter purse clamp(meter.purse - 10, 0, 100)
meter advance clamp(meter.advance + 8, 0, 100)
dialog landing wait
jump diary_month
'''
t=t.replace("REST_PATH",rest).replace("FLOOD1",f1).replace("FLOOD2",f2)
open("tools/data/campaigns/waterline1672/scripts/campaign.txt","w").write(t)
