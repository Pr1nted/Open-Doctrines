import os, sys
ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PATHS = os.path.join(ROOT, "tools", "campaign_builders", "paths")
os.chdir(ROOT)
S=PATHS
P={k:open(f"{S}/path_yr_{k}.txt").read() for k in ("plain","lower","flood")}
t = r'''#OD/MapEngine/6
# The Yellow River -- China, May 1938.
#
# One turn is a month. The war in China is fought by this script on two axes,
# not by the armies on the map: at this resolution a province battle would
# decide a year of war in a turn. The armies still count -- the men the player
# puts in Zhengzhou's and Wuhan's provinces slow the drive on each.
#
#   Japan's drive on Zhengzhou   the plain; at 100, the junction falls
#   Japan's drive on Wuhan       the river; at 100, Wuhan falls
#   Japan's will to fight        at 0, Tokyo asks for a truce
#   the people's endurance       at 0, the government has lost the country
#
# Breaching the dike sinks a band of the plain to water (terrain sea): the
# drive on Zhengzhou stops, and the people pay for it.
#
# Every way out:
#
#   break Japan's will                       a truce on the lines
#   accept the mediator's terms              peace, and a puppet in Nanjing
#   thirty months, and Chongqing still free  China endures
#
# and every way to lose: the people's endurance runs out, or the gorges are
# forced and Chongqing falls.
include "places"

# ── The board, at turn zero ──────────────────────────────────────────────────
# The base map's middle-China province runs from Wuhan to Nanjing and Kaifeng.
# Give the occupied east of it to the occupied provinces.
morph var.plain svg "PLAIN_PATH"
morph var.lower svg "LOWER_PATH"

# The war in China is the script's. Nobody else fights anybody.
foreach country in world
    if country.iso != "CHN"
        truce CHN country.iso 999
    endif
    if country.iso != "JPN"
        truce JPN country.iso 999
    endif
next

set var.flood = 0
set var.flood_turn = 0
set var.zfallen = 0
set var.wfallen = 0
set var.evacuated = 0
set var.held = 0
set var.soviet = 0
set var.burned = 0

objective endure "Make the war longer than Tokyo will fight it"
objective chongqing "Keep a free China"
meter plaindrive "Japan's drive on Zhengzhou" 45 100
meter riverdrive "Japan's drive on Wuhan" 15 100
meter will "Japan's will to fight" 100 100
meter people "The people's endurance" 70 100

spawn front
jump diary

# ── The front, month by month ────────────────────────────────────────────────
label front
wait 1 turns
if campaign.outcome != ""
    stop
endif
set var.cz = province.{var.zhengzhou}.troops
set var.cw = province.{var.wuhan}.troops
# The plain.
set var.pp = 0
if var.zfallen == 0
    set var.pp = round(14 * (1.6 - min(var.cz / 400000, 1)))
    if var.flood == 1
        set var.pp = -4
    endif
    if var.held == 1
        set var.pp = var.pp - 3
    endif
    meter plaindrive clamp(meter.plaindrive + var.pp, 0, 100)
endif
# The river: faster once the plain is closed, or the junction taken.
set var.rp = 0
if var.wfallen == 0
    set var.rp = round(8 * (1.5 - min(var.cw / 400000, 1)))
    if var.flood == 1 or var.zfallen == 1
        set var.rp = var.rp + 5
    endif
    if var.held == 1
        set var.rp = var.rp - 4
    endif
    meter riverdrive clamp(meter.riverdrive + max(var.rp, 0), 0, 100)
endif
# The gorges, once Wuhan is gone.
if var.wfallen == 1
    set var.gp = 6
    if var.evacuated == 1
        set var.gp = 3
    endif
    meter gorges clamp(meter.gorges + var.gp, 0, 100)
endif
# Tokyo: every month of this costs it, and a stalled drive costs it more.
set var.w = 3
if var.zfallen == 0 and var.pp <= 0
    set var.w = var.w + 2
endif
if var.soviet == 1
    set var.w = var.w + 1
endif
if map.turn >= 12
    set var.w = var.w + 1
endif
meter will clamp(meter.will - var.w, 0, 100)
# The people.
set var.pl = 1
if var.flood == 1 and map.turn - var.flood_turn <= 6
    set var.pl = 3
endif
meter people clamp(meter.people - var.pl, 0, 100)
print "month {map.turn}: plain {meter.plaindrive} ({var.pp}); river {meter.riverdrive} ({var.rp}); will {meter.will}; people {meter.people}; Zhengzhou men {var.cz}; Wuhan men {var.cw}"
if meter.people <= 0
    objective chongqing failed
    lose "The people have nothing left to give. The provinces are making their own peace with the Japanese, one at a time, and the government in Chongqing governs Chongqing."
    stop
endif
if meter.will <= 0
    peace JPN CHN truce 60
    objective endure done
    objective chongqing done
    win "Tokyo has asked for a truce on the lines. It holds every port and every railway and none of the country, and it has a bigger war coming that it cannot fight with a million men stuck in China. China is broken, occupied, starving and unbeaten."
    stop
endif
if map.turn >= 30
    peace JPN CHN truce 60
    objective chongqing done
    win "Thirty months, and Chongqing is free. The war is a stalemate the size of a continent; the Japanese will be fighting it for as long as they are fighting anyone. China endures."
    stop
endif
if var.zfallen == 0 and meter.plaindrive >= 100
    jump zhengzhou_falls
endif
if var.wfallen == 0 and meter.riverdrive >= 100
    jump wuhan_falls
endif
if var.wfallen == 1 and meter.gorges >= 100
    cede var.chongqing to JPN
    objective chongqing failed
    lose "The Japanese came through the gorges in the spring. The government is in Chengdu, and then it is nowhere; China is a map of Japanese provinces with a war going on in the hills between them."
    stop
endif
jump front

label zhengzhou_falls
set var.zfallen = 1
cede var.zhengzhou to JPN
meter plaindrive remove
meter people clamp(meter.people - 10, 0, 100)
meter riverdrive clamp(meter.riverdrive + 10, 0, 100)
dialog zhengzhou_fallen wait
jump front

label wuhan_falls
set var.wfallen = 1
cede var.wuhan to JPN
meter riverdrive remove
meter gorges "Japan's drive through the gorges" 0 100
set var.pd = 15
if var.evacuated == 1
    set var.pd = 5
endif
meter people clamp(meter.people - var.pd, 0, 100)
meter will clamp(meter.will - 10, 0, 100)
dialog wuhan_fallen wait
jump front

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
    jump dike
endif
if var.m == 2
    jump attache
endif
if var.m == 3 and var.wfallen == 0
    jump wuhan
endif
if var.m == 4
    jump mediator
endif
if var.m >= 6 and var.burned == 0 and (var.wfallen == 1 or meter.riverdrive >= 70)
    jump changsha
endif
if var.m == 8
    jump defection
endif
jump diary_month

label dike
dialog dike wait
if dialog.choice == "breach"
    jump breach
endif
if dialog.choice == "stand"
    reinforce CHN 150000 at var.zhengzhou
    meter people clamp(meter.people - 5, 0, 100)
    jump diary_month
endif
jump withdraw

label breach
set var.flood = 1
set var.flood_turn = map.turn
terrain sea svg "FLOOD_PATH"
meter people clamp(meter.people - 25, 0, 100)
meter will clamp(meter.will - 5, 0, 100)
dialog breached wait
jump diary_month

label withdraw
set var.zfallen = 1
cede var.zhengzhou to JPN
meter plaindrive remove
meter people clamp(meter.people - 8, 0, 100)
reinforce CHN 150000 at var.wuhan
jump diary_month

label attache
dialog attache wait
if dialog.choice == "accept"
    set var.soviet = 1
    aid SOV CHN 3
endif
jump diary_month

label wuhan
dialog wuhan wait
if dialog.choice == "hold"
    set var.held = 1
    reinforce CHN 200000 at var.wuhan
    meter people clamp(meter.people - 5, 0, 100)
    jump diary_month
endif
set var.evacuated = 1
jump diary_month

label mediator
dialog mediator wait
if dialog.choice == "accept"
    peace JPN CHN truce 60
    objective endure done
    win "Peace, this year. Manchukuo is recognised, there are Japanese garrisons from Peking to the Yellow River, and a government in Nanjing that Tokyo finds reasonable. China is smaller, quieter and not its own; the war will come back, on Tokyo's timetable."
    stop
endif
jump diary_month

label changsha
set var.burned = 2
dialog changsha wait
if dialog.choice == "burn"
    jump burned
endif
jump diary_month

label burned
set var.burned = 1
meter people clamp(meter.people - 10, 0, 100)
meter will clamp(meter.will - 4, 0, 100)
dialog burned wait
jump diary_month

label defection
dialog defection wait
if meter.people < 40
    jump defection_big
endif
meter people clamp(meter.people - 3, 0, 100)
jump diary_month

label defection_big
secede var.lower as RNG "Reorganized National Government" in peace color #8a8f5a
puppet RNG of JPN
meter people clamp(meter.people - 10, 0, 100)
jump diary_month
'''
t=t.replace("PLAIN_PATH",P["plain"]).replace("LOWER_PATH",P["lower"]).replace("FLOOD_PATH",P["flood"])
open("tools/data/campaigns/yellowriver1938/scripts/campaign.txt","w").write(t)
