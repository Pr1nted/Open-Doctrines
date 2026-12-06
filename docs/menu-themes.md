# Menu themes (`.odmenu`)

A theme decides how the menus look: where everything sits, its colours,
type and spacing, and how it moves. The design behind it is
`docs/design/odmenu-plan.md`. This page is the reference for writing one.

## Where themes live

- **Built-in themes** are in `data/menus/` and cannot be deleted:
  - **Classic**, the menus as they have always looked. Every theme builds on it.
  - **New Doctrine** (the default), built on Classic, with square edges and solid panels:
    - the menu sits in a column of its own;
    - the world you were last playing sits beside it, one click from carrying
      on, or a New World card if you have no saves yet;
    - announcements sit under that card.
- **Your themes** are in `data/themes/`. Themes you import or create are
  written here, and they go with you in an `.odstate` export.

Switch themes, import, create and delete from **Menu style**, the button above
Tutorial on the main menu. No theme can move or hide that button. **New** and
**Edit** open the visual editor.

A theme is either a zip named `<name>.odmenu` or a folder of the same name. A
folder is reloaded while the game runs, so you can edit it by hand and see the
change. Either form holds:

    theme.json              {"format": 1, "name": ..., "base": "Classic", "styles": {...}}
    screens/<screen>.json   {"background": ..., "elements": [...]}
    assets/...              images it uses

## Inheritance

A theme lists only what it changes. Elements are matched by `id`:

- **The same id** changes that element's fields and keeps the rest.
- **A new id** adds an element at the end. Use `"after": "<id>"` or
  `"before": "<id>"` to place it elsewhere.
- **`"remove": true`** deletes an element. Prefer `"hidden": true`, which
  keeps the id for the tutorial.

Styles are inherited one field at a time.

## Screens

| Screen | What it is |
|---|---|
| `main` | the main menu |
| `singleplayer` | New World / Load World |
| `campaigns` | campaigns |
| `credits` | credits |
| `community` | community links |
| `pause` | the in-game pause list (drawn over the world: no background) |
| `settings` | Settings, opened from the main menu |
| `settings_ingame` | Settings, opened in a game (over the world: no background) |
| `multiplayer` | Multiplayer: the hub, join, host, the lobby and the board |
| `account` | the Account screen |
| `mods` | the Mod Menu |
| `world_browser` | Load World: your saves |
| `file_browser` | the file browser |
| `map_browser` | New World: the maps |
| `country_select` | picking a country (over the world: no background) |
| `achievements` | Achievements |
| `hud` | the in-game HUD: the bottom bar, the sidebar, the province panel, Process Turn and the side panels (over the world: no background) |
| `hud_top` | what sits over the HUD: notifications, the country finder, hints and the ceasefire screen |
| `splash` | what plays before the main menu. Its `"duration"` (ms) is how long |
| `loading` | opening a save or a new world, and the Map Editor's own loading |
| `turn` | while a turn is processed. Without one, `loading` is used for both |
| `map_editor` | the Map Editor's project screens: its start menu, Open, Create and Import (not the editor itself) |

A theme that leaves a screen out shows Classic's version of it.

## The game's own parts (native widgets)

Classic builds each screen from the game's own drawing, split into parts.
Every part is a `native:` element covering the whole window. Moving or
resizing a part's rectangle moves the part, and it is clicked where it is
drawn. Hiding a part removes it and its clicks.

