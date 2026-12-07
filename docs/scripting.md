# OpenDoctrines Map Scripting Engine

## Version: 6 (OD/MapEngine/6)

Version 1, 2 and 3 files still run: everything a later version ADDS is backward
compatible.
The header is not decoration, though — a file that declares version 1 gets
version 1's language, and version 2 statements (`for`, `repeat`, `break`,
`continue`, `print`, `elseif`, `unless`, `label`, `jump`, `spawn`, `stop`,
`try`, `wait`) are refused in it, with a message saying to change the header. The map
editor shows the same warning while you type, so a pinned version never
surprises you at load.

Version 5 adds `foreach neighbour` and `foreach province in array.NAME` — see
**Spreading across the map** — and `random.N`.

Version 6 adds what a campaign needs — see **Campaigns**: `dialog NAME wait`
and the answer it gets back, `objective`, `meter`, `win`, `lose`, `message`,
`peace` with terms, `truce`, `cede` and `pay`. Computed references such as
`province.{var.target}.owner` work in every version. And from 1.4 a script's
variables and waiting flows are **saved with the game**: see **Saving**.

## Overview

OpenDoctrines supports custom scripts inside `.odmap` files. Scripts are plain
text files placed in the `scripts/` directory of the map archive. Entry
scripts start running after all map data is loaded; a script that reaches a
`waitUntil` suspends there and is resumed automatically as turns are played.

Scripts allow map makers to:
- Set country properties (treasury, war/alliance states)
- Set province properties (population, owner, industry, fortification)
- Check map metadata (date, name, turn number) and change the date
- Loop over provinces owned by a country, or over arrays/lists
- Apply conditional logic with if/else
- Store state in global variables, arrays and linked lists
- Wait for a condition (`waitUntil`) — e.g. a turn number — before continuing
- Split code across files with `include`

The map editor has a built-in script IDE in the **Scripts** tab: create or
import scripts, double-click to open them in a syntax-highlighted editor with
completion hints (Tab accepts the highlighted hint, Ctrl/Cmd+S saves).

## File Format — Entrypoints vs Libraries

A file whose **first non-blank line** is the engine version header is an
**entrypoint** — it runs automatically when the map loads:

```
#OD/MapEngine/1
```

A file **without** the header is a **library**: it never runs on its own and
can only be pulled into an entrypoint (or another library) with `include`.

Lines starting with `#` are comments. The language is line-based (one command
per line). Indentation is cosmetic but recommended for readability.

## include

`include "name"` splices another script from the same `scripts/` directory in
place, at the point of the include (the `.txt` extension is optional):

```
#OD/MapEngine/1
include "setup_alliances"
include "cold_war_events"
```

Circular includes are rejected, and includes may nest up to 16 levels deep.
Included libraries must not carry the `#OD/MapEngine/` header.

## Variables & References

> **Party properties answer emptily on a world without the party rules**, which
> is every world by default: `ruling_party` is `""`, the numbers are 0 and
> `party_count` is 0. That is a real answer a comparison handles, not an error
> — a script must not read `""` as "no government" when it means "this world
> has no party politics". And check `ruling_party_historical` before printing a
> name as fact: on the alt-history maps every party is generated, and a script
> announcing "the SPD has won" about a generated party makes exactly the claim
> data/parties.json refuses to make.

### Country References
```
country.ISO.treasury           → (float) country's gold reserve
country.ISO.name               → (string) country display name
country.ISO.iso                 → (string) the ISO code itself
country.ISO.province_count      → (int) number of provinces owned
country.ISO.at_war_with.OTHER   → (bool) is at war with OTHER — WRITABLE
country.ISO.allied_with.OTHER   → (bool) has alliance with OTHER — WRITABLE
country.ISO.non_aggression.OTHER→ (bool) has a non-aggression pact — WRITABLE
country.ISO.guaranteed.OTHER    → (bool) a guarantee stands between them —
                                  WRITABLE
country.ISO.claims_province.ID  → (bool) claims province number ID — WRITABLE
country.ISO.researched.NODE     → (bool) has researched that node — WRITABLE
                                  (true only: research is not taken back)
country.ISO.troops              → (int) every soldier it has, everywhere
country.ISO.troops.TYPE         → (int) only that kind — line, militia,
                                  assault, mech (the ids in TROOP_TYPES,
                                  never translated)
country.ISO.income              → (float) gross income last turn
country.ISO.ruling_party        → (string) name of the party in power, or ""
country.ISO.ruling_party_short  → (string) its abbreviation, or ""
country.ISO.ruling_party_econ   → (float) where it stands, -100..100
country.ISO.ruling_party_social → (float) same, authoritarian..libertarian
country.ISO.ruling_party_support→ (float) its share of the country, 0..100
country.ISO.ruling_party_historical
                                → (bool) whether that name is a matter of
                                  record for this scenario's date, or was
                                  generated from the party's stance
country.ISO.party_count         → (int) how many parties sit in it
country.ISO.expenses            → (float) what it spent last turn
country.ISO.national_value      → (float) what the whole country is worth
country.ISO.population          → (int) everyone living in it
country.ISO.research_groups     → (int) research programmes it may run —
                                  WRITABLE, see below
country.ISO.district_count      → (int) how many districts it is cut into
country.ISO.district.N.name     → (string) that district's name
country.ISO.district.N.share    → (int) its share of the pacification budget
country.ISO.district.N.provinces→ (int) how much ground it holds
country.ISO.district.N.law.ID   → (bool) that regional law is passed there —
                                  WRITABLE, as is .share
country.ISO.goods.GOOD          → (float) held: consumer, machinery, fuel,
                                  munitions — WRITABLE in a goods world
country.ISO.raw.RAW             → (float) held: oil, metal, rubber, gemstones —
                                  WRITABLE in a goods world
country.ISO.living_standards    → (float) 0..1, consumer goods eaten vs wanted
country.ISO.directable_factories→ (int) how many factories it may direct
country.ISO.directed_factories  → (int) how many it directs now
country.ISO.sector_tax.SECTOR   → (float) the rate IN FORCE, in percent;
                                  negative is a subsidy — WRITABLE
country.ISO.sector_tax_target.SECTOR
                                → (float) the rate it is walking toward —
                                  WRITABLE
country.ISO.sector_tax_room     → (float) the highest tax it may set
country.ISO.sector_subsidy_room → (float) the deepest subsidy it may set
country.ISO.nationalised.SECTOR → (bool) — WRITABLE, within the cap
country.ISO.nationalisation_cap → (int) how many sectors it may hold
country.ISO.policy.ID           → (bool) that doctrine is in force — WRITABLE
country.ISO.monument_slots      → (int) monuments it is running
country.ISO.monument_upkeep     → (float) what they cost a turn
country.ISO.budget.BRANCH       → (float) the share of that branch's bill it
                                  pays, 0.5..1.5; 1 when untouched —
                                  WRITABLE
country.ISO.bill.BRANCH         → (float) what the branch strictly needs a
                                  turn, the Army screen's "Required"
country.ISO.aircraft            → (int) every aircraft it has, at every
                                  airfield (not what is on order)
```

