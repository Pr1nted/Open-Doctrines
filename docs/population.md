# Population actions

What a government can do for, or to, a community living in one of its
provinces. Rules live in `src/Game_Population.cpp`; the overlay and the
Remembrance record in `src/Game_PopulationUI.cpp`.

## The actions

| Action | Who may order it | What it does |
|---|---|---|
| Integration programme | anyone | money each turn; shifts the community's share toward the majority, alignment rises |
| Autonomy | anyone | a quarter of the province's income each turn; alignment rises fast |
| Resettlement | anyone | paid up front; a fifth move, willingly, to another of your provinces |
| Forced relocation | authoritarian (social ≤ −25) | 70% moved to a province you choose, 10% of them die |
| Expulsion | authoritarian | 80% driven over the border (to the kin state if any), 5% die |
| Internment | authoritarian, or at war with the kin state | held until released, 1% die each turn |
| Mass killing | totalitarian (social ≤ −50) AND an Atrocities world | 60% killed |

Coercive acts carry consequences that do not wear off quickly: an alignment
drop for the community everywhere in the country, a claim on the province for
the kin state (not for internment), credibility lost with every country
(three times as much with the kin state), and the people themselves, who no
longer work. Nothing rewards them; no achievement counts them.

Every coercive option, and the "Carry it out" of a historical event, has a
"?" with the same words: it is the player's choice, and OpenDoctrines does
not condone genocide, ethnic cleansing or any atrocity.

## Population exchange

A treaty term (`CeasefireTerms::popExchange`, one switch in either deal
screen). Applied after the cessions, on the new borders: each side's majority
people living on the other's land -- 85% of them -- go to the nearest province
of their own country, and 2% die on the way. Recorded in Remembrance as
"Population exchange". No alignment, claim or credibility penalty: both
governments signed it.

The AI prices it in a deal as workers: its income per head, over the trade
payback, times (people coming home - people leaving). Its own peace offers add
an exchange when at least 100,000 would go each way and no more leave than
arrive.

## Atrocities

A world setting, chosen once when the world is created and saved with it:
the map info popup, the multiplayer host screen, `atrocities = true` in a
server config, or `OD_ATROCITIES=1`. Off by default. Without it Mass killing
is not offered at all, to players or to the AI.

## Historical events

`kEvents` in `Game_Population.cpp`, tied to maps by name:

| Map | Event | Perpetrator |
|---|---|---|
| The Powder Keg (1914) | The Armenian Genocide, The Sayfo | OTT |
| The Gathering Storm (1939) | The Holocaust, The Porajmos | GER |
| The Gathering Storm (1939) | Deportation of the Soviet Germans; of the Chechens and Ingush | SOV |
| The Gathering Storm (1939) | Internment of Japanese Americans (needs war with JPN) | USA |
| The Last Summer (1990) | The genocide against the Tutsi | RWA |
| Modern Day | Darfur | SDN |

An event fires on its date, or within 24 months after, if the perpetrator
still exists, still holds the community, and still has a government like the
one that did it (or the war). It fires regardless of the Atrocities setting.
An AI country carries it out. A player holding that country gets a popup and
chooses; Refuse is always there, and "Carry it out" is offered only where the
world's rules would allow the act. Scripted maps and worlds that started after
the date never fire it.

Data gaps: the Rohingya are not in the Myanmar data, so Modern Day has no
event for them. Crimean Tatars cannot be told apart from other Tatars, so the
1944 deportation of the Crimean Tatars is not modelled.

## Save, multiplayer, fog

`popStateJson()` writes community shares (which were never saved before),
programmes, pending orders, the Remembrance record, fired events and the
Atrocities setting. A client's actions travel as `population` entries in its
choices and are checked again by the host with `popActionProblem`. In a fog
world, shares are sent only for provinces a seat can see and programmes only
for its own country or one it has intelligence on; Remembrance goes to
everyone.

## The AI

Politics actions 12–15: help a community (integration or autonomy), move one
(expulsion or relocation), intern one, kill one. `AISystem::popPick` chooses
where; coercive picks need a community already hostile to the government, and
the game's own rules decide whether each is allowed.

A model trained before these actions existed has untrained outputs for them,
and its politics logits run to about +5000, so it would never pick them anyway.
They are masked for it (`m_popGated`). A model trained from scratch is never
gated. `OD_AI_POP_ACTIONS=1` lifts the gate for a fine-tune.
`OD_POP_BIAS=<logit>` and `OD_POP_DIAG=1` exist to exercise and inspect the
path.

Widening the politics head took `MAX_MODULE_ACTIONS` from 12 to 16, which
re-strides the dynamics heads' action one-hot. `loadModel` moves the old
columns to their new positions, so an older model's dynamics weights still
line up.
