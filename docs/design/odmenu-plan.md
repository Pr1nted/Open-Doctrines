# Data-driven menus: `.odmenu` themes

The goal is to make every menu screen data, so a player can restyle and
rearrange them the way FancyMenu does for Minecraft. Themes are swapped from a
drawer on the main menu. The current look ships as `classic.odmenu`, and a
modernised one as `New Doctrine.odmenu`.

## What is data and what stays code

The menu code is about 33,000 lines of immediate-mode drawing. It handles
responsive layout, every language's text widths, touch, web, high contrast,
keyboard navigation, click-through guards and tutorial anchors. Rewriting all
of that into data would break most of it. So the split is the FancyMenu one:

- **Data, in the theme:** where every element is, its size, style and
  animation, whether it is shown, and any extra elements the theme adds
  (buttons, labels, images, panels, displays).
- **Code, named and offered to themes:**
  - **Actions** a button can run: `open:multiplayer`, `start:tutorial`,
    `quit`, `theme:drawer`, `url:...`.
  - **Displays** that read live values: `account.nickname`, `version`,
    `save.count`, and so on.
  - **Native widgets.** These are the complicated parts: the server list, the
    file browser, the mod list, the chat, the settings rows. A theme places
    and styles a native widget but does not reimplement it.

A theme can therefore move, hide, restyle and animate anything, and add new
buttons. It can never break a behaviour, because behaviour is not in the file.

## The format

An `.odmenu` is a zip, like `.odmap`, holding:

- `theme.json`: the theme's name, author, licence, `"format": 1`, and the base
  theme it inherits from.
- `screens/<screen>.json`: one file per screen.
- `assets/`: images, fonts and sounds the theme uses.

Each screen is a list of elements:

```json
{ "id": "main.multiplayer", "template": "button",
  "text": "Play Multiplayer", "action": "open:multiplayer",
  "anchor": "center", "x": 0, "y": 40, "w": 320, "h": 50,
  "style": "primary",
  "anim": { "enter": { "from": { "x": 140, "alpha": 0 }, "ms": 450, "ease": "out-cubic", "delay": 60 },
            "hover": { "to": { "scale": 1.04 }, "ms": 120 } } }
```

**Layout:**
- Anchored to a screen edge, corner or centre.
- Positions in points, which the existing UI scale multiplies.
- Optional percentages, a stack layout (vertical or horizontal, with a gap)
  and a safe-area inset.
- "fit-text": the existing rule that measures the widest translation and
  shrinks the text to fit.

**Inheritance:** a theme lists only what it changes. Everything else comes
from its `base` theme, ultimately `classic`. An old theme keeps working when a
new screen or element is added to the game.

**Styles:** named token sets for colour, border, corner radius, font, size and
padding (`primary`, `secondary`, `panel`, `title`, ...). The high-contrast and
colour-blind transforms still apply on top, because they work at the draw
calls.

**Text:** always through the translation system. A theme's own new strings are
translated too, from an optional `lang/<code>.json` in the theme.

## Templates offered to theme authors

- `button`
- `toggle`
- `slider`
- `dropdown`
- `label`
- `image`
- `panel`
- `display`: a label bound to a live value, such as
  `{account.nickname}`, `{version}`, `{online.players}` or `{date}`.
  A display can also be a button: "a button with your account name" is
  `template: button` with `text: "{account.nickname}"` and
  `action: open:account`.
- `spacer`
- `native:<widget>`: places one of the game's own widgets.

Displays read only from a fixed list of values. Under stream-safe mode they
show what the game itself would show, so a theme cannot put a hidden account
id on camera.

## Animation

Every element can animate on enter, exit, hover and press. A screen can also
animate between screens:

- **Properties:** x, y, scale, rotation, alpha and colour.
- **Easing:** linear, in, out and in-out curves, and spring.
- **Timing:** a delay, so a list can come in one item after another.
- **Loops:** idle animations such as a pulse or a bob.

As today, input is held until the enter animation finishes, so a click never
lands on a button that is still moving. Reduced motion (the existing
accessibility setting) turns animation off.

## The tutorial stays layout-agnostic

Tutorial steps point at named targets (`tab.army`, `view.air`, `panel.close`).
They never point at positions.

- Every element offers its id through `offerUiTarget` wherever its theme drew
  it.
- Every theme keeps the ids. A theme that hides an element still offers the
  name, at nothing. The tutorial already handles a missing target by drawing
  its pointer without an anchor.
- `tools/odmenu_check.py` checks that a theme does not drop an id that a
  tutorial `.oddlg` points at, and warns when it does.

## The theme drawer

Exactly one button is hard-coded: **Menu style**, above Tutorial on the main
menu. Every theme gets it, so no theme can strand a player. It slides out a
drawer that offers:

- The installed themes, each with a thumbnail. Click one to apply it at once
  and save the choice in `config.json`.
- **Import:** a file picker for `.odmenu`. The file is validated, then copied
  into `data/menus/`.
- **New:** copies the current theme under a new name and opens it in the
  in-game visual editor (Phase 2). Its files also live-reload, for anyone
  who prefers a text editor.
- **Delete:** for any theme except `classic`, with a confirmation.

A theme is data only. It has no scripts and no network access, and it can only
call actions from the list above. Importing one is therefore safe in the way
importing a map is safe.

## Decisions (agreed)

1. **In-game panels are fully data-driven too:** the side panel, ceasefire
   and treaty windows, the army screen, inline maps and the HUD bars. Their
   data-heavy parts (tables, lists, the map preview) are native widgets, but
   the theme owns their layout as it does for every menu.
2. **The visual editor ships in the first release.** "New" copies the
   current theme and opens it in the in-game editor:
   - drag and resize elements;
   - edit styles and animations in an inspector;
   - add elements from the templates;
   - preview, undo, and save to the `.odmenu`.
   Live reload of hand-edited files is kept for people who prefer a text
   editor.
3. **Themes may add buttons that run any listed action.** Opening a URL asks
   the player first. Themes stay data-only.

## Phases

1. **Engine.** In `src/menu/`, kept pure where possible so it can be
   unit-tested like `AirParts.h`:
   - the format, the loader with validation and inheritance, and a writer
     (the editor saves through it);
   - layout, the templates, styles, displays, actions and animation;
   - `offerUiTarget` for every element;
   - the theme manager.
2. **Drawer and visual editor:**
   - the hard-coded Menu style button;
   - the drawer: apply, import, new, delete;
   - the editor: select, drag, resize, inspector, add from template, undo,
     save;
   - `odmenu_check`.
3. **Classic, part 1.** Port the main menu, Singleplayer, Campaigns, Credits,
   Community and the pause menu. Each must screenshot-match today's version,
   which the screenshot tour checks.
4. **Classic, part 2.** Port Settings (all tabs), Multiplayer (hub, join,
   host, lobby, board), Account, Mods, the browsers and Achievements.
5. **Classic, part 3, in game.** Port the side panel, ceasefire and treaty
   windows, the army screen, the research and economy overlays, inline maps
   and the HUD bars.
6. **New Doctrine.** A modernised theme across all of the above. It needs
   readability work on settings, the side panels, ceasefire and inline maps.