BRANCH is one of army, navy, air.

**The budget is the Army screen's slider.** `set country.USA.budget.air 1.2`
pays 120% of the air force's bill; a value between the slider's 5% steps snaps
to the nearest, and anything outside 0.5..1.5 is an error rather than a clamp,
because a scenario asking for 300% has a typo. What a budget does is in
`docs/air-force.md`: at exactly 1 nothing happens.

SECTOR is one of oil, gold, metal, rubber, gemstones (any case).

The relations may be written with a space instead of the last dot —
`set country.USA.at_war_with RUS true`, `if country.USA.allied_with CAN` — and
the other country may be a loop variable. They read both countries' rows, as
the game does, so a treaty recorded for one side only still counts.

**Wars and treaties go through the game's rules.** `at_war_with true` DECLARES
the war, so anyone guaranteeing the defender joins it and a broken pact costs
credibility; `at_war_with false` makes a white peace and sends both armies home.
Alliances, pacts and guarantees are made and broken the way an agreed treaty
is: breaking an alliance absorbs each side's troops standing on the other's
soil. A treaty cannot be made between countries at war. Setting
`province.ID.owner` transfers the province the way a ceasefire does: districts
reconciled, and the old owner's troops leave it. Research granted with
`set country.ISO.researched.NODE true` brings its prerequisites with it, and is
refused if a rival choice in the same group is already researched.

`income` and `expenses` read the same per-turn snapshot the economy screen and
the country profile draw, so a script and the screen can never disagree. Both
are 0 before the first turn has been processed.

Asking a country about its districts CREATES them if it has none — the single
default district, or whatever the map's author drew in the editor. That is the
same thing opening the Districts tab does.

### Forcing research groups open or shut
```
set country.USA.research_groups 3   # three programmes, whatever its economy says
set country.USA.research_groups 1   # held to one, however rich it gets
set country.USA.research_groups 0   # back to normal: the economy decides
```
The override outranks the economic gate in both directions and is saved with
the game, so a lock set by a turn-zero script is still there after a reload.

### Province References
```
province.ID.population    → (int) province population
province.ID.owner         → (string) ISO code of owning country
province.ID.name          → (string) province name
province.ID.industry      → (int) industry level (0-10)
province.ID.fortification → (int) fortification level (0-5)
province.ID.troops        → (int) soldiers standing here — WRITABLE
province.ID.troops.TYPE   → (int) only that kind — WRITABLE
province.ID.district      → (string) the district governing it, "" if undivided
province.ID.rebellion_chance → (float) the resolver's own risk figure
province.ID.monument      → (string) its monument's key, "" for none —
                            WRITABLE (see below)
province.ID.monument_level→ (int) — WRITABLE
province.ID.monument_active→ (bool) — WRITABLE
province.ID.output        → (string) the good its factories are directed to
                            make, "" when the economy decides — WRITABLE in a
                            goods world
province.ID.contested     → (bool) a battle is being fought over it
province.ID.air_structure → (string) "airfield", "aa", or "" for none —
                            WRITABLE (see below)
province.ID.air_level     → (int) 1..3, 0 when there is none — WRITABLE
province.ID.air_damage    → (float) 0..1; at 0.5 or more it is out of
                            service — WRITABLE
province.ID.aircraft      → (int) aircraft parked here, of every design
```

**Air structures are placed, not built.** Like `fortification`, setting
`air_structure` is how a scenario says what stood there on its start date: it
costs nothing and needs no research. A province holds one structure, so placing
an AA site where an airfield stands replaces it; a new one starts at level 1
and undamaged, so set `air_level` after it. `set province.ID.air_structure
none` removes it, and aircraft parked at a field that is no longer one are lost
at the turn, as they would be if it were bombed out. Aircraft themselves come
from a map's `air.json` (`tools/generate_air.py`), not from a script.

```
set province.1402.air_structure airfield
set province.1402.air_level 3
set country.FRA.budget.air 1.1
```

Under fog of war a province is not simply visible or not — it is visible *to
somebody*. Those three take a country code as a fourth part, because "is this
province visible" is not a question a fogged map can answer:

```
fog.enabled                     → (bool) does this world have fog at all
province.ID.visible_to.ISO      → (bool) can that country see it THIS turn
province.ID.seen_turn.ISO       → (int) the turn it last saw it, -1 if never
province.ID.known_owner.ISO     → (string) who it BELIEVES owns it, which is
                                  the truth only while it can see it
```

On a map created without fog every one of these answers as though the whole
world were visible, so a script can use them without checking `fog.enabled`
first.

### Granting sight

```
fog reveal ISO PROVINCE        # standing sight of one province
fog sight  ISO X Y RADIUS      # standing sight of an area, in map pixels
fog clear  ISO                 # drop every grant that country holds
```

A grant is a **watchpost, not a reveal**. The fog is rebuilt from scratch every
turn, so a one-off uncovering would vanish immediately; these are held and
folded in on every recompute, and they are saved with the world. That is what
lets a scenario say *this country has watched the straits since 1936* and have
it still be true after a reload.

Granted sight joins the country's own, so it reaches an ally one hop exactly as
a coast watch does. `fog clear` drops every grant on that country including
ones a mod made, because the engine keeps one list per country rather than one
per author.

