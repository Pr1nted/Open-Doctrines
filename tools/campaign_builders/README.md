# Campaign builders

Some campaign scripts are too long, or carry too much generated geometry, to
edit by hand. For these, the builder here is the source and
`tools/data/campaigns/<id>/scripts/campaign.txt` is its output. **Edit the
builder, not the script**, then rebuild:

```
python3 tools/campaign_builders/<id>.py
python3 tools/campaign_builders/lint.py tools/data/campaigns/<id>/scripts/campaign.txt
python3 tools/generate_scenario.py <id>
```

| Campaign | Builder | Shapes it reads (`paths/`) |
|---|---|---|
| Old World Order | `britain1919.py` | — |
| USSR, 1990 | `ussr1990.py` | — |
| Constantinople, 1453 | `constantinople1453.py` | `path_eu.txt`, `path_as.txt` |
| The Water Line, 1672 | `waterline1672.py` | `path_nl_*.txt` |
| Yellow River, 1938 | `yellowriver1938.py` | `path_yr_*.txt` |
| Doggerland, 6150 BC | `doggerland6150bc.py` | computes its own, and writes the scenario's `places` |

The other campaigns (Ukraine, Poland, Tibet, Carthage, Paraguay) are written
by hand: edit their `campaign.txt` directly.

`paths/` holds `morph`/`terrain` shapes in degrees, cut from the base map's
province raster by the `shapes_*.py` scripts. They depend only on
`data/STDmaps/map.odmap`. Re-run the matching `shapes_*.py` if the base map's
geometry changes, which also changes province ids, and every campaign then
needs rebuilding anyway.

`lint.py` catches the two mistakes the engine only reports at run time: a
`wait`/`waitUntil`/`dialog ... wait` inside an `if` or `foreach` block (allowed
only at a flow's top level), and a `jump`/`spawn` to a label that does not
exist.
