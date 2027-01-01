# The goods economy: market, priority, shortages

A world made with the goods economy turns raw deposits into four goods in
provincial factories: consumer goods, machinery, fuel and munitions. This page
covers what a player can do with them. The recipes and the extraction side are
described in `src/GameStructs.h` and `tests/goods_recipe_test.cpp`.

Without the goods economy, none of this runs. Every entry point returns early,
the combat multiplier is exactly 1.0, and no save key is written.

## Screens

| Where | What |
|---|---|
| Economy > Goods | living standards; a card per good (held, net per turn, cover, a 24-turn stock line); the raw-to-goods chain with each recipe; shortage effects; production priority |
| Economy > Market | buy and sell all eight items in steps of 1, 10, 100 or 1000; auto-buy per good; price trend |
| Economy > Factories | every province with factories, what it makes, and buttons to direct it or hand it back |
| Map > Resources | four more buttons (keys 6-9) shade every country by its cover of one good: short, covered, plenty |
| Player banner | a "Shortages" chip with an icon per good that is short; click it to open the Goods tab |
| Trade / ceasefire table | a Goods section on each side; the footer values the goods at market |
| Province panel | each deposit is drawn with its icon |

The nine icons (four raw materials, gold, four goods) are generated in code,
not loaded from files (`src/GoodsIcons.cpp`).

## Rules

**Prices.** A good's price is its base price times
`clamp(sqrt((world want + 1) / (world have + 1)), 0.6, 2.5)`. For consumer goods
and fuel, want and have are this turn's demand and output. For machinery and
munitions they are the world's reserve targets against its stockpiles. Buying
costs 15% more than the price and selling fetches 15% less. Prices are
recomputed once a turn (`updateGoodsMarket`).

Raw materials have fixed prices. Buying one costs what a factory pays to buy it
in, and selling one by hand fetches 25% more than the automatic surplus sale.

**Orders.** Orders are placed during a turn and settle at the end of the turn:
after your factories run and before your people eat. Sales settle first, then
purchases, which are limited by the treasury. Auto-buy tops consumer goods up
to what the population wants, and each other good up to what was used last
turn.

**Production priority.** Civilian, Lean civilian, Balanced (the default), Lean
war and War. The dial weighs what undirected factories choose to make:
consumer goods get more weight toward Civilian, fuel and munitions toward War.
Machinery is never weighted. At Balanced every weight is exactly 1.

**Shortages.** Armies attack and defend at `0.8 + 0.2 × munitions reserve fill`.
Army fuel that the treasury cannot pay for is left unbought. The unfuelled
share also cuts attack, by up to 25%. Low consumer goods already fed unrest and
slowed growth, and short machinery already held up building; the Goods tab now
states all four.

**Deals.** The trade terms already carried goods (`CeasefireTerms::ourGoods`
and `theirGoods`). The table now shows them. The AI values a deal's goods at
the market: what it receives at the sell price, what it gives up at the buy
price.

## Files

- `src/GoodsMarket.h` — prices, the priority dial and the shortage multipliers.
  Pure functions, tested by `tests/goods_market_test.cpp`.
- `src/GoodsIcons.h` / `.cpp` — the icons, with no raylib dependency.
- `src/Game_Goods.cpp` — market settlement, multiplayer orders, save state,
  the goods map layer, and the Goods, Market and Factories screens.
- `src/Game_Economy.cpp` — `processProduction` calls `settleMarketOrders`
  after the factories run.
- `src/Game_SheetTerritory.cpp` — the Goods rows on the trade table.

## Things that bite

- **Multiplayer:** a client sends its orders, auto-buy, priority and factory
  directions under `"goods"`. The host replaces that country's orders rather
  than adding to them, because clients resubmit. Factory directions were never
  sent before this; they are now.
- **Fog of war:** `goodsPriority`, `marketAutoFill` and `goodsProduction` are
  keyed by country id, so they are in `fogStateJsonFor`'s filter. The goods map
  layer shades only what the player can see.
- **Saves:** older saves load with the default priority, no auto-buy, and
  prices recomputed on the first turn.