```
if fog.enabled
    fog sight GBR 2980 1180 260      # the Channel, watched
    fog reveal GBR 1447              # and one province outright
endif
```

Setting a garrison:
```
set province.42.troops.militia 12000   # exactly that many militia
set province.42.troops 0               # empty it, whatever was standing there
set province.42.troops 50000           # top it up; the difference is line infantry
```
A cut with no type named comes off the largest formations first, so a partial
reduction lands on the mass rather than wiping out a small specialist one.

### Reshaping the map (morph / terrain)

*Engine version 4* (1.3.3b): a script using these declares `#OD/MapEngine/4`.

A province's shape is not fixed for the life of the game. `morph` hands a
province a shape and the pixels it covers become part of that province;
`terrain` raises sea to land or sinks land to sea. Both run while the game is
playing, are recorded in the save and sent to every multiplayer client, and the
change shows up in the timelapse.

```
morph PROVINCE svg "PATH" [within]     # the path's pixels join the province
terrain land svg "PATH"                # raise those pixels to land
terrain sea  svg "PATH"                # sink those pixels to sea
```

`PATH` is an SVG path (`M L H V C Q Z`, absolute or relative) whose coordinates
are **degrees** — x is longitude (−180..180), y is latitude (90..−90) — so a
shape reads the same whatever resolution the map was generated at. Curves are
flattened to line segments; a single filled shape must not straddle ±180 (author
it as two paths, one per side).

```
# Give France everything inside this box, moving the border east.
morph 348 svg "M 2 52 L 14 52 L 14 45 L 2 45 Z"

# The same box, but kept INSIDE France — pixels another country owns are left
# alone, so only France's own provinces trade ground.
morph 348 svg "M 2 52 L 14 52 L 14 45 L 2 45 Z" within

# Drown the Adriatic, then raise an island and hand it to an Italian province.
terrain sea  svg "M 12 45 L 20 45 L 20 38 L 12 38 Z"
terrain land svg "M 15 43 C 16 43 16 42 15 42 C 14 42 14 43 15 43 Z"
morph 611 svg "M 15 43 C 16 43 16 42 15 42 C 14 42 14 43 15 43 Z"
```

Rules worth knowing:
- **The border moves.** Claiming another country's ground makes it yours
  (`morph` without `within`). `within` confines the reshape to the province's
  own country.
- **No holes.** A province only shrinks when another province claims its pixels,
  so there is never ownerless land. To cede ground, `morph` it to the neighbour.
- **Sea is not claimed.** `morph` skips ocean pixels; raise land with
  `terrain land` first, then `morph` a province onto it.
- **Sinking clears the province.** `terrain sea` sets those pixels to open water
  and removes them from whatever province held them.

### Spreading across the map

`foreach neighbour`, an array and `random.N` are between them enough for a
script to make something spread on its own, rather than replay a shape someone
computed in advance. The pattern is three steps, and the middle one is the one
that matters:

```
#OD/MapEngine/5
label spread

# 1. SCAN. Collect the frontier without changing anything.
array create next
foreach province in country.PLG
    foreach neighbour in province
        if province.owner != "PLG" and province.owner != "" and random.100 < 25
            array push next province.id
        endif
    next
next

# 2. APPLY. The scan is closed, so nothing infected now can infect again
#    until the next turn.
foreach province in array.next
    set province.owner to "PLG"
next

wait 1 turns
jump spread
```

**Scan, then apply — not both at once.** Setting the owner inside the scan
would let a province infected early in the sweep infect its own neighbour
later in the *same* sweep, and the front would cross the map in a single turn
instead of advancing one ring. Collecting into an array and walking it
afterwards is what makes the spread a spread. (The loops take their ids up
front, so the scan is safe either way — the array is about the *rings*, not
about iterator safety.)

The array may hold the same province twice, when two infected neighbours both
reach it. Setting an owner that is already set does nothing, so this is
harmless.

`province.owner` is `""` for a province nobody holds, which is how the test
above keeps the spread off unclaimed and blocked ground.

Anything a script can read is a brake: `province.fortification`,
`province.troops`, `province.industry`, whether the province is a port. A
spread that `random.100 < 25` normally and `random.100 < 5` into a fortified
province is a mechanic with a counter, and the counter is something the player
was already able to build.

### random.N

```
random.6        → 0, 1, 2, 3, 4, 5
random.1.6      → 1, 2, 3, 4, 5, 6
```

It draws from the simulation's own generator — the one saved with the world,
not with the seed — so a map plays out the same way twice and a reloaded save
continues the stream rather than rewinding it. It is a reference, not a
function, so it is not gated on the engine version: on a build older than 5 it
reads as an empty value instead of refusing the script.

Each mention draws once. `if random.100 < 50 and random.100 < 50` rolls twice,
which is a quarter, not a half.

### Map References
```
map.date  → (string) current date, e.g. "January 2000" — WRITABLE via set
map.name  → (string) map name (from metadata.json)
map.turn  → (int) current turn number (0 when entry scripts first run)
map.goods_economy → (bool) goods are produced and eaten in this world
map.country_count → (int) countries on the map
map.llm_diplomacy → (bool) a language model is answering diplomacy
map.mail_enabled  → (bool) the mail system is available
```

The map's starting date is set in the editor's **Metadata** tab
("Start date", `Month Year` format) and advances one month per turn.

### Global Variables
```
var.NAME  → your own global value; create/update with:  set var.NAME <value>
```
Variables are shared between all scripts and persist across `waitUntil`
suspensions (but not across save games — see Limitations).

### Arrays
```
array create NAME            create/reset an empty array
array push NAME <value>      append a value
array set NAME <i> <value>   overwrite index i (0-based)
array remove NAME <i>        delete index i

array.NAME.length            → (int) element count
array.NAME.<i>               → value at index i (e.g. array.targets.0)
```

### Linked Lists
```
list create NAME             create/reset an empty list
list pushfront NAME <value>  insert at the front
list pushback NAME <value>   append at the back
list popfront NAME           remove the front element
list popback NAME            remove the back element

list.NAME.length             → (int) element count
list.NAME.front              → first value
list.NAME.back               → last value
```

