# Menu themes (`.odmenu`)

A theme decides how the menus look: where everything sits, its colours,
type and spacing, and how it moves. The design behind it is
`docs/design/odmenu-plan.md`. This page is the reference for writing one.

## Where themes live

- **Built-in themes** are in `data/menus/` and cannot be deleted. Classic is
  one, and every theme builds on it.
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
| `open:campaigns` | the Campaigns screen |
| `open:multiplayer` | the Multiplayer screen |
| `open:lfg` | the "Looking for a Game" board |
| `open:map_editor` | the Map Editor |
| `open:mods` | the Mod Menu |
| `open:community` | the Community screen |
| `open:account` | the Account screen |
| `open:credits` | the Credits screen |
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

## Checking a theme

`python3 tools/odmenu_check.py` resolves every installed theme. It warns when
a theme hides or removes something the tutorial points at.
