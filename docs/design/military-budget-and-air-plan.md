# Military budget, airfields, air force and AA: plan

Status: Phases 1-3 implemented (budgets; airfields and AA; parts, designer and
production in `src/AirParts.h` and `src/Game_AirPanel.cpp`). Phases 4-6 are
still plan. It follows the shape of
`fog-of-war-plan.md`: phases that each ship on their own, with every new rule
gated so that a world without it behaves byte for byte as before.

## The request, in one paragraph

A sixth sidebar button, **Army**, sets three budgets: army, navy and air. Each
budget is a fraction of what the forces strictly need.

- **Army.** Underfunding makes men desert, and desertion raises unrest in the
  province they deserted from. Overfunding gives a small attack, defence or
  manpower boost, and a new **Military** doctrine tab decides which.
- **Navy.** Underfunding makes ships decay, per ship and after a grace period.
  Overfunding repairs ships docked near a friendly port.
- **Air.** The budget does the same to airfields.

Airfields (levels 1-3) and AA sites are province structures on one shared
layer. Aircraft are designed by the player from researched parts. They are
built at airfields, grouped into packages, and flown on missions: intercept,
bomb, paradrop, or strike a ship or monument. Missions lose planes to AA,
enemy fighters and the existing AirDefence monument, and a heatmap shows where
losses are expected. All of it has to reach map scripts, the Gearbox SDK, the
AI, the shipped maps and the base tutorial.

## Ground truth found while planning

These shape the plan, and three of them are bugs or near-bugs in their own
right:

- **Ports do not repair ships today.** The only repair is the AdmiraltyYard
  monument (`Game_Monuments.cpp:435`). The ABI doc implies ports repair, so
  the doc is wrong today.
- **Nothing decays ship health.** Health only changes in combat
  (`Game_TurnLogic.cpp:4934`) and at build time.
- **Built port levels may not survive a save.** Ports load from the map's
  `ports.json` (`Game_Loading.cpp:3579`), and no port key was found in
  `saveStateJson` or the turn delta. Verify this before Phase 2, because
  airfields would copy the same pattern.
- **Upkeep is computed twice.** The two copies are `computeCountryIncome`
  (`Game_Economy.cpp:1468-1486`) and `refreshIncomeCache` (`:1591-1660`). The
  budget multiplier has to go in one helper that both call, or they will
  disagree. `BuildCosts.h` already records this exact failure for
  `shipUpkeep`.
- **The AirDefence monument already exists** (`odmon::Kind::AirDefence`). It
  intercepts artillery and ordnance in a radius, capped at 0.95
  (`processArtilleryOrders`, `Game_TurnLogic.cpp:314`). AA sites must feed the
  same interception function, not a parallel one.
- **The AI's econ head is full.** It has `ECON_ACTIONS = 12 = MAX_MODULE_ACTIONS`.
  Air needs a new module (`MOD_AIR`), and that touches `GUARD_HEADS`, the
  `s_actHist` shape and the stance tables. Widening heads is load-safe, but the
  new head is inert until a retrain (memory: masks need a retrain).
- **Research nodes are append-only.** Saves, the multiplayer wire and the AI's
  research pick all walk the list by position (`Game_Research.cpp:736`).
- **The sidebar column is already 5 × 100 px.** A sixth button needs smaller
  buttons or a scrolling column (`kSidebarTabCount`, `Game.h:2971`).

## Phases

Each phase builds, saves, round-trips, runs the AI loop without crashing, and
is worth shipping alone. Later phases depend on earlier ones. Phase 1 has no
air content at all.

### Phase 1: Army panel and army/navy budgets

**Sidebar.**
- Add sidebar button id 6, "Army", with a `makeIcon` helmet icon and the
  `m_inArmyPanel` flag.
- Add it to every place the reference lists: the `btns[]` and `sbtns[]`
  tables, `kSidebarTabCount`, the `kTabName` entry `tab.army`, panel dispatch,
  the close-X list, and the tutorial `open:army` condition.

**Panel contents.**
- An itemised breakdown: men by troop type × per-man rate × the
  `maintenanceCostMod` modifier, and ships by hull plus crew.
- A budget slider for each branch, from 50% to 150% of required, in 5% steps.
  100% is the default and is exactly today's behaviour.

**State.**
- Add `CountryMilitaryBudget { float army=1, navy=1, air=1; }` per country.
- Save it in the state JSON as an additive key.

**Economy.**
- Add `militaryUpkeep(cid, branch)`: the required cost × the budget fraction.
  Both income copies call it.

**Army underfunding** (fraction f < 1):
- Each turn a province loses `(1-f) × DESERT_RATE × men`, with
  `DESERT_RATE` around 4%/turn at f = 0.5.