## Commands

### set
Sets a property to a value.
```
set country.USA.treasury 5000
set province.42.population 1000000
set province.42.owner CAN
set country.RUS.at_war_with UKR true
set country.USA.allied_with GBR true
```

### if / else / endif
Conditional execution. Supports comparison operators:
`==`, `!=`, `>`, `<`, `>=`, `<=`

```
if country.USA.treasury > 1000
    set country.USA.treasury 500
else
    set country.USA.treasury 5000
endif
```

```
if country.USA.at_war_with RUS
    set country.USA.treasury 100
endif
```

```
if map.date == "Modern Day"
    set country.USA.treasury 10000
endif
```

### foreach / next
Iterates over all provinces owned by a country. Inside the loop body,
the variable `province` refers to the current province ID.

```
foreach province in country.USA
    if province.population > 1000000
        set province.population 500000
    endif
next
```

Inside the loop, `province` (and `province.id`) is the current province's
id, and `province.<anything>` is that province's property — every one in
**Province References**, readable and settable, exactly as if you had written
`province.<id>.<anything>`. Inside `foreach country in world`, `country.<anything>`
works the same way. An explicit id or country code still means what it says.

`foreach` also iterates arrays and lists; the loop variable is `item`:

```
foreach item in array.targets
    set country.USA.at_war_with item true
next
```

- `item` → the current value
- `item.index` → its 0-based position

**`foreach neighbour in province.<id>`** (version 5) walks the provinces that
touch one province, binding the same `province.*` fields — so a body written
for `foreach province` works unchanged, because the things being looped over
are still provinces. The id can be a literal, an expression, or plain
`province` inside an enclosing province loop:

```
foreach province in country.FRA
    foreach neighbour in province
        print "{province.owner} borders France at {province.id}"
    next
next
```

A province with no land neighbours — an island — runs the body zero times
rather than raising an error.

**`foreach province in array.NAME`** (version 5) walks province ids a script
collected itself, bound as `province.*` rather than as a bare `item`. An id
that no longer names a province is skipped.

Both loops, and `foreach province in country.ISO`, take the ids **first** and
then run the body, in ascending id order. So the body may change who owns a
province without disturbing the loop, and a map plays the same twice.
`foreach province in country.ISO` also re-checks each province as it reaches
it, and skips any the body has already given away.

### while / endwhile
Loops while a condition is true. Safety limit: 10,000 iterations.

```
while country.USA.treasury > 1000
    set country.USA.treasury 0
endwhile
```

### waitUntil
Suspends the script until a condition becomes true. The condition is
re-checked once per processed turn, and when it holds the script resumes on
the next line. `waitUntil(cond)` and `waitUntil cond` are both accepted.

```
#OD/MapEngine/1
set country.RUS.treasury 8000

waitUntil map.turn >= 12
# One year has passed — the cold war turns hot
set country.RUS.at_war_with USA true

waitUntil map.date == "January 2005 AD"
set country.RUS.at_war_with USA false
```

Rules:
- `waitUntil` is only allowed at **top level** — not inside `if`, `foreach`
  or `while` blocks.
- A script can contain several `waitUntil`s; they gate stages in order.
- Global `var.*`, arrays and lists survive across suspensions.

### wait N turns
The commonest wait there is, said plainly. `wait 5 turns` (or `wait 1 turn`)
parks the script for that many turns; the count may be any expression.

```
label patrol
print "checking in on turn {map.turn}"
wait 5 turns
jump patrol
```

The target turn is worked out when the script parks, not when the line is
written, which is what makes the loop above wait five turns EVERY time round
rather than racing past a date that has already gone by. Same rule as
`waitUntil` about top level: it parks the script, so it cannot sit inside a
block.

## Expressions

Anywhere a condition is taken — `if`, `while`, `waitUntil` — and on the right
of `set ... =`, the text is a full expression.

| | |
|---|---|
| arithmetic | `+` `-` `*` `/` `%` |
| comparison | `==` `!=` `<` `<=` `>` `>=` |
| boolean | `and` `or` `not` (or `&&` `||` `!`) |
| grouping | `( ... )` |
| functions | `min` `max` `abs` `round` `floor` `ceil` `clamp` `len` |

Precedence runs the way it reads: `*` `/` `%` bind tighter than `+` `-`, which
bind tighter than comparison, which binds tighter than `and`, then `or`. So
`a + 1 > b and c` groups as `((a + 1) > b) and c`, and parentheses override it.

```
if country.USA.treasury > 1000 and not country.USA.at_war_with RUS
if (province.42.population + province.43.population) / 2 > 500000
while var.round < 10 or var.pressure > 3
```

`and` and `or` short-circuit: if the left side settles the answer, the right
side is never evaluated.

Division always produces a decimal — `3 / 2` is `1.50`, not `1` — because
integer division quietly discarding the remainder is the kind of thing a map
only reveals much later. Use `%` for the remainder. `+` joins strings when
either side is one.

`min` and `max` take any number of arguments; `clamp(v, lo, hi)` takes three.

```
set var.share = clamp(province.42.population / 1000, 0, 100)
set var.worst = min(country.USA.treasury, country.RUS.treasury, 0)
```

An expression that cannot be parsed, or that names something unknown, is an
error on that line and the script stops; it is never silently zero.

## set with expressions

`set` takes a plain value as it always did:

```
set country.USA.treasury 10000
set map.date Modern Day
```

Add `=` and the right-hand side becomes an expression instead:

```
set country.USA.treasury = country.USA.treasury * 2
set var.total = province.42.population + province.43.population
set var.label = "Year " + map.turn
```

The `=` is what distinguishes the two, and it is required for exactly that
reason: `set map.date Modern Day` is a legal plain value, so a bare value
cannot be read as arithmetic without turning every hyphenated name into a
subtraction. Scripts written before expressions existed have no `=` and behave
exactly as they did.

`+=`, `-=`, `*=` and `/=` fold against the current value:

```
set country.USA.treasury += 500
set var.round += 1
```

### Shorthand

`set` is optional when the line starts with a reference, and counting up or
down has the C spelling:

