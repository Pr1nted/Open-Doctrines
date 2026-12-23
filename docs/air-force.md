# The Army screen and the air force

How the military budget, airfields, AA sites, aircraft and air missions work,
and where each rule lives in the code. The plan this was built from is
`docs/design/military-budget-and-air-plan.md`.

## The military budget (Army screen, the sword)

Each branch, army, navy and air, has a bill: what it strictly needs per turn.
A slider sets how much of that bill you pay, from 50% to 150%. **At exactly
100% nothing happens**, and every rule below is skipped. That is also the
default.

| Branch | Underfunded | Overfunded |
|---|---|---|
| Army | up to 8% of men desert a turn (at 50%); unrest rises where they leave | a pool of attack / defence / manpower bonus, split by Military doctrines |
| Navy | after a per-hull grace period, hulls wear (never below 1 health) | +damage dealt; ships near a friendly port get repaired |
| Air | airfields and AA sites wear 8%/turn at 50% | they mend 10%/turn at 150% |

Port repair needs the ship to sit near the port for 2 turns:

- Port level 1 repairs boats.
- Level 2 repairs everything but carriers.
- Level 3 repairs anything.

The rate scales with both the port owner's navy funding and the ship owner's.
The Navy view draws each port's repair ring.

Rules: `src/MilitaryBudget.h`. Turn: `Game::processMilitaryBudgets` in
`src/Game_Military.cpp`. Screen: `src/Game_ArmyPanel.cpp`.

## Airfields and AA sites (Air view, bottom bar)

A province holds one air structure, an airfield **or** an AA site, at level 1
to 3. Each is researched in Research → Buildings and built from the
province's panel in the Air view.

- **Airfield.** Level 1 flies trainers and transports, level 2 fighters,
  level 3 bombers. It bases 12, 30 or 60 aircraft.
- **AA site.** Covers its own province at level 1, one ring of neighbours at
  level 2, and two rings at level 3. It shoots at air-delivered strikes (napalm
  and carpet bombing from artillery, and air missions) and shares one roll with
  the AirDefence monument, capped at 95%.
- **Damage.** At 50% damage or worse a structure is out of service. Repair it
  outright from the panel, or overfund the air budget.

Rules: `src/AirStructures.h`.

## Designing aircraft (Army screen → Aircraft)

A design is:

- an airframe;
- an engine (an airframe with several engines takes several);
- a fuel tank;
- armour;
- one part per weapon slot.

Every part comes from the **Air** research tab. A design stores only part ids.
Its speed, range, attack, bombload, cost and upkeep are always derived, so a
saved design can never disagree with the catalogue.

The **role fit** bars score a design for interception, escort, strategic
bombing, ship strike and paradrop. No design is good at all five:

- The airframe class gates the roles.
- Weight costs speed and range.
- A slot holding a gun is a slot not holding a bomb bay.

A design under 180 km/h is refused as underpowered. "Suggest" builds the best
design your research allows for a role, by exhaustive search.

A design that has aircraft built or on order cannot be changed or deleted; save
a copy instead.

Rules: `src/AirParts.h`. Screen: `src/Game_AirPanel.cpp`.

## Production (Army screen → Production)

Pick a destination airfield and a quantity, then press Order on any design:

- **Price.** Paid in full when placed, and refunded in full on cancel.
- **Build time.** The design's build time plus a little per 4 aircraft.
- **Paused airfield.** If the airfield is out of service, the order waits.
- **Lost airfield.** If the airfield is lost, the order is lost too.

"Same again" repeats the last order. Aircraft cost upkeep from the air budget.

## Missions (Air view → an airfield → Fly mission)

| Mission | Package needs | Does |
|---|---|---|
| Defend airspace | armed aircraft | patrols a ring around a friendly province until recalled; attacks enemy packages that cross it |
| Bomb province | bombs | kills enemy troops, can knock a level off industry and forts, damages an airfield and the aircraft parked on it |
| Paradrop | transports | lands paratroopers (100 men per unit of capacity), who assault the province like a landing |
| Strike ship | bombs or torpedoes | damages the enemy ship nearest the point chosen |
| Strike monument | bombs | can take a level off a monument, or destroy a fragile one |