| Widget | Is |
|---|---|
| `native:menu_background` | the scrolling world (also usable as a screen `background`) |
| `native:main_backdrop` | the dark gradients behind the title and the list |
| `native:main_header` | the title, the splash line, the subtitle and the rule |
| `native:main_board` | the announcement board |
| `native:main_items` | the main menu's list, with keyboard and gamepad navigation |
| `native:main_odstate_message` | the line after an `.odstate` save or load |
| `native:main_corner_icons` | the language, achievements, settings and quit icons |
| `native:main_tutorial` | the Tutorial button |
| `native:main_version` | the version number |
| `native:main_load_error` | why the last load failed |
| `native:main_update_badge` | "Update available" |
| `native:main_feedback` | short confirmations |
| `native:singleplayer_body` | the Singleplayer screen |
| `native:campaigns_body` | the Campaigns screen |
| `native:credits_body` | the Credits screen |
| `native:community_body` | the Community screen |
| `native:pause_body` | the pause list |
| `native:settings_body` | the settings panel, every tab |
| `native:multiplayer_body` | every Multiplayer page |
| `native:account_body` | the Account screen |
| `native:mods_body` | the Mod Menu |
| `native:world_browser_body` | the saves list |
| `native:file_browser_body` | the file browser |
| `native:map_browser_body` | the map list |
| `native:country_select_body` | the country picker |
| `native:achievements_body` | the achievements |
| `native:main_continue` | your most recently played world, with its map: click to carry on. With no saves, a New World card with Quick Start and Tutorial |
| `native:world_preview` | the save under the pointer in Load World (or the selected one), with its map: click to play it |
| `native:main_news` | the announcement board, filling its rectangle (nothing when there is no news) |
| `native:splash_presents` | "Pr1nted presents" in the pixel wordmark, P. opening into Pr1nted (Classic's splash) |
| `native:splash_od` | the same credit, quicker, then O.D. opening into OpenDoctrines (New Doctrine's splash) |
| `native:loading_bar` | the progress bar, filling its rectangle: `text` is the filled part, `fill` the track |
| `native:loading_throbber` | the squares walking round: `text` is their colour |
| `native:loading_world` | in `turn`, the map as it stood when the turn began; in `loading`, the preview of the world being opened |
| `native:map_editor_dialog` | the Map Editor's project screens |
| `native:settings_tabs` | the settings' categories as a column of buttons. Place it on `settings` or `settings_ingame` and the panel drops its own tab bar and draws its rows as a ledger |
| `native:menu_background_dimmed` | the scrolling world, darkened (Settings, Mods, Multiplayer) |
| `native:hud_bottom_panel` | the bottom bar: the date, the view tabs and the toolbar row |
| `native:hud_bulk` | the bulk brushes and their confirm panel |
| `native:hud_sidebar` | the sidebar's tab buttons |
| `native:hud_touch_menu` | the menu button on touch screens |
| `native:hud_country_panel` | the province and country panel |
| `native:hud_turn_controls` | Process Turn, Show orders, and the multiplayer turn panel |
| `native:hud_tab_panel` | the open side panel: Economy, Politics, Claims, Research, Monuments or Army |
| `native:hud_country_profile` | a country's profile |
| `native:hud_notifications` | notifications |
| `native:hud_country_finder` | the country finder |
| `native:hud_ui_hint` | the hint line |
| `native:hud_ceasefire` | the ceasefire screen |

### Styling the main menu's own parts

Give `main.items` a style and the menu list draws as buttons in that style:
fill, border, radius, shadow, font size, padding and `align`. Keyboard and
gamepad navigation and the tutorial's pointers still work, because it is still
the game's list. `stack.gap` sets the space between buttons, and `-1` joins
their borders into single lines. Left- or right-aligned buttons fill the width
the theme gives the list.

The pause list works the same way: give `pause.body` a style (and a
`stack.gap`) and its items draw as those buttons.

Settings can be a ledger. Put `native:settings_tabs` on the settings screen,
styled like the menu list, and the categories become a column of buttons. The
panel then drops its tab bar and draws every setting as a full-width row, with
the name on the leading side, the value on the trailing side and a reset arrow
at the end. `{settings.tab}` names the open category, for a heading over it.
New Doctrine does this in both the menu's and the game's settings.

The list keeps its groups (playing, making, the people, the files) with air
between them, and tightens on a short window so every row still fits. An
opaque `fillPress` makes a solid selection, with dark or light text to suit;
a faint one gets a mark on its leading edge.

The loading screens are ordinary screens made of small parts, so move them,
restyle them or put your own images between them. Nothing on them can be
clicked: the game is busy.

Give `main.header` a style for the title: `fontSize` is the logo's size and
`align` with `padding` holds it to one side. The splash line still hangs off
the title's end, so give the header room beside it.

A screen can carry its own `"textScale"` (0.8 to 1.5), on top of the theme's:
the game's text on that screen only, at that size. New Doctrine sets 1.15 on
`multiplayer`, whose pages were drawn at 11 to 13 points.

Two more `chrome` keys: `"corners": 0` squares every rounded box the game
draws inside the theme's parts, and `"lists": "ledger"` draws the saves and
mods lists as ruled rows instead of a box. It also turns the in-game screens
into solid sheets with one header, beside the sidebar instead of over it
(Politics, Economy, Claims, Research, Monuments, Army, the trade and peace offers, the province panel and the country profile; small windows keep the old panel).
On the menus it draws Load World, New World and the file browser in the
same look, with every dialog on them square and solid: delete and rename,
world settings, naming a new world, a map's details, its licence (reflowed
into paragraphs) and the Greater Diplomacy 5 translation. Only the drawing
changes: each button is where it always was. Turn History (a save's world
settings, or the pause menu) takes the same look, as a ruled turn list beside
the map and its export controls.

A theme that puts its own `open:account` button on the main screen takes
Account out of the list, as long as one of those buttons is showing.

Without a style, both look as they always have.

If a theme hides a screen's body, Escape still leaves the screen, so nobody is
stranded. The same holds for the HUD's panels: hide one and Escape still
closes it.

The HUD's two screens are drawn as layers over the world, `hud` first and
`hud_top` over it, and the pause menu or settings over both. A theme can add
its own buttons and displays to either.

## Templates

`button`, `toggle`, `slider`, `dropdown`, `label`, `display`, `image`, `panel`
(which can `stack` its `children` in a row or column), `spacer`, and
`native:<widget>`.

## What a button can do (`action`)

| Action | Does |
|---|---|
| `start:quickstart` | Quick Start |
| `start:tutorial` | the tutorial |
| `open:singleplayer` | the Singleplayer screen |
| `open:load_world` | Load World: your saves |
| `open:campaigns` | the Campaigns screen |
| `open:multiplayer` | the Multiplayer screen |
| `open:lfg` | the "Looking for a Game" board |
| `open:map_editor` | the Map Editor |
| `open:mods` | the Mod Menu |
| `open:community` | the Community screen |
| `open:account` | the Account screen |
| `open:credits` | the Credits screen |
| `open:docs` | Pledges & Information: the README, licence, CLA, AI pledge and the rest |
| `open:settings` | Settings |
| `open:language` | the language picker |
| `open:achievements` | Achievements |
| `odstate:save`, `odstate:load` | save or load an `.odstate` |
| `theme:drawer` | the Menu style drawer |
| `back` | back to the main menu |
| `quit` | quit (not on the web) |

## Live text (`{key}` in any text)

| Key | Shows |
|---|---|
| `version` | the game's version |
| `settings.tab` | the open settings category |
| `loading.status`, `loading.percent`, `loading.tip` | what is being loaded, how far along it is, and a tip |
| `loading.world` | the world being opened |
| `world.date` | the date in the world |
| `account.nickname` | your nickname when signed in, otherwise nothing |
| `account.status` | Signed in / Signed out |
| `language` | the current language |
| `theme.name` | the current theme |
| `date` | today's date |

A misspelt key is left showing as `{key}`, so you can see it.

## When an element shows (`visible`)

`dev`, `signed_in`, `web`, `can_quit`. Put `!` in front of any of them to
negate it.

## Colours and sizes

- **Colours:** `#rrggbb` or `#rrggbbaa`. `accent` (or `accentAA`, with a hex
  alpha) is the player's accent colour from Settings.
- **Sizes:** points, `"50%"` of the parent, or `"auto"`.
- **High contrast and colour blindness:** the game's high-contrast and
  colour-blind settings apply on top of any theme.

## Right-to-left languages

In Arabic and Urdu a theme is laid out mirrored:
- a column on the left moves to the right;
- left-aligned text aligns right;
- a slide in from the left comes from the right;
- the splash hangs off the title's other end.

Parts that span the whole width, like all of Classic's, do not move. A theme
whose sides mean something can turn mirroring off with `"rtl": "keep"` in
`theme.json`. The editor never mirrors, so a drag to the right moves things
right.

## How the game's own parts look (`chrome`)

A theme restyles its own elements one by one, but the game's own parts (the
settings rows, the side panels, the ceasefire table) are drawn by the game.
`chrome` in `theme.json` changes how all of them look at once:

