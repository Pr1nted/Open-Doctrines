# Flag censoring

The player-facing promise is `CENSOR.md`, which ships inside the game under
Pledges & Information. **That file is the one players read, so it is the one
that must stay true** — if you change behaviour here, change it there. This
file is the implementation side: where each piece lives and what breaks.

## The setting

`Config::showActualFlags`, default from `odregion::defaultShowActualFlags()`.

The default is **region-dependent**: Germany and Austria start censored. It
comes from one function because it is needed in two places that must agree --
the member initialiser in `Config.h` and the fallback in `Config::load`, which
is used when `config.json` exists but lacks the key. Those drifting apart
would mean a first run and a run with an older config file started in
different states, which nobody would notice until a player reported it.

`Game::showsActualFlags()` is what the game asks, and it folds in stream-safe
mode, which forces censoring on regardless.

A build for a market that prohibits the symbols sets
`-DOD_CENSOR_FLAGS_BY_DEFAULT=ON`, which starts censored whatever the machine
says. That is for a regional Steam depot: a player in Germany on an
English-locale machine is still a player in Germany.

## Three paths, because flags arrive three ways

| Flag comes from | Censored by | Where |
|---|---|---|
| A scenario, with an authored alternative | flying that design instead | `flag_censored` in `tools/data/scenarios/*.json` |
| A scenario, no alternative authored | mosaic (pixelate) | `censor` list in `tools/data/scenario_flags.json` |
| The generator | a clean charge in the same place | `flaggen::generate` |

Everything else is drawn as it is. The setting is not a flag randomiser; a
country on neither list looks identical in both modes.

`FlagPattern::censored` is the **mosaic bit only**. A generated flag's censored
copy does not set it — it is a different design, not an obscured one. Reading
that bit as "is this flag censored in any sense" is wrong and will miss both
of the other two paths.

## The generated path, which is the one with logic in it

`flaggen::generate` returns `Result{actual, censored}` — **both built in the
same call**, from the same seed, so there is no code path that can produce one
without the other. The censored copy keeps the hate symbol's position, size
and colour and changes only its type: "a flag of the same movement, not a
blurred one".

`isHateSymbol` names `SWASTIKA`, `HAMMER_SICKLE`, and `SVG_FILE` whose path
contains `swastika`, `eagle_nazi` or `hammer_sickle`. It matches on substring,
so a file merely containing one of those words is caught. That is the safe
direction and is deliberate.

Only two vocabularies hold such a charge — `Zone::FarLeft` (hammer and sickle)
and `Zone::FarRight` (swastika, Nazi eagle). The gate is `Input::allowHate`,
set in `Game_Policies.cpp` only for `IdeologyIntensity::Radical`, at
`hateChance` 0.03. **No other part of the compass can draw one even with the
gate forced open**, because the charge is not in its vocabulary at all.

## Tests

`tests/flag_censor_test.cpp` (target `FlagCensorTest`, in `run_all.sh`). Links
`FlagGen.cpp` only — `FlagColor.h` is header-only and FlagGen calls nothing in
`FlagRenderer` — so it needs no window, no map and no data.

It checks the clean copy across 800 generated flags per zone, that the
prohibited charge is **reachable at all** (a test that never reaches the path
would pass against a build that had removed it), that the moderate zones never
draw one, and the region parsing behind the default.

Verified to fail on the regression it exists for: making the replacement loop
a no-op fails exactly two checks.

## Things that bite

- **Two defaults, one function.** See above. Do not inline `true` back into
  either site.
- **A braced list of string literals is a UI label table** to
  `tools/i18n_extract.py`. `Region.h` holds the environment variable names in
  variables for this reason; written as `{"LC_ALL", "LC_MESSAGES", "LANG"}` the
  extractor offered "LANG" to translators.
- **The mosaic list is basenames, not ISO codes.** `GER_REICH`, `CHN_PRC`,
  `MNG_MPR1939` are flag file names; a scenario's ISO code is a different
  thing and the two do not always match.
- **`scenario_flags.json` carries its own `$censor_comment`**, which is the
  authoritative statement of what the list is for. Keep it in step.
- **Adding a country to either list is a legal question**, not a taste one.
  `CENSOR.md` says so to players; hold a pull request to it.