```
var.round++              # same as: set var.round += 1
var.round--
++var.round              # identical -- there is no expression to take a
                         # value from, so prefix and postfix mean the same
country.USA.treasury += 500
province.42.population /= 2
var.gold = 5 + 5
```

A line beginning with a keyword is never touched by this, so nothing that
worked before changes meaning.

## More ways to say it

```
unless country.USA.at_war_with RUS      # if not (…)
    set var.peace true
endif

if map.turn < 5
    set var.phase "early"
elseif map.turn < 20
    set var.phase "middle"
else
    set var.phase "late"
endif

for var.i = 1 to 10                     # counting loop
    set var.total += var.i
next

repeat 3                                # the same, without the variable
    set var.ticks += 1
next

foreach province in country.USA
    if province.population < 1000
        continue                        # skip to the next one
    endif
    if province.population > 900000
        break                           # leave the loop
    endif
next

print "turn " + map.turn                # goes to the log

set var.gold to 500 + 100               # `to` reads better than `=`
print "turn {map.turn}: {country.USA.treasury} in the bank"

foreach district in country.USA         # every district it is cut into
    if district.share > 50
        print "{district.name} takes {district.share}% of the budget"
    endif
next
```

`break` and `continue` act on the innermost loop that encloses them, whether
that is `foreach`, `while`, `for` or `repeat`.

`set X to <expr>` is the same statement as `set X = <expr>`. It only applies
when what follows really is an expression, so a literal that happens to start
with the word — `set map.date to be announced` — is still the string it always
was.

Inside `print`, anything in `{braces}` is replaced by what it resolves to.
A brace holding something the engine does not know is left exactly as written,
so a script printing JSON prints JSON.

`foreach district in country.ISO` binds `district.name`, `district.share`,
`district.provinces` and `district.index` for the body.

## Naming a country without knowing its code

`country.ISO` needs a code, and a generated world hands out codes the mapmaker
never sees. These do not:

```
foreach country in world
    if country.province_count > 20 and country.is_ai
        print country.name + " is big"
    endif
next

country.of_province.42.treasury     # whoever owns province 42
country.largest.name                # most provinces held
country.player.treasury             # the human's country
map.country_count
```

Inside `foreach country in world` the fields are `country.iso`, `country.name`,
`country.treasury`, `country.province_count` and `country.is_ai`. The order is
by country id and does not change between runs, so a map plays the same twice.

## Rules a map can change

```
set rules.rebellions false      # no revolts in this scenario
```

Readable too — `if rules.rebellions`. More switches will live under the same
`rules.` name.

## Mods

`mod.<id>` asks whether a mod is installed and running. A mod that is not
there answers `false` rather than failing, so a script can offer something
extra without requiring it:

```
if mod.com.example.extra
    print "extra content is on"
endif

print mod.com.example.extra.version
```

| field | |
|---|---|
| `mod.<id>` | true when installed **and** enabled |
| `mod.<id>.loaded`, `.enabled` | the same, spelled out |
| `mod.<id>.version` | the manifest version |
| `mod.<id>.name` | the display name |

Mod ids contain dots, so where the id ends and a field begins is decided by
matching against the mods actually installed, longest first — `mod.com.a.b`
and `mod.com.a.b.version` both work even when a mod called `com.a` also
exists.

Calling a mod's own commands from a script is **not** possible yet: nothing in
the mod ABI lets a mod add script commands. See docs/gearbox-abi.md.

## Characters and dialogue

A map can carry its own cast and play it from a script. Everything lives
inside the `.odmap`:

```
comms/cast.json          the characters
comms/envoy.png          greyscale art, recoloured to the player's accent
dialog/en/intro.oddlg    the dialogue, in the markup the tutorial uses
```

```
dialog intro             # plays dialog/<language>/intro.oddlg, or en/
```

`comms/cast.json` has the same shape as the game's own — see
`data/comms/cast.json`, which documents every field. `image` names a PNG
beside it **inside the archive**; the art is loaded from those bytes, so a
map's portraits are never written to the player's disk. Eyes, brows and mouth
are drawn live over the art, which is why the art is drawn without them and
their positions are given as fractions of the image.

A map's characters are layered over the game's while that map is loaded, and
dropped when it unloads. A map may add characters, or replace one of the
game's own for its own story, but only inside itself.

The map's `metadata.json` must say `"has_scripts": true` — the loader trusts
that field, and a map without it has its scripts ignored.

## Labels, jumps and stopping

```
label retry
    ...
jump retry            # resume there, leaving any open block
stop                  # end the script, without it being an error
```

`jump` unwinds whatever is open — an `if` inside a `foreach` inside a `try` —
and continues at the label. Backwards jumps are loops, and are capped so a
script that jumps to itself forever cannot hang the game.

## try / catch

```
try
    set var.x = 100 / var.divisor
catch
    print "that did not work: " + error
endtry
```

An error inside the `try` — a bad reference, a division by zero, a malformed
expression — stops being a reported error and becomes the `error` variable
inside `catch`, which holds the message. Without a `catch` the error is
swallowed and the script carries on after `endtry`.

## Doing several things at once

There are no threads — the game runs in a browser too — so `spawn` starts
another **flow**, not another thread:

```
spawn watcher
stop

label watcher
    waitUntil map.turn >= 20
    print "turn twenty"
```

Each task runs until it reaches a `waitUntil`, then parks exactly as a script
does, and the next turn resumes whichever tasks are ready. They interleave at
wait boundaries, one at a time, which is what keeps the simulation
deterministic. Up to 64 tasks may be alive at once.

**Do not end the spawning flow with `stop`.** `stop` returns before the tasks
are started, so every task spawned in that flow is silently lost. Jump past
their bodies to a label at the end instead:

```
spawn watch_one
spawn watch_two
jump setup_done

label watch_one
waitUntil map.turn > 10
...
stop

label setup_done
```

`stop` inside a task is fine — that is how a task ends.

A `spawn` can name any label in the file, including one past another task's
`waitUntil`.

## Blocks

The language is a tree, and so is a block editor: `2 + 3 * 4` is one block
holding two, and `if a and b` is a boolean block in an `if` block's slot. Text
and blocks are two views of the same structure, and converting between them
does not lose anything.