- Unrest in that province rises by `deserters / pop × K`, capped per turn.
- Deserters disappear. They do not join rebels in v1. Joining rebels is an
  open question below.

**Army overfunding** (f > 1):
- The surplus `s = f - 1` is split across attack, defence and manpower. Each
  gives at most +5% at s = 0.5.
- The default split is equal thirds. Military doctrines set the weights.

**New Military doctrine tab.**
- Add a sixth folder, `Military`, to `policies.json`, with doctrine-only
  levers so no research plumbing is needed:
  - `overfundAtkWeight`, `overfundDefWeight`, `overfundManpowerWeight`
  - `desertionPct` (for example, a harsh discipline doctrine)
  - `navyOverfundRepairPct`, `navyDecayPct`
- Starter doctrines: Elite Professionals (attack), Fortress Army (defence),
  People's Levy (manpower and lower desertion, but more unrest), and Naval
  Tradition (repair).

**Navy, per ship.**
- Add `turnsSinceMaintenance` and `wear` fields (additive, in `ShipDelta`'s
  trailer).
- **Underfunded:** after a per-hull grace period (transport 3, destroyer 4,
  carrier 6 turns), health drops by `hullRate × (1-f)` per turn. So the decay
  is proportional to the shortfall. Overfunding raises decay slightly when
  the ship is in combat. The user asked for that; doctrines can turn it off.
- **Overfunded repair:** a ship within `R` px of a port owned by itself or an
  ally for at least 2 consecutive turns heals at
  `base(portLevel) × portOwnerNavyFunding × shipOwnerFunding`.
  - Level 1 repairs transports only, slowly.
  - Level 2 repairs everything except carriers.
  - Level 3 repairs everything, faster.
- The repair radius is drawn as a ring around each port in the navy view
  (tab 6).
- This also makes ports repair for the first time, which fixes the ABI doc
  claim.

**Gated.** At 100% funding every branch reproduces today's arithmetic. The AI
loop (seed 520103) should show an identical decision hash until the AI is
given the budget lever.

**AI.** Phase 1 does not train a new head. The budget is set by a resolver
rule: drop to 80% when insolvent, return to 100% otherwise. A learned lever
comes in Phase 5.

**SDK and scripts.**
- `country_military_budget` read and write, and `ship_wear`, under 1.7.
- Script refs `country.budget.army`, etc.

### Phase 2: Airfields and AA as structures

**Structures.**
- Add `ProvinceAirInfo { int airfield=0; int aa=0; float damage=0; }`.
- A province holds one structure: an airfield **or** an AA site, as the
  request says.
- Levels are 1-3. Damage runs from 0 to 1, and a structure at damage ≥ 0.5 is
  unusable.

**Building.**
- Builds go through `PendingUpgrade` with types `"airfield"` and `"aa"`.
- Costs go in `BuildCosts.h` with an `AIRFIELD_COST[]` table, next to ports.
- Manual repair is a priced order.

**Air budget.**
- Underfunding adds damage each turn.
- Overfunding heals it.
- The air budget is on the same slider row as the other two branches.

**View tab 10, "Air".**
- Shows airfield and AA icons.
- Shows the AA coverage radius by level.

**Interception.**
- AA joins the AirDefence monument's interception function, so artillery
  interception now stacks with AA sites. Keep the total under the existing
  0.95 cap.

**Research.** A small `buildings/airfields` subcategory: airfield levels 1-3
and AA levels 1-3, appended.

**Persistence.** The save state JSON and the delta trailer, and
`editor_set_province_airfield` for the map editor.

No aircraft yet. An airfield does nothing except exist, take damage and cost
upkeep. That is deliberate: it lands the layer, the save and the editor before
the hard part.

### Phase 3: Aircraft parts, designer and production

**Air research tree.**
- A new research category, Air, which is expensive. Its subcategories are
  engines, fuel tanks, fighter bodies, bomber bodies, armour, cannons and
  ordnance racks.
- Each node unlocks a **part** with stats.

**Parts.** Each part has weight, cost, and one or more of: speed, range,
attack (air-to-air), bombload, armour and reliability.

**Designs.**
- A design is `{body, engine, tank, armour, weapon[]}`, constrained by
  `body.slots`. Its stats are derived and never stored, so a design cannot go
  stale.
- Designs are per country and named. Save them as an additive JSON key.

**Designer UI.** An Air sub-tab inside the Army panel, with part pickers and
live stats.
- The **role fit** readout is the point of the whole mechanic. It shows how
  well a design does at interception, escort, strategic bombing, ship strike
  and paradrop, so no single design is good at all of them.

**Production orders.**
- A design × quantity → a destination airfield, with an airfield-level gate:
  - Level 1: transports and trainers only.
  - Level 2: fighters.
  - Level 3: bombers.
- Production is one list, with up and down quantity nudges and a "same again"
  button. It has to be fast, as the user asked.

