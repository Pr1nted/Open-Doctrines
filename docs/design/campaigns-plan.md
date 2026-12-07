# Campaigns: the scenarios and the engine they need

Decided 2026-12-06. Campaigns are hard, scripted scenarios on the Campaigns
screen. A save started from one carries `campaignId` and shows the flame in the
world browser.

## The scenarios

Every one is meant to be very hard to get out of, with more than one way out.

| Campaign | Play as | Map | The way out |
|---|---|---|---|
| Ukraine, Nov 2021 — **built** (`ukraine2021`) | Ukraine | Modern Day | three turns to prepare; aid arrives only while Kyiv holds; talks with a renamed, faceless opposing leader |
| Poland, Aug 1939 — **built** (`poland1939`) | Poland | 1939 | Germany now, the Soviets on a timer; drag the Allies in, cut a deal, or fight on in exile |
| Tibet, 1950 — **built** (`tibet1950`) | Tibet | 1945 (adjusted) | make terms with China, bring India in, or set the two against each other |
| Constantinople, 1453 — **built** (`constantinople1453`) | Byzantium | new | the walls, Venetian and Genoese help, church union (aid against unrest) |
| USSR, 1990-91 — **built** (`ussr1990`) | Soviet Union | 1990 | each republic on a loyalty clock; hold it by force or by concessions; a scripted coup |
| Dutch Water Line, 1672 — **built** (`waterline1672`) | Dutch Republic | new | flood your own lowlands (terrain morph): it stops the invasion and wrecks the economy |
| Yellow River, 1938 — **built** (`yellowriver1938`) | Republic of China | 1939 (adjusted) | breach the dike: the plain floods, Japan stops, your own people pay |
| Carthage, 149 BC — **built** (`carthage149bc`) | Carthage | Rome map tech | every concession to Rome leads to the next demand |
| Paraguay, 1864 — **built** (`paraguay1864`) | Paraguay | new | alone against Brazil, Argentina and Uruguay |
| Doggerland, 6150 BC — **built** (`doggerland6150bc`) | the Dogger Folk | Modern Day with land raised (`land`) | the sea rises on a schedule; race it inland |
| Old World Order — **built** (`britain1919`) | British Empire | from the WW1 contest | hold a broken empire together |

Real leaders are renamed and get no portrait.

### What building them taught

- **Wars are fought by the script, not the armies.** Left to the AI, armies
  grow into the millions within a year (Carthage: Rome 18M, Carthage 10M), and a
  French AI landed 450,000 men in Holland on turn 1. Every campaign with a war
  at its centre now keeps the belligerents under a truce and fights the war as
  meters: Rome's resolve against the grain in Carthage, the Sultan's will
  against the walls, the French advance against the flood, the Japanese drives
  against China's will. The map shows the result (`cede`), never decides it.
- **Garrison and front caps.** Where real armies do matter -- a city's
  defenders, the Allied front in Paraguay -- the script caps them each month,
  so recruitment cannot outgrow the story.
- **People are the scenario's, not the modern map's.** Constantinople inherited
  modern Istanbul's population, which rebelled against a Greek emperor on turn
  two. `ethnic_by_power` (tools/generate_scenario.py) sets a power's
  composition outright.
- **Land the modern map does not have.** `land` in a scenario raises an outline
  to ground and cuts it into named provinces before anything else reads the
  map; Doggerland is built on it.
- **A country that is gone reads as empty.** `country.X.province_count` is 0
  for a country that does not exist (yet, or any more), not an error.

## Engine: OD/MapEngine/6

Everything a campaign needs that a script could not do before. In the order it
is being built:

1. **Dialogue answers reach the script.** `dialog NAME wait` parks the script
   until the conversation closes; `dialog.choice` is the last option taken and
   `dialog.chose.KEY` whether KEY was taken at any point in it. A closing
   conversation re-tests waiting scripts at once, not at the next turn.
   Headless runs take the first option on every question page.
2. **Faceless speakers.** `"faceless": true` on a cast entry: name and role on
   the plate, no portrait, the link shows voice only.
3. **Peace with terms.** `peace A B take 12 13 pay 500 give 40 grant 100 truce 10`
   settles through the same code as a negotiated ceasefire. `truce A B N` alone
   forbids either side declaring war for N turns. `cede PIDS to ISO` moves
   ground without a war.
4. **Objectives, meters and the end.** `objective KEY "text"`, `objective KEY
   done|failed|remove`, `meter KEY "label" VALUE [MAX]`, shown on the map;
   `win "text"` / `lose "text"` end the campaign with a choice to keep playing.
   `message "title" "text"` for a plain briefing.
5. **Scripts survive a save.** Variables, arrays, lists, objectives, meters,
   truces and every parked flow are written to `state.json` and put back on
   load, so a campaign resumes where it was instead of replaying its intro.
   The turn-0 re-run that rebuilds the starting world is silent.

6. **States, sides and standing terms.** `secede P.. as ISO "Name"` (USSR,
   Paraguay's neighbours), `puppet A of B` (Old World Order), `neutral X N`
   and `demilitarize P.. turns N` as peace terms (Carthage, 1672), `aid A B N`
   for outside help (Tibet, Ukraine), `join A B` for an intervention a
   dialogue earns, `reinforce X N` for scheduled arrivals (Constantinople's
   Genoese, the Polish mobilisation). Each is a map that is empty in an
   ordinary world, and every hook checks that first, so the AI bench cannot
   see them.

Still to come: secession *driven by loyalty* rather than by a script line,
and an outside-help meter the AI reads rather than one the script pays out.