Two properties make that safe, and both are held by tests:

- **Structure is explicit.** One command per line, and every block that opens
  is closed by name — `endif`, `next`, `endwhile`. Nesting never has to be
  guessed from indentation, which is cosmetic here.
- **Round-tripping is stable.** Reading an expression into a tree and writing
  it back produces text that reads the same way and parses to the same tree,
  with parentheses kept only where dropping them would regroup the expression.

The one thing a visit to the block editor does change is indentation that does
not follow the block structure: it is re-indented to match the nesting, since
that is what the blocks show. Indentation inside `if`, `foreach`, `for`,
`while` and `try` is already structural and comes back exactly as it was.

Comments and blank lines belong to the line below them, so a script that goes
to blocks and back keeps them.

The palette in the editor carries a template for everything above, including
the newer content — troops by kind, income and expenses, what a country is
worth, districts, the research lock, `wait N turns`, `set … to` and printing
with `{values}`. Each template is a line the parser already understands, so a
block dropped from the palette is ordinary script text from the moment it
lands.

## Campaigns

Version 6. Everything a hard, scripted scenario needs from its script. The plan
these serve is `docs/design/campaigns-plan.md`.

### Asking the player, and hearing the answer

```
#OD/MapEngine/6
dialog talks wait                 # plays dialog/<lang>/talks.oddlg and waits
if dialog.choice == "cede"
    peace RUS UKR take array.east truce 10
elseif dialog.chose.neutral       # taken at any point in that conversation
    truce RUS UKR 4
endif
```

`dialog NAME wait` opens the conversation and parks the script until it
closes; the script resumes the moment the player answers, not at the next
turn. It is a `dialog` followed by `waitUntil dialog.done`, so like any
`waitUntil` it must be at top level. A plain `dialog NAME` (version 2) still
opens a conversation without waiting.

| reference | |
|---|---|
| `dialog.choice` | the key of the last option taken in the latest conversation |
| `dialog.chose.KEY` | whether KEY was taken at any point in it |
| `dialog.done` | false while it is open |
| `dialog.busy` | a map conversation is on screen now, any flow's |

One conversation is on screen at a time. `dialog NAME wait` waits its turn: a
flow that asks while another flow's conversation is open parks until it
closes, and the flow that asked first reads its own answer before the next
one opens. A plain `dialog NAME`, without `wait`, does not queue.

The options are the `> Label -> key` lines of the `.oddlg`. With nobody to ask
— a headless server, a `--simulate` run, an AI training run — the first option
on every question is taken, so a campaign still plays through, the same way
every time. `OD_DIALOG_PICK=neutral,accept,refuse` walks a different route:
one key per question, in the order the questions are asked, so the first
answers `neutral`, the second `accept` and the third `refuse`. A key that
question does not offer, and every question past the end of the list, takes
the first option.

### A campaign map

A campaign is a map whose `metadata.json` says which campaign it is and who
plays it:

```json
{"campaign_id": "ukraine2021", "player": "UKR", "has_scripts": true, ...}
```

Country select is skipped and that country committed; every save made from
the map carries `campaign_id`, which is what puts the flame on it in Load
World. The Campaigns screen lists `data/STDmaps/campaigns_index.json`.
`tools/generate_scenario.py` writes both from a scenario with a `"campaign"`
block — see the top of that file, and `tools/data/campaigns/ukraine2021/`.

The scripts of a new world run while it loads, before the player has a
country. Wait for one before the first conversation:

```
waitUntil campaign.started
dialog briefing wait
```

| reference | |
|---|---|
| `campaign.started` | the player is in the game (always, headless or simulated; never while a save re-runs its scripts) |
| `campaign.player` | the player's country code |
| `campaign.id` | the map's `campaign_id`, or `""` |
| `campaign.outcome` | `"won"`, `"lost"` or `""` |

### A speaker with no face

In the map's `comms/cast.json`, `"faceless": true` shows the speaker's name and
role on the plate and no picture: the link carries a voice and a camera-off
mark. For real people under changed names.

```json
"Envoy": { "display": "The Envoy", "role": "Kremlin", "faceless": true }
```

### Objectives and meters

```
objective hold "Hold Kyiv until spring"
objective hold done                 # or failed, open, remove
meter aid "Foreign aid" 40 100      # label, value, max (100 if left out)
meter aid meter.aid - 10            # a new value; any expression
meter aid remove
```

They appear in a panel at the top right of the map, objectives first. A meter
warms from green to amber to red as it drains. `objective.KEY` reads `open`,
`done`, `failed`, or empty for one that does not exist; `meter.KEY` its value
(0 if never set) and `meter.KEY.max` its maximum.

### The end

```
win "Kyiv held. The invasion has failed."
lose "The government has fallen."
message "Briefing" "Three turns until the border opens."
```

`win` and `lose` decide the campaign once — a later `win` or `lose` is
ignored — and offer the player **Keep playing** or **Main menu**.
`campaign.outcome` reads `won`, `lost`, or empty. `message` is a plain briefing
with an OK button.

### Treaties

```
peace RUS UKR take 120 121 array.donbas pay 500 truce 12
peace GER POL give 33 grant 200
truce USA CAN 5
cede array.crimea to RUS
pay USA UKR 300
```

`peace A B` ends their war through the same settlement a negotiated ceasefire
uses, read from A's side: `take` provinces from B, `give` provinces to B, be
paid `pay` N by B, `grant` N to B, and forbid war between them for `truce` N
turns. Money is capped at what the payer holds. `truce A B N` alone forbids
either declaring war for N turns (0 lifts it); `truce.A.B` reads the turns
left. A truce binds the AI and the player, not the script that made it.
`cede` moves provinces without a war. `pay` moves money, never more than the
payer has.

Province lists take ids, `province.N`, variables, expressions and
`array.NAME`. A province that does not exist is an error, not skipped: a treaty
that quietly hands over one province fewer is a campaign that cannot be won.

### States, sides and standing terms