**Auto-generated designs.**
- A procedural generator (`tools/` or C++) makes one sensible design per role
  from whatever parts a country has researched.
- The AI and every map's starting air force use these designs.
- Seed the generator from the country id plus the turn, so it is
  deterministic.

### Phase 4: Missions

**Packages.** Clicking an airfield and choosing "Assemble package" picks
aircraft based there.

**Missions:**
- **Defend airspace:** patrol a set of provinces. The size depends on the
  fighter's range.
- **Bomb a province:** with bombs (industry, fort and troops damage, reusing
  `processArtilleryOrders`' damage code), or with paratroopers (a landing,
  reusing the disembark path, `processShipDisembarks`).
- **Strike a target:** a ship (reuses ship damage) or a monument (adds
  damage).

**Arrows.** A new arrow style: a dashed arc with a plane glyph at the head.
The colour shows the mission type.

**Resolution, per turn, in order:** patrols are placed, then strike packages
are routed, then each leg is resolved.

- A leg crossing a province takes losses from:
  - local AA levels × the AA research modifier
  - enemy patrols over it (fighter combat against escort attack)
  - AirDefence monument coverage
- Survivors deliver their effect.
- An airfield that is bombed takes damage, and has a chance of destroying
  parked planes.

**Loss heatmap.** An overlay showing the expected loss rate per province for
the selected package. It is computed from **what the player can see**, so
under fog of war it uses `fogEstimate`, never the truth.

**Determinism.** Mission resolution uses only the seeded game RNG, in a fixed
order, so the multiplayer and replay paths stay valid. History, timelapse and
rewind already refuse fog worlds. Air must not open a new truth leak.

### Phase 5: AI control, the learned levers

The ask is real decision-making, not reflexes, so this phase adds network
heads, not heuristics:

- **`MOD_AIR`, a new module.**
  - Actions: build airfield, build AA, order production for a role,
    launch intercept patrol, launch strike, launch paradrop, repair, and
    idle.
  - Features: own sorties and losses, enemy AA density near the frontier,
    and airfield count and damage.
- **Budget lever.** Discrete ±10% actions for each branch, added to the
  politics head (which has room) or to `MOD_AIR`.
- **Target choice.** Each strike candidate is scored by the resolver's own
  expected-loss numbers (memory: expose the resolver's numbers), and the head
  picks between candidates.
- **Version bumps.** This bumps `FEATURE_COUNT`, `GUARD_HEADS` and the
  `s_actHist` shape. Loading an old model is safe, but the new heads are
  inert. **It needs a retrain**, and the frozen `data/ai/model.bin` must not
  be overwritten. The new model goes through `model.loop-base.bin` and the
  bench as usual. Expect the first retrain to be weaker than shipped 187
  (memory: from-scratch retrain).

### Phase 6: Content, tutorial and docs

**Maps.**
- Generate starting airfields, AA and air forces for every shipped map and
  scenario.
- For Modern Day, place airfields near the largest-industry provinces,
  scaled by military size. Use project-authored data only: no
  unlicensed air-base datasets (see the GREG/ACOR precedent).
- For 1914, few or none. 1939 gets period parts.
- Add pipeline step(s) to `run_pipeline.py` and regenerate `data/saves/`.

**Tutorial.**
- `tut_army.oddlg` covers the budget sliders, desertion and port repair.
- `tut_air.oddlg` covers building an airfield, designing a fighter, a patrol
  and a strike.
- Link both from the base `tutorial.oddlg`, and gate the steps on
  `open:army` and `view:air`.
- `--tutorial-walk` must exit 0.

**Docs and translations.**
- `docs/air-force.md`.
- i18n extract and sync for 44 languages.
- Update the ABI doc for 1.7.

## Decisions needed before Phase 1

1. **Do deserters join rebels or a militia?** The v1 default is that they
   vanish, and only unrest carries the effect.
2. **Does overfunding the navy raise combat damage dealt, or taken?** The
   request says damage would be "higher if you overspend". The plan reads
   that as damage *dealt*, a combat bonus. Confirm.
3. **Is the budget range 50-150%?** A narrower range keeps the AI-loop
   variance down.
4. **Sixth sidebar button: shrink all buttons to about 84 px, or let the
   column scroll?**

## Size estimate (rough)

| Phase | Scope |
|---|---|
| 1 Budgets | ~1.5k lines C++, 1 doctrine folder, tests |
| 2 Air structures | ~1.5k lines |
| 3 Parts and designer | ~3k lines, plus a research tree |
| 4 Missions | ~3k lines, plus arrows and the heatmap |
| 5 AI | heads plus a multi-night retrain and bench |
| 6 Content | pipeline, maps, tutorial, i18n |

The phases cannot all land at once without making every later bug unbisectable.
