# Censorship pledge: what the game hides, where, and what it does not

Open Doctrines draws the flags of real states, including states whose symbols
are banned in some countries and painful in all of them. It also lets the
player do things to the people in their provinces that real governments have
done. This document says exactly which of that the game will hide for you,
how to turn it on and off, and — just as important — what it will never hide,
so that nobody has to find out by playing.

Nothing here is a judgement about what you should want to see. It is a
setting, and it is yours.

## The setting

**Settings → Display → "Show Actual Flags".**

Turn it off and the game draws its censored flags. Turn it on and it draws
them as they were. A value you have chosen is kept in `config.json` and always
wins over every default described below.

**Stream-safe mode forces it off** and ignores the setting while it is on,
because a stream is not only the player's own screen. See `src/StreamSafe.h`
for the rest of what that mode hides.

### What it starts as

On a first run, before you have chosen anything:

| Where the machine says it is | Starts as |
|---|---|
| Germany, Austria | **Censored** |
| Everywhere else | Actual flags |

Germany and Austria prohibit the display of these symbols. The exemption for
art and the depiction of history is real and this game relies on it, but a
player there should not have to opt out of something their own law takes
seriously — so that copy starts censored and they may turn it on.

A build shipped specifically to those markets is compiled with
`OD_CENSOR_FLAGS_BY_DEFAULT`, which starts censored whatever the machine says,
because a player in Germany running an English-language computer is still a
player in Germany. **It is still only a default.** No build of this game
removes the setting, and no build decides for you permanently.

## What censoring actually changes

Three different things, because three different kinds of flag need three
different answers.

### 1. A replacement design

A country that has an authored censored flag flies that flag instead. It is a
real design, not a defacement: the same shape of thing the country might have
flown.

| Scenario | Country | Censored as |
|---|---|---|
| The Gathering Storm (1939) | German Reich | the black-white-red tricolour |
| Poland 1939 | German Reich | the black-white-red tricolour |
| Yellow River 1938 | German Reich | the black-white-red tricolour |

The Long Occupation (1962) is worth naming here even though it changes
nothing: its occupation regime was never given a swastika in the first place.
It flies an anonymous grey tricolour either way. An alternate history in which
that regime won did not need its symbol drawn to make the point.

### 2. A mosaic

Some flags are pixelated rather than replaced — the real flag, obscured.
Fourteen of them, all communist state flags:

> SOV · RUS_SFSR · CCP · CHN_PRC · CHN · DDR · YUG_SFR · MNG_MPR1939 ·
> MNG_1945 · VNM · LAO · PRK · AGO · MOZ

### 3. A clean charge, on a flag nobody authored

The game designs flags. A country that breaks away, is released, revolts, or
appears on a generated map gets a flag built from a small grammar rather than
drawn by a person, and so can arrive at a symbol no author chose.

Two of those vocabularies contain a prohibited charge: the far left's hammer
and sickle, and the far right's swastika and Nazi eagle. They are offered only
to a government of **extreme** radical intensity, and then on a 3% roll.
Nowhere else on the political compass can draw one at all — not the centre,
not an ordinary authoritarian, not a moderate left.

When one is drawn, the censored copy of that flag takes a clean charge from
the same vocabulary, in the same place, at the same size and colour: a flag of
the same movement, not a blurred one. Both copies are built in the same call,
so there is no path by which the game can have the one without the other.

This is covered by `tests/flag_censor_test.cpp`, which checks the clean copy
across 800 generated flags and also checks that the prohibited charge is
reachable at all — a test that never reaches it would prove nothing.

## Everything else keeps its flag

This is not a flag randomiser and not a general content filter. A country not
named above is drawn exactly as it is, in both modes. Turning the setting off
changes the flags on this page and nothing else on the map.

## What the game does not censor, in any mode

The setting is about **symbols on flags**. It is not about history, and we
will not pretend otherwise:

- **Population actions remain.** Integration, autonomy, resettlement, forced
  relocation, expulsion, internment, and — only in a world created with the
  Atrocities setting — mass killing. See `docs/population.md`.
- **Historical events remain.** The Armenian Genocide and the Sayfo, the
  Holocaust and the Porajmos, the Soviet deportations, the genocide against
  the Tutsi, Darfur. They are offered to the player holding that country as a
  choice, and **Refuse is always one of the options**.
- **The Remembrance record remains**, and cannot be cleared. What was done
  stays written down.

None of it is rewarded. No achievement counts any of it. Every coercive act
costs alignment, credibility and the work of the people it was done to. The
game says in its own words, beside every one of those options, that Open
Doctrines does not condone genocide, ethnic cleansing or any atrocity.

Hiding a symbol is a courtesy to the person looking at the screen. Hiding the
history would be a lie, and this game is about governments, which means it is
about what governments do.

## Where this lives

For anyone reading the source or checking a claim above:

| What | Where |
|---|---|
| The setting | `Config.h` · `Config.cpp` · Settings, Display tab |
| The regional default | `src/i18n/Region.h` |
| Replacement designs | `flag_censored` in `tools/data/scenarios/*.json` |
| The mosaic list | `censor` in `tools/data/scenario_flags.json` |
| Generated flags | `src/flag/FlagGen.cpp` — `isHateSymbol`, `allowHate` |
| Which flag is drawn | `Game_Loading.cpp` · `Game_Policies.cpp` |
| Tests | `tests/flag_censor_test.cpp` |
| The long version | `docs/flag-censoring.md` |

## Changing any of it

The lists above are deliberately short and deliberately specific. Widening
them is a legal and editorial question rather than a matter of taste, and a
pull request that adds a country to either list should say which law or which
reasoning it is acting on. A request to make the game hide **less** is read
the same way.

If something in the game should be on one of these lists and is not, open an
issue. That is a better outcome for everyone than a player meeting it
unprepared.