```
secede array.baltic as LIT "Lithuania" color #c9a227
secede 401 402 as UKR "Ukraine" in peace
puppet BLR of RUS              puppet BLR free
neutral FIN 20                 neutral FIN off       (no N: until lifted)
demilitarize array.rhine turns 15                    demilitarize array.rhine off
aid USA UKR 40 turns 10        aid USA UKR stop
join POL GBR against GER       join FRA POL
reinforce UKR 20000 as militia     reinforce RUS 50000 at 120 121
```

`secede` makes a new country from provinces of one owner, with the code, name
and colour given; the flag is generated. It starts at war with its parent
unless `in peace`, and a peaceful one is guaranteed by nobody -- add that with
`set` if the story wants it. A code already in use is an error.

A **puppet** declares no war and signs no alliance of its own. It is allied to
its overlord, enters its overlord's wars, is defended by it, and is at peace
when its overlord is -- however that peace came about. Its overlord may not
attack it. `overlord.X` reads the overlord's code, or `""`.

A **neutral** declares no war and joins no alliance; its alliances lapse when
it is made neutral, and so do the guarantees it gave. It may still be
attacked, and guarantees of it stand. `neutral.X` reads the turns left (9999
for indefinitely).

**Demilitarised** provinces are cleared at once and every turn after: anyone
standing there, the owner included, walks to a neighbouring province of their
own, or is stood down if there is none. `demilitarized.PID` reads the turns
left.

`aid A B N` pays N a turn, never more than A has; `aid.A.B` reads it. `join A B`
puts A into every war B is in, on B's side (or one, with `against`).
`reinforce` adds men -- at the provinces given, else spread over the country's
provinces facing an enemy, else its most populous one -- as `line`, `militia`,
`assault` or `mech`.

All of these bind the AI and the player, never the script: a script may still
declare war for a neutral, or sign an alliance for a puppet.

### Computed references

```
set var.target = 120
if province.{var.target}.owner == "RUS"
    set province.{var.target}.troops 50000
endif
```

A `{...}` inside a reference is filled in first, then the reference is read or
set as if it had been written out.

### Saving

From 1.4 a save carries the script's variables, arrays and lists, every
waiting flow (by script and line), and the objectives, meters, truces,
puppets, neutrals, demilitarised provinces, aid and outcome. Reopening a save still runs the entry scripts from the top — that is
what rebuilds the world as it was at turn zero — but silently: no dialogue,
no message. Then the saved state replaces what that run built, and each flow
resumes where it had got to. If the map's script has changed since the save
and a flow's line no longer says what it said, that flow is dropped and the
error says so.

### Translating a campaign

Dialogue is translated as whole files: `dialog/<code>/name.oddlg` beside
`dialog/en/`, falling back to English per file. `tools/dialog_check.py`
checks each against the English (pages, choice keys, speakers).

Everything else the player reads — objective text, meter labels, `win` and
`lose`, `message`, and each speaker's `display` and `role` in
`comms/cast.json` — is looked up in the map's `lang/<code>.json`, a table
from the exact English to the translation. It is looked up before `{...}`
is filled in, so a translation keeps the placeholder:
`"{var.count} republics"` → `"{var.count} республік"`. A string the table
lacks falls back to the game's own table, then to the English. Because the
text is translated when the statement runs, a save keeps the language it
was played in. `tools/campaign_strings.py <id>` lists the strings;
`--check` reports missing, stale and broken-placeholder entries.

### Walking every route

`tools/campaign_routes.py <id>` plays a campaign in `--simulate` until
every option of every question has been taken once, and reports the
dialogues, labels and endings no route reached, and any route with no
ending. It reads the lines the game writes with `OD_SCRIPT_COVER` set:
`[ASK]` per question, `[SHOW]` per dialogue, `[COVER]` per label passed,
`[ENDING]` when it ends (and `--simulate` stops there).

## Economy, monuments and doctrines

```
#OD/MapEngine/4
if map.turn == 0
  # A starting state, so guarded: entry scripts run again on every load.
  set country.GER.sector_tax.oil 15            # in force from turn one
  set country.GER.nationalised.metal true       # within its cap, or refused
  set province.412.monument university          # placed, not bought
  set province.412.monument_level 2
  set country.GER.policy.total_war_economy true # costs what a click costs
  if map.goods_economy
    set country.GER.goods.fuel 300
    set province.412.output machinery
  endif
endif
```

Two kinds of write, on purpose:

- **Starting state** — `goods`, `raw`, `sector_tax`, `monument`,
  `monument_level`. These describe the world rather than play it: a stockpile
  is simply what the country holds, a sector tax is in force at once rather
  than walking in over the opening turns, and a monument is placed without its
  price or its research. They still respect what no scenario can wish away:
  the tax room a country's doctrines allow, a coastal monument's coast, one
  monument per province.
- **Decisions** — `sector_tax_target`, `nationalised`, `policy`, `output`,
  `monument_active`, district laws and shares, wars, treaties, claims and
  province owners. These go through the same rule
  a player's click goes through, so the caps bind and a doctrine costs what it
  costs. A refusal is reported as a script error naming the reason.

Goods writes need a goods world (`map.goods_economy`) and are refused, with an
error, in one without; goods reads answer 0 there.

**Guard starting state with `if map.turn == 0`.** Entry scripts run again from
the top whenever a save is loaded, and an unguarded `set` would put the opening
stockpile back in the middle of a war.

## Value Types

- Integers: `42`, `-5`, `0`
- Floats: `3.14`, `-1.5`
- Booleans: `true`, `false`
- Strings: `"Modern Day"` (double-quoted)
- References: `country.USA.treasury` (evaluated to the current value)

## Example Script

```
#OD/MapEngine/1
# Cold War setup script

# Give major powers starting bonuses
set country.USA.treasury 10000
set country.RUS.treasury 8000
set country.CHN.treasury 6000

# Set up alliances
set country.USA.allied_with GBR true
set country.USA.allied_with FRA true
set country.RUS.allied_with CHN true

# Check if it's the modern day map
if map.date == "Modern Day"
    # Reduce population in war-torn provinces
    foreach province in country.SYR
        if province.population > 500000
            set province.population 250000
        endif
    next
endif

# Force a province to change ownership
if country.RUS.at_war_with UKR
    set province.42.owner UKR
endif
```

