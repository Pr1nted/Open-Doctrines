import os, sys
ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PATHS = os.path.join(ROOT, "tools", "campaign_builders", "paths")
os.chdir(ROOT)
# Writes tools/data/campaigns/britain1919/scripts/campaign.txt.
R = [  # key, meter label, start consent, drift, secedes as (iso, name, colour), garrison unit
    ("ireland", "Ireland", 25, 3, ("IRL", "Irish Republic", "#3a8a4a"), 40000),
    ("egypt", "Egypt", 30, 3, ("EGY", "Kingdom of Egypt", "#3a7a3a"), 40000),
    ("iraq", "Mesopotamia", 40, 2, ("IRQ", "Iraq", "#6a6a3a"), 40000),
    ("india", "India", 50, 2, ("IND", "India", "#d98a3a"), 300000),
]
DOM = [("canada", "CAN", "Canada", "#c63a3a"), ("australia", "AUS", "Australia", "#3a5ac6"),
       ("new_zealand", "NZL", "New Zealand", "#2a2a6a"), ("south_africa", "ZAF", "Union of South Africa", "#d0a040")]
o = []; w = o.append
w('''#OD/MapEngine/6
# Old World Order -- the British Empire, January 1919.
#
# One turn is a month. Every part of the Empire has a measure of consent that
# the peace wears down; when it is gone, that part rises. Soldiers hold a part
# that has stopped consenting -- once London has chosen force there -- and
# soldiers cost money, and the Treasury is the second clock.
#
# Every way out:
#
#   three years, every part held                   the old order
#   three years, India held and the rest settled   a Commonwealth
#     (a Free State, a king in Baghdad, an Egypt with reservations)
#   imperial federation, if the Dominions want it   one Empire, one parliament
#
# and every way to lose: India rises, the Dominions walk away, the Treasury
# runs dry, or three years end with a part of the Empire lost at war.
include "places"

# ── The board, at turn zero ──────────────────────────────────────────────────
# Nobody fights Britain but the parts of it that rise, and the Amir when the
# script says so; the rest of the world is at the Peace Conference.
foreach country in world
    if country.iso != "GBR"
        truce GBR country.iso 999
    endif
next

set var.treasury = 50
set var.debt = 0
set var.dom = 70
set var.dom_res = 0
set var.cw = 0
set var.lost_any = 0
set var.afghan = 0
''')
for k, label, start, drift, sec, unit in R:
    w(f'set var.co_{k} = {start}\nset var.dr_{k} = {drift}\nset var.force_{k} = 0\nset var.res_{k} = 0\nset var.lost_{k} = 0')
w('''
objective empire "Hold the Empire together"
meter treasury "The Treasury" var.treasury 100''')
for k, label, *_ in R:
    w(f'meter {k} "{label}" var.co_{k} 100')
w('''meter dom "The Dominions" var.dom 100

spawn consent
jump diary

# ── Consent: the peace wears every part of the Empire down ──────────────────
label consent
wait 1 turns
if campaign.outcome != ""
    stop
endif
# Trade brings a little back; every part held by force, and the debt, cost it.
set var.cost = var.debt
set var.nf = 0''')
for k, *_ in R:
    w(f'if var.force_{k} == 1 and var.res_{k} == 0 and var.lost_{k} == 0\n    set var.nf = var.nf + 1\nendif')
