The biggest update since the game began: an air force to build and fly,
eleven story campaigns, and a new look for every menu.

### Air power

- **Airfields and AA sites.** Build them in your provinces, levels 1 to 3; an
  airfield bases transports, then fighters, then bombers. The new **Air view**
  shows them, with AA coloured by side in your colour-blind palette.
- **Design your own aircraft** from parts you research, and put them into
  production.
- **Missions**: send aircraft at a province and watch the arrows; a loss
  heatmap shows where your air force is bleeding.
- AI countries start with airfields, aircraft and AA sites, and their AA fires
  on your strikes. The AI's own air force planning (budgets, designs,
  production, missions) is built in and switches on with a later model.
- Nine shipped maps start with air forces sized to each country's army or
  industry.

### Paying for the military

The Army panel gains **army and navy budgets**. Pay less than the bill and
soldiers desert and ships wear; a port repairs them. **Military doctrines** sit
alongside.

### Campaigns

A new **Campaigns** screen with eleven story campaigns, each with dialogue,
objectives and its own ending, in all 44 languages:

Ukraine 2021 *The Winter Before*, Britain 1919, the USSR 1990, Poland 1939,
Tibet 1950, Carthage 149 BC, Paraguay 1864, Constantinople 1453, the Water Line
1672, the Yellow River 1938 and Doggerland 6150 BC.

Map makers get the scripting behind them (`#OD/MapEngine/6`): dialogue choices,
objectives and meters, peace terms, truces, secession, puppets, demilitarised
zones and aid, all surviving a save.

### A new look

Every menu is now drawn from a theme. **New Age** is the new default; **Classic**
is the look you know, one click away under **Menu style**, and the visual
editor there lets you make your own. Themes mirror for right-to-left languages. The map editor
follows the theme too.

### More to play with

- **Governments in exile** (Experimental): lose your homeland and play on from
  abroad until you can return.
- **Breaking news**: an occasional satirical front page at the start of a turn
  (Settings → Display turns it off).
- **27 new achievements** for air power, trade, landings, maps and themes.
- **Modern Day** opens with the Congo, Angolan and Sudanese wars of January 2000.
- **Load World** can sort by last played, name or turns, and pin favourites.
- A **Pledges & Information** screen with the README, the licence and the
  project's pledges.
- **New governments design new flags.** A country whose politics change
  enough now flies a flag designed the way breakaway states' flags are, keeping
  a colour of the old one, instead of a recoloured copy with an emblem pasted
  on. The government a country starts the game with keeps its real flag.
- The **map editor** places airfields, AA sites and monuments in a province,
  with their levels, and keeps them when a map is saved, exported or opened
  again. Painting, flood fill, importing and saving are much faster.

### Sound

- Choose the **sound output** and the **sound system** in Settings → Audio,
  which now also shows what went wrong when sound fails.
- If no sound system can be loaded at all, the main menu says so instead of
  staying silent. On the 32-bit Linux download it names the missing 32-bit
  libraries.

### Linux

- The window shows the game's own icon on Wayland and X11 instead of a generic
  one.
- An unzipped copy adds itself to your application menu, so GNOME shows the
  icon too. Delete the entry and it stays deleted; `"desktopEntry": false` in
  `config.json` stops it.
- itch.io downloads now say which build is 64-bit and which is 32-bit.

### Fixes

- Migration no longer piles people into one province: 1939's Tibet used to
  grow from 255 thousand to 75 million in ninety turns.
- Taps no longer go missing on Android when held a little too long.
- Clicks land under the cursor in the browser at any display scaling; Windows,
  Linux and web are now checked for it automatically.
- The Claims screen no longer freezes, and browsing saves no longer stalls.
- In the New Age menu theme the **Account** button could not be clicked.
- The four privacy settings (mod and game update checks, stream-safe mode,
  usage reports) now also work from the in-game settings, not only the main
  menu's.
- The log names the machine next to the build, and warns when a 32-bit build
  runs on a 64-bit system.