## Error Handling

If a script has syntax errors or references non-existent entities, the
script engine will:
1. Print the error to the console
2. In debug mode, display the error in the bottom-right corner of the
   screen for 3 seconds: `Failed to load script: [name].txt error: [message]`
3. Continue executing the next script (one bad script doesn't stop others)

## The Map Editor Script IDE

The **Scripts** tab of the map editor manages a map project's scripts:
- **+ Script** creates a new entrypoint (pre-filled with the header),
  **+ Library** creates a header-less library file.
- The list shows every project script with an `[entry]` / `[lib]` badge —
  **double-click** (or select + Edit) opens it in the editor.
- A second list shows loose `.txt` files in `data/scripts/` on disk;
  double-clicking imports a copy into the project.
- Scripts are saved inside `.uodmap` projects and exported into the `.odmap`
  archive automatically (`has_scripts` is set for you).

The editor itself supports full cursor editing (arrows, Home/End,
PageUp/Down, click-to-position), syntax highlighting, paste (Ctrl/Cmd+V),
Ctrl/Cmd+S to save, and ESC to save & close. While typing, matching
completions appear in the hint bar at the bottom with a one-line description —
**Tab** inserts the highlighted one.

## Packaging

Scripts written in the map editor are packaged automatically on export.
For hand-built archives: place files in the `scripts/` directory of the
`.odmap` (or `data/scripts/` before running `package_odmap.py`) and set the
`has_scripts` flag in `metadata.json`.

Script filenames should use `.txt` extension. The engine strips the
extension when displaying error messages.

## Foreign dialects

A script can declare that it is **not written in this language**:

```
#OD/MapEngine/5 volatile gd5
```

Everything after that line is handed to the named dialect's translator, which
turns it into ordinary Open Doctrines script text before anything runs it.

| dialect | revision | what it reads |
|---|---|---|
| `gd5` | 1 | Greater Diplomacy 5 scripted events — a JSON array of conditions and actions |

### A dialect translates; it does not execute

This is the rule the whole thing rests on. Every dialect's output goes through
the same preprocessor and the same interpreter as a native script, so a dialect
can never acquire semantics of its own. Give each dialect its own evaluator
instead and the engine's behaviour becomes the union of all of them, every
dialect needs its own tests against a live world, and
`tools/script_surface.py` — which records what this language can do — stops
describing the thing that runs.

Three consequences worth knowing:

- **The translation is readable script.** It is not a private representation;
  it is text you could have written, and the engine runs exactly that.
- **The declared engine version still applies.** The header is re-attached to
  the translation, so `#OD/MapEngine/3 volatile gd5` refuses a translation that
  used a version 4 statement. A dialect cannot smuggle in a newer language.
- **What a dialect cannot express becomes a comment and a diagnostic**, never a
  silent omission. The game prints those at load.

### Why "volatile"

Because a file that declares one is pinning a moving target. A native script's
meaning is fixed by its engine version; a `volatile` script's meaning also
depends on a translator that can improve between builds — an event that could
not be carried across in one release may be carried in the next, and the script
will then do more than it used to. That is usually what you want, and it is not
what "version 5" promises, so it is said out loud in the header.

### gd5: how a GD5 event becomes a task

GD5's scripts are a list of declarative events, each a set of conditions and a
set of actions, evaluated once a turn. That is what Open Doctrines' `spawn`
tasks already are — a flow parked on `waitUntil`, retested each turn — so each
event becomes one task.

| GD5 condition | becomes |
|---|---|
| `Turn Number` | `map.turn <op> <value>` |
| `Variable` | `var.<variable> <op> <value>` |
| `At War With` | `country.<owner>.at_war_with.<other>` |
| `In Faction With` | `country.<owner>.allied_with.<other>` |
| `Country Exists` | `country.<who>.province_count > 0` |
| `True` | `true` |

| GD5 action | becomes |
|---|---|
| `Declare War` / `Send Ceasefire` | `set country.<owner>.at_war_with.<target> true`/`false` |
| `Join Faction` / `Invite to Faction` | `set country.<owner>.allied_with.<target> true` |
| `Set Variable` | `set var.<name> = <value>` |
| `Send Custom Message` | `print "..."` |
| `Create Faction`, `Give Territory`, `Edit Name`, `Spawn Unit` | nothing — reported, left out |

`chain` is folded left to right, and all five of GD5's joins are expressible
because the expression language has `and`, `or` and `not`: `XOR` becomes
`(a or b) and not (a and b)`, `NAND` becomes `not (a and b)`, `NOR` becomes
`not (a or b)`.

**A condition with no counterpart refuses the event; an action with no
counterpart is dropped from it.** Those are deliberately different. Losing a
condition would turn a gate into an unconditional fire, which is worse than the
event not running; losing one action out of three still leaves an event worth
running, and the diagnostic says which one went missing.

**`trigger_type` is written into the script as a comment, not as a gate.** GD5
fires an event for the AI, the player, or both; a map script has no notion of
whose turn it is running on, so gating on it would invent a rule.

A GD5 event lives under a nation in `meta.json` and carries no owner of its
own, so a standalone file has to supply one — either `"owner"` on each event,
or once for the file:

```
#OD/MapEngine/5 volatile gd5
{ "owner": "ITA",
  "events": [ { "name": "...", "conditions": [...], "actions": [...] } ] }
```

### Adding a dialect

`src/script/Dialects.cpp` holds the registry: a name, a revision, and a
function from text to text. It links no part of the game — not `ScriptEngine`,
not `Game`, not raylib — which is what lets `tests/script_dialect_test.cpp`
check every mapping with no world loaded. If a dialect ever needs a world to
link, it has stopped being a translator.

`tools/script_surface.py --check` fails when the registry changes, and names
this section as one of the places to update.

## Limitations

- Conditions are full expressions (see **Expressions**). What is still missing
  is user-defined functions.
- `waitUntil` must be at top level.
- Entry scripts still run from the top when a save is loaded, to rebuild turn
  zero, before the saved state replaces what they built (see **Saving**). Code
  before the first `waitUntil` should still be safe to re-run.
- The script IDE has no text selection or undo yet.