**Range.** A package flies as far as its shortest-ranged aircraft. A strike
must reach the target and come back.

**Order of resolution.** Patrols go up first. Strikes then fly in the order
they were ordered.

**Losses.** In every enemy-held province crossed, a strike is shot at by AA,
the AirDefence monument and enemy patrols. Armour and escorts reduce losses,
and a patrol that fights an escorted package loses aircraft too. Nothing is
certain death.

**Heatmap.** While planning, the dots on targets in reach show the share of
the package expected to be lost on the way. It is reckoned only from what you
can see.

Rules: `src/AirMissions.h`. Turn and planning: `src/Game_AirMissions.cpp`.

## The AI (`OD_AI_AIR`)

**Off by default.** The shipped model plays exactly as before, and the air
research stays hidden from it.

With `OD_AI_AIR=1`, an **air brain** (`src/ai/AirBrain.*`) decides each turn:

- the three budgets;
- air research;
- building;
- designing, part by part;
- production;
- up to three missions.

It uses its own networks and its own file, `<model>.air`. Game rules decide
only what is legal; its networks choose among the legal options. It is
trained with the rest of the model, rewarded by the war module's outcome.

- **Under fog of war** it plans from what its own country can see, as the
  player's heatmap does (the truth again under `OD_FOG_AI_TRUTH`).
- **Its orders go through the AI's order stream** (`src/sim/Order.h`): structure
  builds as `PendingUpgrade`, aircraft orders and missions as their own kinds
  (tags 16 and 17), each priced and checked before it is issued. The budget
  and saved designs are the country's settings and are set directly.

### Without the air brain

Two rules work with the shipped model (`AISystem::airborneReflex` and
`ruleResearchPick`):

- **Paratroopers.** A country at war with transports at an airfield researches
  Airborne Troops, keeps one planeload of paratroopers at each such field, and
  drops them where `weighAssault` puts the landing force at 1.5 times the
  defence or more, after the route's expected losses. `OD_AI_AIRBORNE=0` turns
  it off; with `OD_AI_AIR` on the air brain decides instead.
- **Monuments.** See `OD_AI_MONUMENT_TECH`: a country at peace, flush enough
  to build a monument and holding no kind it could build, researches the
  cheapest monument node. Not at war: without that condition the rule cost 53
  rating and France's survival under a rush.

`OD_ACT_HIST=1` prints `[AIRBORNE]`, `[PARADROP]` and `[MONUMENT]` counters.

## Maps

`tools/generate_air.py` writes each shipped map's starting air forces as an
`air.json` member:

- **How many airfields:** from the army's size.
- **Where:** at the most industrial provinces.
- **What they fly:** set by era.
- **Designs:** made at load by the same auto-designer.

They load in every world, for every country. Until a retrained model flies
them (`OD_AI_AIR`), an AI country pays no upkeep for its airfields and planes,
so they are not dead weight on its budget; a human player's are billed as
usual. Each country's is cut at load to what 15% of its gross income pays
for (`trimStartingAirForces`): levels come down first, then aircraft.
`OD_AIR_AUDIT=1` prints what each one starts with. `OD_NO_MAP_AIR` leaves them out, as worlds were before.

## Mods (Gearbox 1.7)

`gearbox:military.read` and `gearbox:military.write` gained the budget, hull
wear and the air force: `country_military_budget`, `country_military_bill`,
`set_country_military_budget`, `ship_wear`, `province_air_structure` / `_level`
/ `_damage`, `province_aircraft`, `country_aircraft`, `build_air_structure`,
`order_aircraft` (by role, auto-designed) and `order_air_mission` (with the
planner's default package). Every write calls the function the player's own
control does, so it is priced, research-gated and range-checked the same way.
Reference: `docs/gearbox-abi.md`. They first ship in `gearbox-v1.7`.

Gearbox 1.8 adds `order_recruit`, which raises troops by kind and is how a mod
puts paratroopers at an airfield for `order_air_mission` to drop: a paradrop
carries the paratroopers stationed there and is refused without them.

## Multiplayer and fog

- **Multiplayer.** Designs, orders and missions travel as acts, re-checked
  and re-priced on the host.
- **Fog.** Other countries' designs, orders and missions are never sent.
  Structures and parked aircraft are sent only where you can see.