w('''# Garrisons share barracks, ships and staff: two cost little more than one.
set var.cost = var.cost + round(var.nf * 0.6)
set var.treasury = clamp(var.treasury + 3 - var.cost, 0, 100)
meter treasury var.treasury
if var.treasury <= 0
    jump default
endif
if var.dom_res == 0
    set var.dom = clamp(var.dom - 1, 0, 100)
    meter dom var.dom
    if var.dom <= 0
        jump dominions_leave
    endif
endif''')
for k, label, start, drift, (iso, name, col), unit in R:
    w(f'''# {label}
if var.res_{k} == 0 and var.lost_{k} == 0
    set var.men = 0
    if var.force_{k} == 1
        foreach province in array.{k}
            if province.owner == "GBR"
                set var.men = var.men + province.troops
            endif
        next
    endif
    set var.held = min(round(var.men / {unit}), var.dr_{k})
    set var.co_{k} = clamp(var.co_{k} - var.dr_{k} + var.held, 0, 100)
    meter {k} var.co_{k}
    if var.co_{k} <= 0
        jump rise_{k}
    endif
endif
label after_{k}
if var.lost_{k} == 1 and country.{iso}.province_count == 0
    set var.lost_{k} = 0
    set var.co_{k} = 15
    meter {k} var.co_{k}
    print "{label} is held again"
endif''')
w('''print "month {map.turn}: treasury {var.treasury}; ireland {var.co_ireland} egypt {var.co_egypt} iraq {var.co_iraq} india {var.co_india} dominions {var.dom}; GBR {country.GBR.troops} men"
jump consent
''')
for k, label, start, drift, (iso, name, col), unit in R:
    w(f'''label rise_{k}
array create up_{k}
foreach province in array.{k}
    if province.owner == "GBR"
        array push up_{k} province.id
    endif
next
if array.up_{k}.length == 0
    jump after_{k}
endif''')
    if k == "india":
        w('''secede array.up_india as IND "India" color #d98a3a
objective empire failed
lose "India has risen, and a quarter of a million British soldiers cannot hold three hundred million people who have decided not to be held. The Empire is a word for what is left."
stop
''')
    else:
        w(f'''set var.lost_{k} = 1
secede array.up_{k} as {iso} "{name}" color {col}
truce GBR {iso} 0
print "{label} has risen"
jump after_{k}
''')
w('''label default
objective empire failed
lose "Britain has defaulted. The pound is off gold, the garrisons are coming home unpaid, and the Empire turns out to have been a line of credit."
stop

label dominions_leave''')
for r, iso, name, col in DOM:
    w(f'''array create dom_{r}
foreach province in array.{r}
    if province.owner == "GBR"
        array push dom_{r} province.id
    endif
next
if array.dom_{r}.length > 0
    secede array.dom_{r} as {iso} "{name}" in peace color {col}
endif''')
w('''objective empire failed
lose "The Dominions have gone their own way: Ottawa, Canberra, Wellington and Pretoria answer to themselves now, and none of them will fight Britain's next war. The Empire is an island with a navy."
stop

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
    jump dail
endif
if var.m == 2
    jump egypt
endif
if var.m == 3
    jump amritsar
endif
if var.m == 4
    jump afghan
endif
if var.m == 7 and var.afghan == 1
    peace AFG GBR truce 99
    set var.afghan = 0
endif
if var.m == 8
    jump debt
endif
if var.m == 11
    jump dyarchy
endif
if var.m == 17 and var.res_iraq == 0 and var.lost_iraq == 0
    jump iraq
endif
if var.m == 20 and var.res_ireland == 0
    jump irish_treaty
endif
if var.m == 24 and var.res_egypt == 0 and var.lost_egypt == 0
    jump egypt_free
endif
if var.m == 32
    jump chanak
endif
if var.m == 34 and var.dom_res == 0
    jump conference
endif
if var.m >= 36
    jump the_end
endif
jump diary_month

label dail
dialog dail wait
if dialog.choice == "home_rule"
    set var.dr_ireland = 1
    set var.co_ireland = clamp(var.co_ireland + 15, 0, 100)
    set var.dom = clamp(var.dom + 5, 0, 100)
    jump show
endif
if dialog.choice == "suppress"
    set var.force_ireland = 1
    set var.treasury = clamp(var.treasury - 5, 0, 100)
    reinforce GBR 60000 at array.ireland
    set var.co_ireland = clamp(var.co_ireland - 10, 0, 100)
    jump show
endif
set var.co_ireland = clamp(var.co_ireland - 5, 0, 100)
jump show

label egypt
dialog egypt wait
if dialog.choice == "exile"
    set var.force_egypt = 1
    set var.treasury = clamp(var.treasury - 5, 0, 100)
    reinforce GBR 50000 at array.egypt
    set var.co_egypt = clamp(var.co_egypt - 15, 0, 100)
    jump show
endif
set var.dr_egypt = 1
set var.co_egypt = clamp(var.co_egypt + 15, 0, 100)
set var.co_india = clamp(var.co_india + 5, 0, 100)
jump show

label amritsar
dialog amritsar wait
if dialog.choice == "condemn"
    set var.dr_india = 1
    set var.co_india = clamp(var.co_india + 10, 0, 100)
    jump show
endif
set var.force_india = 1
set var.dr_india = 3
set var.co_india = clamp(var.co_india - 25, 0, 100)
set var.co_egypt = clamp(var.co_egypt - 5, 0, 100)
set var.co_ireland = clamp(var.co_ireland - 5, 0, 100)
jump show

label afghan
set var.afghan = 1
truce GBR AFG 0
truce AFG GBR 0
set country.AFG.at_war_with GBR true
reinforce AFG 80000 at array.afghan_border
dialog afghan wait
if dialog.choice == "fight"
    set var.treasury = clamp(var.treasury - 10, 0, 100)
    reinforce GBR 100000 at array.khyber
    jump show
endif
peace AFG GBR truce 99
set var.afghan = 0
set var.co_india = clamp(var.co_india - 5, 0, 100)
jump show

label debt
dialog debt wait
if dialog.choice == "fund"
    set var.debt = 1
    set var.dom = clamp(var.dom + 5, 0, 100)
    jump show
endif
set var.treasury = clamp(var.treasury + 15, 0, 100)
set var.dom = clamp(var.dom - 15, 0, 100)
jump show

label dyarchy
dialog dyarchy wait
if dialog.choice == "grant"
    set var.dr_india = max(var.dr_india - 1, 1)
    set var.co_india = clamp(var.co_india + 15, 0, 100)
    set var.treasury = clamp(var.treasury + 5, 0, 100)
    jump show
endif
set var.co_india = clamp(var.co_india - 10, 0, 100)
jump show

label iraq
dialog iraq wait
set var.co_iraq = clamp(var.co_iraq - 20, 0, 100)
if dialog.choice == "air"
    set var.force_iraq = 1
    set var.treasury = clamp(var.treasury - 4, 0, 100)
    reinforce GBR 60000 at array.iraq
    jump show
endif
jump king_iraq

label king_iraq
set var.res_iraq = 1
secede array.iraq as IRQ "Kingdom of Iraq" in peace color #6a6a3a
puppet IRQ of GBR
meter iraq remove
set var.treasury = clamp(var.treasury + 5, 0, 100)
dialog king_iraq wait
jump show

label irish_treaty
dialog irish_treaty wait
if dialog.choice != "treaty"
    jump show
endif
set var.res_ireland = 1
meter ireland remove
if var.lost_ireland == 1 and country.IRL.province_count > 0
    peace GBR IRL truce 99
    set var.lost_ireland = 0
else
    set var.lost_ireland = 0
    array create free_state
    foreach province in array.ireland
        if province.owner == "GBR"
            array push free_state province.id
        endif
    next
    if array.free_state.length > 0
        secede array.free_state as IRL "Irish Free State" in peace color #3a8a4a
    endif
endif
puppet IRL of GBR
set var.dom = clamp(var.dom + 5, 0, 100)
jump show

label egypt_free
dialog egypt_free wait
if dialog.choice != "declare"
    jump show
endif
set var.res_egypt = 1
meter egypt remove
secede array.egypt as EGY "Kingdom of Egypt" in peace color #3a7a3a
puppet EGY of GBR
jump show

label chanak
dialog chanak wait
if dialog.choice == "alone"
    set var.treasury = clamp(var.treasury - 5, 0, 100)
    jump show
endif
if var.dom >= 60
    set var.dom = clamp(var.dom + 5, 0, 100)
    jump chanak_held
endif
set var.dom = clamp(var.dom - 20, 0, 100)
dialog chanak_refused wait
jump show

label chanak_held
dialog chanak_held wait
jump show

label conference
dialog conference wait
if dialog.choice == "federation" and var.dom >= 80 and var.co_india > 0
    objective empire done
    win "One Empire, one parliament, one foreign policy for a quarter of the world. Nobody quite believes it will work, which is why everybody voted for it."
    stop
endif
if dialog.choice == "federation"
    set var.dom = clamp(var.dom - 30, 0, 100)
    jump show
endif
if dialog.choice != "commonwealth"
    jump show
endif
set var.dom_res = 1
set var.cw = 1
meter dom remove''')
for r, iso, name, col in DOM:
    w(f'''array create cw_{r}
foreach province in array.{r}
    if province.owner == "GBR"
        array push cw_{r} province.id
    endif
next
if array.cw_{r}.length > 0
    secede array.cw_{r} as {iso} "{name}" in peace color {col}
    puppet {iso} of GBR
endif''')
w('''jump show

label show
meter treasury var.treasury''')
for k, *_ in R:
    w(f'if var.res_{k} == 0\n    meter {k} var.co_{k}\nendif')
w('''if var.dom_res == 0
    meter dom var.dom
endif
jump diary_month

# ── Three years ──────────────────────────────────────────────────────────────
label the_end
set var.lost_any = var.lost_ireland + var.lost_egypt + var.lost_iraq
set var.settled = var.res_ireland + var.res_egypt + var.res_iraq + var.dom_res
if var.lost_any > 0
    objective empire failed
    lose "Three years, and the Empire is still at war with part of itself. It will hold for a while yet; everyone can see how it ends."
    stop
endif
objective empire done
if var.settled == 0
    win "Three years, and every part of it still answers to London: held by soldiers who are paid, just, on time. The old order stands. It has never cost more."
    stop
endif
win "Three years, and the Empire has become something else: a Commonwealth of dominions, free states and kingdoms that could leave and have not. It is less than it was. It may last longer."
stop
''')
open("tools/data/campaigns/britain1919/scripts/campaign.txt", "w").write("\n".join(o))