```json
"chrome": {
  "tint": "#2a4a70",
  "tintAmount": 0.4,
  "panelOpacity": 0.94,
  "textLift": 0.4,
  "textScale": 1.0
}
```

| Field | Does |
|---|---|
| `tint` | the hue dark surfaces lean toward |
| `tintAmount` | how far they lean, 0 to 1 (1 if only `tint` is given) |
| `panelOpacity` | the least opacity a dark panel can have, 0 to 1, so the map does not show through text |
| `textLift` | how far grey text moves toward white, 0 to 1; dim text stays dimmer than body text |
| `textScale` | every font size times this, 0.8 to 1.5, on top of the player's own text size |

Every field is optional, and a theme with no `chrome` leaves the game's
colours exactly as they are. The rules:

- Chrome only changes **neutral** colours. A war is still red and a country
  still its own colour.
- It applies only to the game's own parts, never to the world map behind them.
- A veil covering most of the window keeps its own opacity, so the world
  behind a panel stays visible.
- High contrast still applies on top.

`textScale` changes layout everywhere and some rows are tight, so check a
theme that uses it in every language you can.

## Animation (`anim`)

```json
"anim": {
  "enter": { "from": { "x": -40, "alpha": 0 }, "ms": 360, "ease": "out-cubic", "delay": 60 },
  "exit":  { "to": { "alpha": 0 }, "ms": 200 },
  "hover": { "to": { "scale": 1.03 }, "ms": 120 },
  "press": { "to": { "scale": 0.97 }, "ms": 60 },
  "idle":  { "to": { "scale": 1.02 }, "ms": 2400, "loop": true, "yoyo": true, "ease": "in-out-quad" }
}
```

- **Poses:** `x`, `y`, `scale`, `rotation` and `alpha`.
- **Directions:** `enter` animates *from* a pose to rest. The others animate
  *to* one.
- **Native parts:** these move and scale but do not fade, since the game draws
  them itself.
- **Reduced motion:** the player's reduced-motion setting turns all of it off.

## Checking a theme

`python3 tools/odmenu_check.py` resolves every installed theme. It warns when
a theme hides or removes something the tutorial points at.
