<!-- GENERATED FILE - do not edit by hand.
     Source: sdk/abi.json   Generator: tools/gen_abi_docs.py
     Regenerate with: python3 tools/gen_abi_docs.py -->

# Gearbox ABI Reference — v1.7

The complete wire contract between a mod and the host. Every SDK under
`sdk/` is a transcription of this; if an SDK disagrees with this page, the
SDK is wrong.

This page is generated from [`sdk/abi.json`](../sdk/abi.json), which
`tests/mod_abi_test.cpp` checks against the host's real capability table in
both directions. So the chain host → abi.json → this page is verified at
build time, not maintained by hand.

- **Imports** are functions the host provides and your mod calls.
- **Exports** are functions your mod provides and the host calls.
- Imports live in WASM modules named after the capability that grants them.
  You only receive imports for capabilities you declared in `MANIFEST.json`
  **and** the user granted. Importing anything else refuses the load.

Strings are `(ptr, len)` pairs of UTF-8 bytes in your linear memory. They
are **not** null-terminated. The host never keeps a pointer into your
memory after a call returns, and you must not keep one of the host's.

## Capability modules

| Module | Import namespace | Grants | Revocable | Status |
|---|---|---|---|---|
| `Core` | `gearbox:core` | Logging, environment introspection, abort, fuel budget | **no, always granted** | implemented |
| `GameState.Read` | `gearbox:gamestate.read` | Read the turn, countries, treasuries, provinces | yes | implemented |
| `UI` | `gearbox:ui` | Register panels and draw inside them | yes | implemented |
| `Assets` | `gearbox:assets` | Read your own data/ directory | yes | implemented |
| `GameProcess` | — | Turn lifecycle hooks. Grants exports, not imports. | yes | implemented |
| `GameState.Write` | `gearbox:gamestate.write` | Mutate the world. Implies GameState.Read. | yes | implemented |
| `Neural` | `gearbox:neural` | Observe AI features, rewards, modules, stances and version (observe-only: no import writes to the model) | yes | implemented |
| `Neural.Decide` | `gearbox:neural.decide` | Choose the AI's action for a country, in place of the built-in AI | yes | implemented |
| `Map` | `gearbox:map` | Province geometry and adjacency | yes | implemented |
| `Map.Write` | `gearbox:map.write` | Reshape the map while the game runs: morph a province, raise or sink terrain | yes | implemented |
| `Diplomacy` | `gearbox:diplomacy` | Read and propose diplomatic actions | yes | implemented |
| `Storage` | `gearbox:storage` | Persistent key-value store namespaced to your mod id | yes | implemented |
| `Audio` | `gearbox:audio` | Play and stop sounds from your own mod's assets | yes | implemented |
| `Net` | `gearbox:net` | Send and receive messages between copies of YOUR OWN mod | yes | implemented |
| `WasiStub` | `wasi_snapshot_preview1` | Minimal WASI shim so an interpreter-in-a-mod can boot. NOT a WASI implementation: no filesystem, deterministic randomness, no wall clock. | yes | implemented |
| `Military.Read` | `gearbox:military.read` | Read ships, armies by kind, fortifications and ports | yes | implemented |
| `Military.Write` | `gearbox:military.write` | Queue army and ship orders through the turn resolver | yes | implemented |
| `Research.Read` | `gearbox:research.read` | Read the technology tree, what each country has researched, and how many programmes it may run | yes | implemented |
| `Research.Write` | `gearbox:research.write` | Set research funding, and force how many research programmes a country may run | yes | implemented |
| `Politics.Read` | `gearbox:politics.read` | Read the political compass, policies, unrest, minorities, districts and what a country publishes | yes | implemented |
| `Politics.Write` | `gearbox:politics.write` | Enact and cancel policies, set district budgets and regional law, publish or withhold figures | yes | implemented |
| `Economy.Read` | `gearbox:economy.read` | Read income, expenses, what a country is worth, its population, industry and resources | yes | implemented |
| `Economy.Write` | `gearbox:economy.write` | Set province industry level | yes | implemented |
| `MapEditor` | `gearbox:mapeditor` | Read and write the open map editor project; inert outside the editor | yes | implemented |
| `Core.Protected` | `gearbox:core.protected` | Resident memory, executable size, and the installed mod list | yes | implemented |
| `Country` | `gearbox:country` | Declaring custom fields on countries, and reading and writing them | yes | implemented |
| `Scripts` | `gearbox:scripts` | Adding commands to the map script language | yes | implemented |
| `Render` | `gearbox:render` | Tinting provinces and labelling them on the map | yes | implemented |
| `Content` | `gearbox:content` | Adding doctrines, research nodes, troop and artillery types and district laws | yes | implemented |
| `Fog` | `gearbox:fog` | Read what a country can see and what it remembers under fog of war | yes | implemented |
| `Fog.Write` | `gearbox:fog.write` | Grant a country sight of places it could not otherwise see | yes | implemented |
| `Shaders` | `gearbox:shaders` | Apply the host's screen effects to the map or to your own panels | yes | implemented |

Requesting a module marked *not implemented* means the imports do not
exist, so your mod is **refused at load** with a diagnostic naming the
import. That is deliberate: running you without a capability you believe
you hold would be worse than refusing.

`GameProcess` grants no imports. It gates whether the host *calls* your
`mod_pre_turn` / `mod_post_turn` exports.

## Imports

### `gearbox:core`

Requires the **Core** capability. Always granted; cannot be revoked.

#### `log`

```wat
(import "gearbox:core" "log" (func $x (param i32 i32 i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `level` | `i32` | see [log_level](#enums) |
| `msg` | `i32` | pointer into your linear memory |
| `msg_len` | `i32` | byte length |

**Returns** nothing.

Write a line to the game log and the mod menu's log view. Messages longer than 2048 bytes are truncated. An out-of-bounds (ptr,len) is refused and logged as an error against your mod rather than read.

#### `env`

```wat
(import "gearbox:core" "env" (func $x (param i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `out` | `i32` | pointer into your linear memory |

**Returns** nothing.

Fill a gearbox_env_t. Write your own sizeof into out->size FIRST; the host writes at most that many bytes, so an older mod stays safe against a newer host. If size is 0 or larger than the host's struct, the host uses its own size.

#### `abort`

```wat
(import "gearbox:core" "abort" (func $x (param i32 i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `msg` | `i32` | pointer into your linear memory |
| `msg_len` | `i32` | byte length |

**Returns** nothing.

**Does not return.** The call traps out of your mod.

Unrecoverable error. Traps out of the current call, disables the mod, and shows the message to the user. Prefer returning an error from a hook where you can.

#### `fuel_budget`

```wat
(import "gearbox:core" "fuel_budget" (func $x (result i64)))
```

**Returns** `i64`.

The instruction budget for the current hook, or 0xFFFFFFFFFFFFFFFF when unmetered. This is the LIMIT, not a live countdown: it does not decrease as you run. Use it to size your work up front and count your own iterations.

### `gearbox:gamestate.read`

Requires the **GameState.Read** capability.

#### `turn_number`

```wat
(import "gearbox:gamestate.read" "turn_number" (func $x (result i32)))
```

**Returns** `i32`.

The current turn. 0 when no world is loaded.

#### `country_count`

```wat
(import "gearbox:gamestate.read" "country_count" (func $x (result i32)))
```

**Returns** `i32`.

How many countries exist. 0 when no world is loaded. Rebel factions are not included.

#### `country_at`

```wat
(import "gearbox:gamestate.read" "country_at" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `index` | `i32` | — |

**Returns** `i32` — opaque country handle.

The country at index in [0, country_count). Returns GEARBOX_INVALID (0xFFFFFFFF) if out of range. Ordering is stable within a turn but not across turns.

#### `country_name`

```wat
(import "gearbox:gamestate.read" "country_name" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | opaque country handle |
| `buf` | `i32` | pointer into your linear memory |
| `cap` | `i32` | byte length |

**Returns** `i32` — byte length.

Two-call sizing. Writes at most cap bytes of UTF-8 and returns the FULL length. Call with cap 0 to size, then again to fill. A return greater than cap means truncation, not failure. Returns 0 for an unknown country.

#### `country_treasury`

```wat
(import "gearbox:gamestate.read" "country_treasury" (func $x (param i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | opaque country handle |

**Returns** `f64`.

Treasury balance. 0 for an unknown country.

#### `country_province_count`

```wat
(import "gearbox:gamestate.read" "country_province_count" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | opaque country handle |

**Returns** `i32`.

How many provinces the country owns. 0 for an unknown country.

#### `province_population`

```wat
(import "gearbox:gamestate.read" "province_population" (func $x (param i32) (result i64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | opaque province handle |

**Returns** `i64`.

Population of a province. 0 for an unknown province.

#### `province_owner`

```wat
(import "gearbox:gamestate.read" "province_owner" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | opaque province handle |

**Returns** `i32` — opaque country handle.

Owning country, or GEARBOX_INVALID if unowned or unknown.

#### `province_monument`

```wat
(import "gearbox:gamestate.read" "province_monument" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |

**Returns** `i32` — see [monument_kind](#enums).

Which monument stands in a province, as a monument_kind, or -1 for none. One per province is the rule. A map script gets the key instead (province.<id>.monument), because a script is text.

#### `province_monument_level`

```wat
(import "gearbox:gamestate.read" "province_monument_level" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |

**Returns** `i32`.

The level of the monument in a province, 1 upwards, or 0 when there is none.

#### `province_monument_active`

```wat
(import "gearbox:gamestate.read" "province_monument_active" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |

**Returns** `i32`.

1 when the monument is switched on and so taking one of the country's paid slots, 0 when it is off or absent. An inactive monument has no effect at all.

#### `country_exists`

```wat
(import "gearbox:gamestate.read" "country_exists" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | opaque country handle |

**Returns** `i32` — 0 or 1.

Whether a country id names a country that exists. A mod holding an id from its own storage, a save, or a previous turn has no other way to ask before using it -- a country can be annexed between turns, and every other accessor answers 0 or an empty string for a dead id, which is indistinguishable from a live country with nothing in it.

#### `province_exists`

```wat
(import "gearbox:gamestate.read" "province_exists" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | opaque province handle |

**Returns** `i32` — 0 or 1.

Whether a province id names a province that exists. Same reason as country_exists: a stored id needs a validity check that is not 'iterate every province and compare'.

### `gearbox:ui`

Requires the **UI** capability.

#### `panel_register`

```wat
(import "gearbox:ui" "panel_register" (func $x (param i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `title` | `i32` | pointer into your linear memory |
| `title_len` | `i32` | byte length |
| `min_w` | `i32` | — |
| `min_h` | `i32` | — |

**Returns** `i32` — opaque panel handle.

Register a panel and return its handle. Returns 0 (invalid) when headless or when you already hold 8 panels. NOT when UI is revoked: a module that imports gearbox:ui is refused at instantiation, so a mod whose UI the user revoked does not load at all and this never runs. Titles are truncated to 64 bytes. Call this from mod_load, not from your draw hook.

#### `draw_rect`

```wat
(import "gearbox:ui" "draw_rect" (func $x (param i32 i32 i32 i32 i32 i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `panel` | `i32` | opaque panel handle |
| `x` | `i32` | — |
| `y` | `i32` | — |
| `w` | `i32` | — |
| `h` | `i32` | — |
| `rgba` | `i32` | `0xRRGGBBAA` |

**Returns** nothing.

Filled rectangle in panel-relative coordinates. Colour is 0xRRGGBBAA. Coordinates outside the panel are clipped by the host; they cannot escape it.

#### `draw_text`

```wat
(import "gearbox:ui" "draw_text" (func $x (param i32 i32 i32 i32 i32 i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `panel` | `i32` | opaque panel handle |
| `x` | `i32` | — |
| `y` | `i32` | — |
| `rgba` | `i32` | `0xRRGGBBAA` |
| `text` | `i32` | pointer into your linear memory |
| `text_len` | `i32` | byte length |

**Returns** nothing.

UTF-8 text in panel-relative coordinates. Truncated to 512 bytes per call.

#### `button`

```wat
(import "gearbox:ui" "button" (func $x (param i32 i32 i32 i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `panel` | `i32` | opaque panel handle |
| `x` | `i32` | — |
| `y` | `i32` | — |
| `w` | `i32` | — |
| `h` | `i32` | — |
| `label` | `i32` | pointer into your linear memory |
| `label_len` | `i32` | byte length |

**Returns** `i32` — 0 or 1.

Immediate-mode button: draws it and returns 1 on the frame it is clicked. One click activates one button -- the host consumes it, so overlapping rects do not all fire. Label truncated to 64 bytes.

#### `draw_line`

```wat
(import "gearbox:ui" "draw_line" (func $x (param i32 i32 i32 i32 i32 f64 i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `panel` | `i32` | opaque panel handle |
| `x1` | `i32` | — |
| `y1` | `i32` | — |
| `x2` | `i32` | — |
| `y2` | `i32` | — |
| `thickness` | `f64` | — |
| `rgba` | `i32` | — |

**Returns** nothing.

Queue a line from (x1,y1) to (x2,y2) in panel-relative pixels. Thickness is clamped to 0.25..64. Clipped to your panel like every other command.

#### `draw_circle`

```wat
(import "gearbox:ui" "draw_circle" (func $x (param i32 i32 i32 f64 i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `panel` | `i32` | opaque panel handle |
| `cx` | `i32` | — |
| `cy` | `i32` | — |
| `radius` | `f64` | — |
| `rgba` | `i32` | — |

**Returns** nothing.

Queue a filled circle centred at (cx,cy), panel-relative. Radius is clamped to 0..4096.

#### `draw_image`

```wat
(import "gearbox:ui" "draw_image" (func $x (param i32 i32 i32 i32 i32 i32 i32 i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `panel` | `i32` | opaque panel handle |
| `x` | `i32` | — |
| `y` | `i32` | — |
| `w` | `i32` | — |
| `h` | `i32` | — |
| `name` | `i32` | pointer into your linear memory |
| `name_len` | `i32` | byte length |
| `tint` | `i32` | — |

**Returns** nothing.

Queue an image from YOUR OWN package -- `name` is a path inside your .odmod, resolved exactly as gearbox:assets/read resolves it, so you cannot name a file on disk, a game asset, or another mod's art. Pass w or h as 0 to use the image's own size. tint 0xFFFFFFFF draws it unmodified. Decoded once and cached; a name that fails to decode draws nothing and does not retry. PNG, JPG, BMP, TGA and GIF are recognised by extension. This is the call that makes a real reskin possible.

#### `draw_text_sized`

```wat
(import "gearbox:ui" "draw_text_sized" (func $x (param i32 i32 i32 i32 i32 i32 i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `panel` | `i32` | opaque panel handle |
| `x` | `i32` | — |
| `y` | `i32` | — |
| `size` | `i32` | — |
| `rgba` | `i32` | — |
| `text` | `i32` | pointer into your linear memory |
| `text_len` | `i32` | byte length |

**Returns** nothing.

Like draw_text but with a type size, clamped to 6..96. draw_text remains 14pt, unchanged, so v1.0 mods look exactly as they did.

#### `measure_text`

```wat
(import "gearbox:ui" "measure_text" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `text` | `i32` | pointer into your linear memory |
| `text_len` | `i32` | byte length |
| `size` | `i32` | — |

**Returns** `i32`.

Width in pixels of `text` at `size`, measured with the font the game will actually draw. Centring, right-alignment and wrapping all need this before the text is queued.

#### `panel_width`

```wat
(import "gearbox:ui" "panel_width" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `panel` | `i32` | opaque panel handle |

**Returns** `i32`.

The width the host assigned your panel this frame, in pixels. Lay out against this rather than against min_w -- the host may have given you more.

#### `panel_height`

```wat
(import "gearbox:ui" "panel_height" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `panel` | `i32` | opaque panel handle |

**Returns** `i32`.

The height the host assigned your panel this frame, in pixels.

#### `panel_set_visible`

```wat
(import "gearbox:ui" "panel_set_visible" (func $x (param i32 i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `panel` | `i32` | opaque panel handle |
| `visible` | `i32` | 0 or 1 |

**Returns** nothing.

Show or hide one of your panels. A hidden panel is not drawn and receives no input, but keeps its handle and its registration.

#### `mouse_x`

```wat
(import "gearbox:ui" "mouse_x" (func $x (param i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `panel` | `i32` | opaque panel handle |

**Returns** `f64`.

Cursor X, panel-relative, or 0 when the cursor is not over your panel. You cannot observe the pointer outside your own box.

#### `mouse_y`

```wat
(import "gearbox:ui" "mouse_y" (func $x (param i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `panel` | `i32` | opaque panel handle |

**Returns** `f64`.

Cursor Y, panel-relative, or 0 when the cursor is not over your panel.

#### `mouse_inside`

```wat
(import "gearbox:ui" "mouse_inside" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `panel` | `i32` | opaque panel handle |

**Returns** `i32` — 0 or 1.

Whether the cursor is over your panel this frame.

#### `theme_accent`

```wat
(import "gearbox:ui" "theme_accent" (func $x (result i32)))
```

**Returns** `i32`.

The PLAYER's accent colour as 0x00RRGGBB -- not another mod's override. Build your palette around this and you harmonise with what they chose.

#### `set_theme_accent`

```wat
(import "gearbox:ui" "set_theme_accent" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `rgb` | `i32` | — |

**Returns** `i32` — 0 or 1.

Restyle the whole interface. The accent is read at over a hundred sites -- every heading, highlight, selection and button -- so this is the cheapest full reskin there is. It is NOT persisted: the game's settings file keeps the player's own colour, and the override is dropped the moment no mod is running, so it cannot outlive uninstalling you.

### `gearbox:assets`

Requires the **Assets** capability.

#### `size`

```wat
(import "gearbox:assets" "size" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `name` | `i32` | pointer into your linear memory |
| `name_len` | `i32` | byte length |

**Returns** `i32` — byte length.

Byte size of one of your own data/ files, or 0 if there is no such asset. Names are relative to data/ and use '/' separators: data/flags/fr.png is "flags/fr.png".

#### `read`

```wat
(import "gearbox:assets" "read" (func $x (param i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `name` | `i32` | pointer into your linear memory |
| `name_len` | `i32` | byte length |
| `buf` | `i32` | pointer into your linear memory |
| `cap` | `i32` | byte length |

**Returns** `i32` — byte length.

Two-call sizing, like country_name. Writes at most cap bytes and returns the asset's full size. The name is looked up in your package's entry list, never resolved as a filesystem path.

### `gearbox:audio`

Requires the **Audio** capability.

#### `play`

```wat
(import "gearbox:audio" "play" (func $x (param i32 i32 f32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `path` | `i32` | pointer into your linear memory |
| `path_len` | `i32` | byte length |
| `volume` | `f32` | — |

**Returns** `i32`.

Play a sound from your own mod's assets. `path` is relative to your mod root; a path outside it is refused rather than resolved. Volume is 0..1 and is multiplied by the player's own effects setting, so a mod cannot be louder than they allowed. Returns a handle, or 0 if it could not be played.

#### `stop`

```wat
(import "gearbox:audio" "stop" (func $x (param i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `handle` | `i32` | — |

**Returns** nothing.

Stop a sound this mod started. A handle belonging to another mod, or one that already finished, does nothing.

#### `set_volume`

```wat
(import "gearbox:audio" "set_volume" (func $x (param i32 f32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `handle` | `i32` | — |
| `volume` | `f32` | — |

**Returns** nothing.

Change the volume of a playing sound, 0..1, again scaled by the player's setting.

#### `is_playing`

```wat
(import "gearbox:audio" "is_playing" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `handle` | `i32` | — |

**Returns** `i32` — 0 or 1.

Whether that handle is still making sound.

### `gearbox:net`

Requires the **Net** capability.

#### `send`

```wat
(import "gearbox:net" "send" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `peer` | `i32` | — |
| `data` | `i32` | pointer into your linear memory |
| `data_len` | `i32` | byte length |

**Returns** `i32` — 0 or 1.

Send a message to the same mod running on another peer. `peer` is a peer id -- the value `recv` reported in `from_peer` -- and -1 broadcasts to every other peer, the host included. There is no fixed id for the host: a host that plays holds an ordinary seat, and a dedicated one holds none. The host stamps your mod id on the message, so you cannot send as another mod, and it never carries game traffic: orders, deltas and chat do not travel here. Messages larger than 8192 bytes are refused. Returns 0 if this is not a network game, or the message was too large.

#### `recv`

```wat
(import "gearbox:net" "recv" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `out` | `i32` | pointer into your linear memory |
| `out_len` | `i32` | byte length |
| `from_peer` | `i32` | pointer into your linear memory |

**Returns** `i32` — byte length.

Take the next message addressed to this mod, writing it into `out` and the sender's peer id into `from_peer`. Returns the number of bytes written, or 0 when the queue is empty. A message longer than `out_len` is truncated rather than dropped, so a small buffer loses data instead of stalling the queue.

#### `peer_count`

```wat
(import "gearbox:net" "peer_count" (func $x (result i32)))
```

**Returns** `i32`.

How many players this session has, a playing host included. 0 when this is not a network game, which is how a mod tells the difference. Spectators are not counted.

#### `self_peer`

```wat
(import "gearbox:net" "self_peer" (func $x (result i32)))
```

**Returns** `i32`.

This machine's own peer id. 0 means this is not a network game, or this is a dedicated host holding no seat -- a host that plays has an ordinary peer id like anyone else, so do not use this to tell host from client. `is_host` is that question.

#### `is_host`

```wat
(import "gearbox:net" "is_host" (func $x (result i32)))
```

**Returns** `i32` — 0 or 1.

Whether this copy is the authoritative one. A mod that computes anything the game depends on must do it here and send the result, not compute it separately on each machine.

#### `peer_at`

```wat
(import "gearbox:net" "peer_at" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `index` | `i32` | — |

**Returns** `i32`.

The peer id at `index` in 0..peer_count-1, or 0xFFFFFFFF past the end. This is the id net/send takes.

#### `peer_name`

```wat
(import "gearbox:net" "peer_name" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `index` | `i32` | — |
| `buf` | `i32` | pointer into your linear memory |
| `cap` | `i32` | byte length |

**Returns** `i32` — byte length.

That peer's display name -- deliberately NOT their account id or issuer. A mod has no business correlating players across sessions. Two-call sizing: call with cap 0 to learn the length, allocate, call again. Returns the full length either way; the copy is truncated to cap.

#### `max_message_bytes`

```wat
(import "gearbox:net" "max_message_bytes" (func $x (result i32)))
```

**Returns** `i32`.

The largest payload net/send will accept. Chunk against this rather than discovering the limit by having a message dropped.

### `gearbox:fog`

Requires the **Fog** capability.

#### `fog_enabled`

```wat
(import "gearbox:fog" "fog_enabled" (func $x (result i32)))
```

**Returns** `i32`.

Whether this world was created with fog of war. 0 in a world without it, where every lookup below answers as though everything were visible.

#### `fog_country_sees`

```wat
(import "gearbox:fog" "fog_country_sees" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | opaque country handle |

**Returns** `i32`.

Whether this country has a fog of its own. 0 for the spectator, for an unknown country, and in a world without fog.

#### `fog_province_visible`

```wat
(import "gearbox:fog" "fog_province_visible" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | opaque country handle |
| `province` | `i32` | opaque province handle |

**Returns** `i32`.

Whether the country can see the province THIS turn -- not whether it remembers it. 1 for every province in a world without fog.

#### `fog_province_seen_turn`

```wat
(import "gearbox:fog" "fog_province_seen_turn" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | opaque country handle |
| `province` | `i32` | opaque province handle |

**Returns** `i32`.

The turn the country last saw the province, or -1 if it never has. A province it can see right now returns the current turn.

#### `fog_known_owner`

```wat
(import "gearbox:fog" "fog_known_owner" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | opaque country handle |
| `province` | `i32` | opaque province handle |

**Returns** `i32`.

Who the country BELIEVES owns the province, which is the real owner only while it can see it. A province never seen keeps the owner it had on the starting map, because the atlas is public. GEARBOX_INVALID if unknown.

#### `fog_point_visible`

```wat
(import "gearbox:fog" "fog_point_visible" (func $x (param i32 f64 f64) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | opaque country handle |
| `x` | `f64` | — |
| `y` | `f64` | — |

**Returns** `i32`.

Whether a point in map pixels falls inside any of the country's sight. The map wraps east-west and so does this.

#### `fog_ship_visible`

```wat
(import "gearbox:fog" "fog_ship_visible" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | opaque country handle |
| `ship` | `i32` | — |

**Returns** `i32`.

Whether the country can see that ship this turn.

#### `fog_intel_garrison`

```wat
(import "gearbox:fog" "fog_intel_garrison" (func $x (param i32 i32) (result i64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | opaque country handle |
| `province` | `i32` | opaque province handle |

**Returns** `i64`.

Troops the country last saw in the province, all flags counted. 0 if it has never seen it. This is memory, not truth: it is what was there then.

#### `fog_intel_population`

```wat
(import "gearbox:fog" "fog_intel_population" (func $x (param i32 i32) (result i64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | opaque country handle |
| `province` | `i32` | opaque province handle |

**Returns** `i64`.

Population the country last saw in the province, or 0 if never seen.

#### `fog_intel_industry`

```wat
(import "gearbox:fog" "fog_intel_industry" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | opaque country handle |
| `province` | `i32` | opaque province handle |

**Returns** `i32`.

Industry level the country last saw in the province, or 0 if never seen.

#### `fog_intel_fort`

```wat
(import "gearbox:fog" "fog_intel_fort" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | opaque country handle |
| `province` | `i32` | opaque province handle |

**Returns** `i32`.

Fortification level the country last saw, or 0 if never seen.

#### `fog_intel_port`

```wat
(import "gearbox:fog" "fog_intel_port" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | opaque country handle |
| `province` | `i32` | opaque province handle |

**Returns** `i32`.

Port level the country last saw, or 0 if never seen.

#### `fog_grant_count`

```wat
(import "gearbox:fog" "fog_grant_count" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | opaque country handle |

**Returns** `i32`.

How many sight grants the country currently holds, from every mod and script together. 0 if none.

### `gearbox:fog.write`

Requires the **Fog.Write** capability.

#### `fog_add_sight`

```wat
(import "gearbox:fog.write" "fog_add_sight" (func $x (param i32 f64 f64 f64) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | opaque country handle |
| `x` | `f64` | — |
| `y` | `f64` | — |
| `radius` | `f64` | — |

**Returns** `i32`.

Give the country a standing sight circle at a point in map pixels. It is folded in every time the fog is recomputed, saved with the world and survives a reload, so it is a watchpost rather than a one-turn reveal. Radius is clamped to something sane. 0 if the country or radius is bad.

#### `fog_reveal_province`

```wat
(import "gearbox:fog.write" "fog_reveal_province" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | opaque country handle |
| `province` | `i32` | opaque province handle |

**Returns** `i32`.

Give the country standing sight of one province, on the same terms as fog_add_sight. Revealing a province it can already see is harmless.

#### `fog_clear_grants`

```wat
(import "gearbox:fog.write" "fog_clear_grants" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | opaque country handle |

**Returns** `i32`.

Drop every sight grant the country holds, from every mod and script. Returns how many were removed. The fog returns to what the rules give it on the next recompute.

### `wasi_snapshot_preview1`

Requires the **WasiStub** capability.

#### `fd_write`

```wat
(import "wasi_snapshot_preview1" "fd_write" (func $x (param i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `fd` | `i32` | — |
| `iovs` | `i32` | — |
| `iovs_len` | `i32` | — |
| `nwritten` | `i32` | — |

**Returns** `i32`.

Writes to fd 1 or 2 only, and the bytes go to the mod log where the user can see them. Any other fd returns EBADF. This is how print() in an interpreted mod reaches you.

#### `proc_exit`

```wat
(import "wasi_snapshot_preview1" "proc_exit" (func $x (param i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `code` | `i32` | — |

**Returns** nothing.

Traps the mod. A runtime calling exit() must not return into code that believes the process is gone.

#### `random_get`

```wat
(import "wasi_snapshot_preview1" "random_get" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `buf` | `i32` | — |
| `buf_len` | `i32` | — |

**Returns** `i32`.

DETERMINISTIC pseudo-random bytes, seeded from your mod id -- not OS entropy. Real entropy is a machine fingerprint and would make self-play and save replay irreproducible. Two mods get different streams; one mod gets the same stream every run. Do not use for anything security-relevant.

#### `clock_time_get`

```wat
(import "wasi_snapshot_preview1" "clock_time_get" (func $x (param i32 i64 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `clock_id` | `i32` | — |
| `precision` | `i64` | — |
| `time` | `i32` | — |

**Returns** `i32`.

Returns the turn number expressed as nanoseconds, not the wall clock. Monotonic and coarse. A mod cannot learn the real date, the timezone, or how long anything took -- all of which are fingerprints.

#### `environ_sizes_get`

```wat
(import "wasi_snapshot_preview1" "environ_sizes_get" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `count` | `i32` | — |
| `buf_size` | `i32` | — |

**Returns** `i32`.

Always reports zero variables. There is no environment.

#### `environ_get`

```wat
(import "wasi_snapshot_preview1" "environ_get" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `environ` | `i32` | — |
| `buf` | `i32` | — |

**Returns** `i32`.

No-op; there is no environment to write.

#### `args_sizes_get`

```wat
(import "wasi_snapshot_preview1" "args_sizes_get" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `count` | `i32` | — |
| `buf_size` | `i32` | — |

**Returns** `i32`.

Always reports zero arguments. Reports success rather than failing, because runtimes commonly abort at startup if argv cannot be read.

#### `args_get`

```wat
(import "wasi_snapshot_preview1" "args_get" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `argv` | `i32` | — |
| `buf` | `i32` | — |

**Returns** `i32`.

No-op; there are no arguments.

#### `fd_close`

```wat
(import "wasi_snapshot_preview1" "fd_close" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `fd` | `i32` | — |

**Returns** `i32`.

EBADF. There are no real descriptors.

#### `fd_fdstat_get`

```wat
(import "wasi_snapshot_preview1" "fd_fdstat_get" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `fd` | `i32` | — |
| `stat` | `i32` | — |

**Returns** `i32`.

ENOTCAPABLE.

#### `fd_prestat_get`

```wat
(import "wasi_snapshot_preview1" "fd_prestat_get" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `fd` | `i32` | — |
| `prestat` | `i32` | — |

**Returns** `i32`.

ENOTCAPABLE. No preopened directories, so no filesystem root exists to walk.

#### `fd_prestat_dir_name`

```wat
(import "wasi_snapshot_preview1" "fd_prestat_dir_name" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `fd` | `i32` | — |
| `path` | `i32` | — |
| `path_len` | `i32` | — |

**Returns** `i32`.

ENOTCAPABLE.

#### `fd_read`

```wat
(import "wasi_snapshot_preview1" "fd_read" (func $x (param i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `fd` | `i32` | — |
| `iovs` | `i32` | — |
| `iovs_len` | `i32` | — |
| `nread` | `i32` | — |

**Returns** `i32`.

ENOTCAPABLE. There is no stdin and no file to read.

#### `fd_seek`

```wat
(import "wasi_snapshot_preview1" "fd_seek" (func $x (param i32 i64 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `fd` | `i32` | — |
| `offset` | `i64` | — |
| `whence` | `i32` | — |
| `newoffset` | `i32` | — |

**Returns** `i32`.

EBADF.

#### `path_open`

```wat
(import "wasi_snapshot_preview1" "path_open" (func $x (param i32 i32 i32 i32 i32 i64 i64 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `dirfd` | `i32` | — |
| `dirflags` | `i32` | — |
| `path` | `i32` | — |
| `path_len` | `i32` | — |
| `oflags` | `i32` | — |
| `fs_rights_base` | `i64` | — |
| `fs_rights_inheriting` | `i64` | — |
| `fdflags` | `i32` | — |
| `fd` | `i32` | — |

**Returns** `i32`.

ENOTCAPABLE, always. Opening a file is refused rather than stubbed -- this is the single import that would turn the shim into the hole the sandbox exists to prevent.

#### `clock_res_get`

```wat
(import "wasi_snapshot_preview1" "clock_res_get" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `id` | `i32` | — |
| `out` | `i32` | — |

**Returns** `i32`.

Reports a fixed, coarse resolution matching clock_time_get's one-tick-per-turn granularity. Claiming anything finer would be a lie a runtime might act on.

#### `sched_yield`

```wat
(import "wasi_snapshot_preview1" "sched_yield" (func $x (result i32)))
```

**Returns** `i32`.

Succeeds and does nothing. A mod is single-threaded; there is nothing to yield to.

#### `fd_advise`

```wat
(import "wasi_snapshot_preview1" "fd_advise" (func $x (param i32 i64 i64 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `fd` | `i32` | — |
| `offset` | `i64` | — |
| `len` | `i64` | — |
| `advice` | `i32` | — |

**Returns** `i32`.

Refused (EBADF). There is no filesystem.

#### `fd_allocate`

```wat
(import "wasi_snapshot_preview1" "fd_allocate" (func $x (param i32 i64 i64) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `fd` | `i32` | — |
| `offset` | `i64` | — |
| `len` | `i64` | — |

**Returns** `i32`.

Refused (EBADF). There is no filesystem.

#### `fd_datasync`

```wat
(import "wasi_snapshot_preview1" "fd_datasync" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `fd` | `i32` | — |

**Returns** `i32`.

Refused (EBADF). There is no filesystem.

#### `fd_sync`

```wat
(import "wasi_snapshot_preview1" "fd_sync" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `fd` | `i32` | — |

**Returns** `i32`.

Refused (EBADF). There is no filesystem.

#### `fd_fdstat_set_flags`

```wat
(import "wasi_snapshot_preview1" "fd_fdstat_set_flags" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `fd` | `i32` | — |
| `flags` | `i32` | — |

**Returns** `i32`.

Refused (EBADF). There is no filesystem.

#### `fd_filestat_get`

```wat
(import "wasi_snapshot_preview1" "fd_filestat_get" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `fd` | `i32` | — |
| `out` | `i32` | — |

**Returns** `i32`.

Refused (EBADF). File metadata would describe a filesystem the mod cannot reach.

#### `fd_tell`

```wat
(import "wasi_snapshot_preview1" "fd_tell" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `fd` | `i32` | — |
| `out` | `i32` | — |

**Returns** `i32`.

Refused (EBADF). There is no filesystem.

#### `fd_renumber`

```wat
(import "wasi_snapshot_preview1" "fd_renumber" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `from` | `i32` | — |
| `to` | `i32` | — |

**Returns** `i32`.

Refused (EBADF). There are no descriptors to renumber.

#### `fd_filestat_set_size`

```wat
(import "wasi_snapshot_preview1" "fd_filestat_set_size" (func $x (param i32 i64) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `fd` | `i32` | — |
| `size` | `i64` | — |

**Returns** `i32`.

Refused (EBADF). There is no filesystem.

#### `fd_filestat_set_times`

```wat
(import "wasi_snapshot_preview1" "fd_filestat_set_times" (func $x (param i32 i64 i64 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `fd` | `i32` | — |
| `atim` | `i64` | — |
| `mtim` | `i64` | — |
| `fst_flags` | `i32` | — |

**Returns** `i32`.

Refused (EBADF). There is no filesystem.

#### `fd_pread`

```wat
(import "wasi_snapshot_preview1" "fd_pread" (func $x (param i32 i32 i32 i64 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `fd` | `i32` | — |
| `iovs` | `i32` | — |
| `iovs_len` | `i32` | — |
| `offset` | `i64` | — |
| `nread` | `i32` | — |

**Returns** `i32`.

Refused (EBADF). Reading is not provided; assets come from the Assets module instead.

#### `fd_pwrite`

```wat
(import "wasi_snapshot_preview1" "fd_pwrite" (func $x (param i32 i32 i32 i64 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `fd` | `i32` | — |
| `iovs` | `i32` | — |
| `iovs_len` | `i32` | — |
| `offset` | `i64` | — |
| `nwritten` | `i32` | — |

**Returns** `i32`.

Refused (EBADF). A mod cannot write files; use the host log.

#### `fd_readdir`

```wat
(import "wasi_snapshot_preview1" "fd_readdir" (func $x (param i32 i32 i32 i64 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `fd` | `i32` | — |
| `buf` | `i32` | — |
| `buf_len` | `i32` | — |
| `cookie` | `i64` | — |
| `bufused` | `i32` | — |

**Returns** `i32`.

Refused (EBADF). Listing a directory would reveal a filesystem the sandbox denies.

#### `path_create_directory`

```wat
(import "wasi_snapshot_preview1" "path_create_directory" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `fd` | `i32` | — |
| `path` | `i32` | — |
| `path_len` | `i32` | — |

**Returns** `i32`.

Refused (ENOTCAPABLE). There is no filesystem, by design.

#### `path_remove_directory`

```wat
(import "wasi_snapshot_preview1" "path_remove_directory" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `fd` | `i32` | — |
| `path` | `i32` | — |
| `path_len` | `i32` | — |

**Returns** `i32`.

Refused (ENOTCAPABLE). There is no filesystem, by design.

#### `path_unlink_file`

```wat
(import "wasi_snapshot_preview1" "path_unlink_file" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `fd` | `i32` | — |
| `path` | `i32` | — |
| `path_len` | `i32` | — |

**Returns** `i32`.

Refused (ENOTCAPABLE). There is no filesystem, by design.

#### `path_filestat_get`

```wat
(import "wasi_snapshot_preview1" "path_filestat_get" (func $x (param i32 i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `fd` | `i32` | — |
| `flags` | `i32` | — |
| `path` | `i32` | — |
| `path_len` | `i32` | — |
| `out` | `i32` | — |

**Returns** `i32`.

Refused (ENOTCAPABLE). Answering would tell a mod whether a path exists on your machine.

#### `path_symlink`

```wat
(import "wasi_snapshot_preview1" "path_symlink" (func $x (param i32 i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `old_path` | `i32` | — |
| `old_path_len` | `i32` | — |
| `fd` | `i32` | — |
| `new_path` | `i32` | — |
| `new_path_len` | `i32` | — |

**Returns** `i32`.

Refused (ENOTCAPABLE). There is no filesystem, by design.

#### `path_readlink`

```wat
(import "wasi_snapshot_preview1" "path_readlink" (func $x (param i32 i32 i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `fd` | `i32` | — |
| `path` | `i32` | — |
| `path_len` | `i32` | — |
| `buf` | `i32` | — |
| `buf_len` | `i32` | — |
| `bufused` | `i32` | — |

**Returns** `i32`.

Refused (ENOTCAPABLE). There is no filesystem, by design.

#### `path_rename`

```wat
(import "wasi_snapshot_preview1" "path_rename" (func $x (param i32 i32 i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `fd` | `i32` | — |
| `old_path` | `i32` | — |
| `old_path_len` | `i32` | — |
| `new_fd` | `i32` | — |
| `new_path` | `i32` | — |
| `new_path_len` | `i32` | — |

**Returns** `i32`.

Refused (ENOTCAPABLE). There is no filesystem, by design.

#### `path_link`

```wat
(import "wasi_snapshot_preview1" "path_link" (func $x (param i32 i32 i32 i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `old_fd` | `i32` | — |
| `old_flags` | `i32` | — |
| `old_path` | `i32` | — |
| `old_path_len` | `i32` | — |
| `new_fd` | `i32` | — |
| `new_path` | `i32` | — |
| `new_path_len` | `i32` | — |

**Returns** `i32`.

Refused (ENOTCAPABLE). There is no filesystem, by design.

#### `path_filestat_set_times`

```wat
(import "wasi_snapshot_preview1" "path_filestat_set_times" (func $x (param i32 i32 i32 i32 i64 i64 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `fd` | `i32` | — |
| `flags` | `i32` | — |
| `path` | `i32` | — |
| `path_len` | `i32` | — |
| `atim` | `i64` | — |
| `mtim` | `i64` | — |
| `fst_flags` | `i32` | — |

**Returns** `i32`.

Refused (ENOTCAPABLE). There is no filesystem, by design.

#### `poll_oneoff`

```wat
(import "wasi_snapshot_preview1" "poll_oneoff" (func $x (param i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `in` | `i32` | — |
| `out` | `i32` | — |
| `nsubscriptions` | `i32` | — |
| `nevents` | `i32` | — |

**Returns** `i32`.

Refused (ENOTCAPABLE). There is nothing to poll: no files, no sockets, no timers a mod may wait on.

#### `sock_accept`

```wat
(import "wasi_snapshot_preview1" "sock_accept" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `fd` | `i32` | — |
| `flags` | `i32` | — |
| `out_fd` | `i32` | — |

**Returns** `i32`.

Refused (ENOTCAPABLE). A mod has no network access, which is much of the point of the sandbox.

#### `sock_recv`

```wat
(import "wasi_snapshot_preview1" "sock_recv" (func $x (param i32 i32 i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `fd` | `i32` | — |
| `ri_data` | `i32` | — |
| `ri_data_len` | `i32` | — |
| `ri_flags` | `i32` | — |
| `ro_datalen` | `i32` | — |
| `ro_flags` | `i32` | — |

**Returns** `i32`.

Refused (ENOTCAPABLE). A mod has no network access.

#### `sock_send`

```wat
(import "wasi_snapshot_preview1" "sock_send" (func $x (param i32 i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `fd` | `i32` | — |
| `si_data` | `i32` | — |
| `si_data_len` | `i32` | — |
| `si_flags` | `i32` | — |
| `so_datalen` | `i32` | — |

**Returns** `i32`.

Refused (ENOTCAPABLE). A mod has no network access.

#### `sock_shutdown`

```wat
(import "wasi_snapshot_preview1" "sock_shutdown" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `fd` | `i32` | — |
| `how` | `i32` | — |

**Returns** `i32`.

Refused (EBADF). A mod has no network access.

### `gearbox:storage`

Requires the **Storage** capability.

#### `get`

```wat
(import "gearbox:storage" "get" (func $x (param i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `key` | `i32` | pointer into your linear memory |
| `key_len` | `i32` | byte length |
| `buf` | `i32` | pointer into your linear memory |
| `cap` | `i32` | byte length |

**Returns** `i32` — byte length.

Reads one of your own keys. Two-call sizing: returns the full value length and writes at most cap bytes. Returns GEARBOX_INVALID if the key is absent -- which is NOT the same as a zero-length value, so you can tell 'never stored' from 'stored empty'. Values are arbitrary bytes, not text.

#### `set`

```wat
(import "gearbox:storage" "set" (func $x (param i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `key` | `i32` | pointer into your linear memory |
| `key_len` | `i32` | byte length |
| `value` | `i32` | pointer into your linear memory |
| `value_len` | `i32` | byte length |

**Returns** `i32` — 0 or 1.

Stores bytes under one of your own keys. Returns 1 on success, 0 if a quota was exceeded (256 keys, 128-byte keys, 16 KiB per value, 64 KiB total per mod) -- the reason is written to your log. Not written to disk immediately: the store is flushed at turn boundaries and on unload, because a mod may call this from a draw hook.

#### `remove`

```wat
(import "gearbox:storage" "remove" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `key` | `i32` | pointer into your linear memory |
| `key_len` | `i32` | byte length |

**Returns** `i32` — 0 or 1.

Deletes one of your own keys. Returns 1 if it existed, 0 if it did not.

### `gearbox:map`

Requires the **Map** capability.

#### `width`

```wat
(import "gearbox:map" "width" (func $x (result i32)))
```

**Returns** `i32`.

Width of the province map in pixels. 0 when no world is loaded.

#### `height`

```wat
(import "gearbox:map" "height" (func $x (result i32)))
```

**Returns** `i32`.

Height of the province map in pixels. 0 when no world is loaded.

#### `province_count`

```wat
(import "gearbox:map" "province_count" (func $x (result i32)))
```

**Returns** `i32`.

How many provinces the loaded map has. 0 when no world is loaded.

#### `province_at`

```wat
(import "gearbox:map" "province_at" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `index` | `i32` | — |

**Returns** `i32` — opaque province handle.

Province handle at an index in [0, province_count). Returns GEARBOX_INVALID if out of range. The order is stable across runs, unlike the game's internal storage, so an index is safe to remember within a session.

#### `province_name`

```wat
(import "gearbox:map" "province_name" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | opaque province handle |
| `buf` | `i32` | pointer into your linear memory |
| `cap` | `i32` | byte length |

**Returns** `i32` — byte length.

The province's name. Two-call sizing: returns the full length and writes at most cap bytes. Empty for an unknown province.

#### `province_center_x`

```wat
(import "gearbox:map" "province_center_x" (func $x (param i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | opaque province handle |

**Returns** `f64`.

X pixel coordinate of the province's centre. 0 for an unknown province.

#### `province_center_y`

```wat
(import "gearbox:map" "province_center_y" (func $x (param i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | opaque province handle |

**Returns** `f64`.

Y pixel coordinate of the province's centre. 0 for an unknown province.

#### `province_is_land`

```wat
(import "gearbox:map" "province_is_land" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | opaque province handle |

**Returns** `i32` — 0 or 1.

1 if the province is land, 0 if it is sea or unknown. Sampled at the province centre.

#### `province_neighbor_count`

```wat
(import "gearbox:map" "province_neighbor_count" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | opaque province handle |

**Returns** `i32`.

How many provinces border this one. 0 for an unknown province.

#### `province_neighbor_at`

```wat
(import "gearbox:map" "province_neighbor_at" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | opaque province handle |
| `index` | `i32` | — |

**Returns** `i32` — opaque province handle.

The bordering province at an index in [0, province_neighbor_count). GEARBOX_INVALID if out of range. Adjacency is computed once when the map loads, so walking it is cheap.

#### `province_is_coastal`

```wat
(import "gearbox:map" "province_is_coastal" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |

**Returns** `i32` — 0 or 1.

Whether a province touches water. Ports, embarking and naval bombardment all require it.

#### `sea_route_exists`

```wat
(import "gearbox:map" "sea_route_exists" (func $x (param f64 f64 f64 f64) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `from_lon` | `f64` | — |
| `from_lat` | `f64` | — |
| `to_lon` | `f64` | — |
| `to_lat` | `f64` | — |

**Returns** `i32` — 0 or 1.

Whether a fleet could get from one point to another by sea, using the game's own navigation grid. You cannot compute this from province neighbours: those describe LAND adjacency.

#### `point_is_land`

```wat
(import "gearbox:map" "point_is_land" (func $x (param f64 f64) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `lon` | `f64` | — |
| `lat` | `f64` | — |

**Returns** `i32` — 0 or 1.

Whether a world coordinate is land. Ordering a ship onto land is not an error -- the resolver clamps it -- but knowing first is cheaper.

### `gearbox:diplomacy`

Requires the **Diplomacy** capability.

#### `at_war`

```wat
(import "gearbox:diplomacy" "at_war" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `a` | `i32` | opaque country handle |
| `b` | `i32` | opaque country handle |

**Returns** `i32` — 0 or 1.

1 if the two countries are at war. Relations are symmetric, so the argument order does not matter. 0 for unknown countries or for a country with itself.

#### `allied`

```wat
(import "gearbox:diplomacy" "allied" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `a` | `i32` | opaque country handle |
| `b` | `i32` | opaque country handle |

**Returns** `i32` — 0 or 1.

1 if the two countries are allied.

#### `non_aggression`

```wat
(import "gearbox:diplomacy" "non_aggression" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `a` | `i32` | opaque country handle |
| `b` | `i32` | opaque country handle |

**Returns** `i32` — 0 or 1.

1 if the two countries have a non-aggression pact.

#### `guaranteed`

```wat
(import "gearbox:diplomacy" "guaranteed" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `a` | `i32` | opaque country handle |
| `b` | `i32` | opaque country handle |

**Returns** `i32` — 0 or 1.

1 if the first country guarantees the second.

#### `propose_war`

```wat
(import "gearbox:diplomacy" "propose_war" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `attacker` | `i32` | opaque country handle |
| `defender` | `i32` | opaque country handle |

**Returns** `i32` — 0 or 1.

PROPOSES a declaration of war, and returns 1 only if the game accepted it. It is routed through the same code path any other actor uses, so guarantee chains and war consequences follow exactly as normal -- a mod cannot produce a diplomatic state the game itself could not reach. Refused (0) if either country is unknown, they are the same country, or they are already at war. Either outcome is written to your mod log, so a player can see after the fact that a mod started a war.

#### `propose_alliance`

```wat
(import "gearbox:diplomacy" "propose_alliance" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `other` | `i32` | — |

**Returns** `i32` — 0 or 1.

Ask `other` for an alliance, on behalf of `country`. QUEUES A REQUEST, exactly as the diplomacy panel's button does; the other side answers at the end of the turn and may refuse. Returns 0 if the request cannot be made: an unknown country, a war between them, the treaty already standing, or another offer between the pair still awaiting an answer.

#### `break_alliance`

```wat
(import "gearbox:diplomacy" "break_alliance" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `other` | `i32` | — |

**Returns** `i32` — 0 or 1.

Give notice that `country` is breaking the alliance with `other`. Queued like the panel's button, and applied at the end of the turn with the same consequences: breaking an alliance absorbs each side's troops standing on the other's soil, and breaking a pact costs credibility. Returns 0 if there is no such treaty to break or an offer between the pair is already waiting.

#### `propose_non_aggression`

```wat
(import "gearbox:diplomacy" "propose_non_aggression" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `other` | `i32` | — |

**Returns** `i32` — 0 or 1.

Ask `other` for a non-aggression pact, on behalf of `country`. QUEUES A REQUEST, exactly as the diplomacy panel's button does; the other side answers at the end of the turn and may refuse. Returns 0 if the request cannot be made: an unknown country, a war between them, the treaty already standing, or another offer between the pair still awaiting an answer.

#### `break_non_aggression`

```wat
(import "gearbox:diplomacy" "break_non_aggression" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `other` | `i32` | — |

**Returns** `i32` — 0 or 1.

Give notice that `country` is breaking the non-aggression pact with `other`. Queued like the panel's button, and applied at the end of the turn with the same consequences: breaking an alliance absorbs each side's troops standing on the other's soil, and breaking a pact costs credibility. Returns 0 if there is no such treaty to break or an offer between the pair is already waiting.

#### `propose_guarantee`

```wat
(import "gearbox:diplomacy" "propose_guarantee" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `other` | `i32` | — |

**Returns** `i32` — 0 or 1.

Ask `other` for a guarantee, on behalf of `country`. QUEUES A REQUEST, exactly as the diplomacy panel's button does; the other side answers at the end of the turn and may refuse. Returns 0 if the request cannot be made: an unknown country, a war between them, the treaty already standing, or another offer between the pair still awaiting an answer.

#### `break_guarantee`

```wat
(import "gearbox:diplomacy" "break_guarantee" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `other` | `i32` | — |

**Returns** `i32` — 0 or 1.

Give notice that `country` is breaking the guarantee with `other`. Queued like the panel's button, and applied at the end of the turn with the same consequences: breaking an alliance absorbs each side's troops standing on the other's soil, and breaking a pact costs credibility. Returns 0 if there is no such treaty to break or an offer between the pair is already waiting.

#### `propose_ceasefire`

```wat
(import "gearbox:diplomacy" "propose_ceasefire" (func $x (param i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `other` | `i32` | — |
| `terms` | `i32` | pointer into your linear memory |
| `terms_len` | `i32` | byte length |

**Returns** `i32` — 0 or 1.

Offer `other` a ceasefire, with terms, on behalf of `country`. They must be at war. Sent through the same path as the deal screen's offer and answered at the end of the turn; accepted, the war ends and the terms are carried out. Terms are a JSON object, every key optional: our_money and their_money (numbers), our_provinces and their_provinces (province ids; ours must belong to `country`, theirs to `other`), our_drop_claims and their_drop_claims (province ids), our_goods and their_goods (objects keyed by good: consumer, machinery, fuel, munitions). `our` is what `country` gives, `their` what it asks for. An unknown key, a malformed value or a province on the wrong side refuses the whole offer. Money is clamped to what each side holds and offered goods to what `country` holds, as the deal screen clamps them. Goods change hands only in a goods world. Returns 0 if the offer cannot be made.

#### `propose_trade`

```wat
(import "gearbox:diplomacy" "propose_trade" (func $x (param i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `other` | `i32` | — |
| `terms` | `i32` | pointer into your linear memory |
| `terms_len` | `i32` | byte length |

**Returns** `i32` — 0 or 1.

Offer `other` a trade on behalf of `country`: the same terms as a ceasefire, between countries at PEACE, and no war ends. Terms are a JSON object, every key optional: our_money and their_money (numbers), our_provinces and their_provinces (province ids; ours must belong to `country`, theirs to `other`), our_drop_claims and their_drop_claims (province ids), our_goods and their_goods (objects keyed by good: consumer, machinery, fuel, munitions). `our` is what `country` gives, `their` what it asks for. An unknown key, a malformed value or a province on the wrong side refuses the whole offer. Money is clamped to what each side holds and offered goods to what `country` holds, as the deal screen clamps them. Goods change hands only in a goods world. Returns 0 if the offer cannot be made.

#### `country_claims_province`

```wat
(import "gearbox:diplomacy" "country_claims_province" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `province` | `i32` | — |

**Returns** `i32` — 0 or 1.

Whether `country` holds a claim on `province`. 0 for an unknown country or province.

#### `grant_claim`

```wat
(import "gearbox:diplomacy" "grant_claim" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `province` | `i32` | — |

**Returns** `i32` — 0 or 1.

Give `country` a claim on `province`, through the game's own grant (the same one conquest and events use). Returns 0 for an unknown country or province.

#### `revoke_claim`

```wat
(import "gearbox:diplomacy" "revoke_claim" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `province` | `i32` | — |

**Returns** `i32` — 0 or 1.

Withdraw `country`'s claim on `province`, through the game's own revoke. Returns 0 for an unknown country or province; 1 when there was nothing to withdraw.

### `gearbox:gamestate.write`

Requires the **GameState.Write** capability.

#### `set_country_treasury`

```wat
(import "gearbox:gamestate.write" "set_country_treasury" (func $x (param i32 f64) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | opaque country handle |
| `value` | `f64` | — |

**Returns** `i32` — 0 or 1.

Sets a country's treasury outright. Returns 1 on success, 0 if the country is unknown or the value is not finite and within +/-1e12 -- NaN or infinity would silently poison every later calculation, so they are refused rather than stored.

#### `add_country_treasury`

```wat
(import "gearbox:gamestate.write" "add_country_treasury" (func $x (param i32 f64) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | opaque country handle |
| `delta` | `f64` | — |

**Returns** `i32` — 0 or 1.

Adds to a country's treasury. Usually what you want instead of set: it composes with whatever the economy did this turn. Refused (0) if the result would leave the sane range.

#### `set_province_owner`

```wat
(import "gearbox:gamestate.write" "set_province_owner" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | opaque province handle |
| `country` | `i32` | opaque country handle |

**Returns** `i32` — 0 or 1.

Transfers a province to another country. Routed through the same code the game's own ceasefires use, so the province, the ownership lookup, the per-pixel country map and both countries' pixel lists all stay consistent -- and the previous owner's troops in that province are disbanded, as they are for any other transfer. Returns 0 if either handle is unknown or the country already owns it. Always written to your mod log: territory changing hands is the most consequential thing a mod can do.

#### `set_province_population`

```wat
(import "gearbox:gamestate.write" "set_province_population" (func $x (param i32 i64) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | opaque province handle |
| `value` | `i64` | — |

**Returns** `i32` — 0 or 1.

Sets a province's population. Returns 0 if the province is unknown, the value is negative, or it exceeds 100 billion. The game stores population in two places -- a map and a dense array used by the population texture -- and this updates both, which is why it exists as an import rather than being something a mod could do by other means.

### `gearbox:neural`

Requires the **Neural** capability.

#### `feature_count`

```wat
(import "gearbox:neural" "feature_count" (func $x (result i32)))
```

**Returns** `i32`.

How many floats are in the AI's feature vector. 0 when there is no AI or no world.

#### `features`

```wat
(import "gearbox:neural" "features" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | opaque country handle |
| `buf` | `i32` | pointer into your linear memory |
| `cap` | `i32` | byte length |

**Returns** `i32` — byte length.

Copies the feature vector the AI would see for a country, as 32-bit floats. Two-call sizing, but note cap counts FLOATS and the buffer must therefore be cap*4 bytes. This is a snapshot: writing to your copy does not affect the AI.

#### `reward_count`

```wat
(import "gearbox:neural" "reward_count" (func $x (result i32)))
```

**Returns** `i32`.

How many reward channels the AI tracks (economy, politics, war, navy).

#### `reward_mean`

```wat
(import "gearbox:neural" "reward_mean" (func $x (param i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `index` | `i32` | — |

**Returns** `f64`.

The running mean reward for one channel, indexed in [0, reward_count). 0 if out of range. OBSERVE ONLY: this capability has no import that writes to the model, the optimiser state or the reward history, which is deliberate -- a trained model is hours of work and a mod that could quietly retrain it is not something a user can meaningfully consent to.

#### `module_count`

```wat
(import "gearbox:neural" "module_count" (func $x (result i32)))
```

**Returns** `i32`.

How many decision modules the AI has. Each acts independently every turn.

#### `module_name`

```wat
(import "gearbox:neural" "module_name" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `module` | `i32` | — |
| `buf` | `i32` | pointer into your linear memory |
| `cap` | `i32` | byte length |

**Returns** `i32` — byte length.

The module's name: "economy", "politics", "war", "navy". Two-call sizing: call with cap 0 to learn the length, allocate, call again. Returns the full length either way; the copy is truncated to cap.

#### `action_count`

```wat
(import "gearbox:neural" "action_count" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `module` | `i32` | — |

**Returns** `i32`.

How many actions that module can choose between.

#### `action_name`

```wat
(import "gearbox:neural" "action_name" (func $x (param i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `module` | `i32` | — |
| `action` | `i32` | — |
| `buf` | `i32` | pointer into your linear memory |
| `cap` | `i32` | byte length |

**Returns** `i32` — byte length.

The action's name, e.g. "reinforce", "embark", "propose_alliance". THE FEATURE VECTOR IS DELIBERATELY NOT NAMED: its 143 slots are an implementation detail that has changed before and will again, and a mod written against those names would break silently. What the AI CAN DO is stable enough to build an advisor or a decision log against. Two-call sizing: call with cap 0 to learn the length, allocate, call again. Returns the full length either way; the copy is truncated to cap.

#### `country_is_ai`

```wat
(import "gearbox:neural" "country_is_ai" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |

**Returns** `i32` — 0 or 1.

Whether a country is played by the AI rather than by the local player.

#### `update_count`

```wat
(import "gearbox:neural" "update_count" (func $x (result i64)))
```

**Returns** `i64`.

Gradient updates the loaded model has been through -- roughly, how much training it has seen.

#### `model_loaded`

```wat
(import "gearbox:neural" "model_loaded" (func $x (result i32)))
```

**Returns** `i32` — 0 or 1.

Whether an AI model is loaded at all. False in a game with no AI players.

#### `ai_version`

```wat
(import "gearbox:neural" "ai_version" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `buf` | `i32` | pointer into your linear memory |
| `cap` | `i32` | byte length |

**Returns** `i32` — byte length.

The AI's own version, e.g. "ParrotZero 8.4.0" -- ARCH.RULES.PATCH, and independent of the game's version. ARCH is the network shape and action space, RULES is behaviour a benchmark can see, PATCH cannot move a number. A mod that reads the feature vector should check ARCH before trusting its layout, and anything comparing measurements across builds should record RULES. Two-call sizing: call with cap 0 to learn the length, allocate, call again. Returns the full length either way; the copy is truncated to cap.

#### `ai_arch`

```wat
(import "gearbox:neural" "ai_arch" (func $x (result i32)))
```

**Returns** `i32`.

The AI's ARCH number on its own, which is also the model file's format byte. The feature count and the action sets are only stable within one ARCH; a bump means old weights are refused on purpose.

#### `country_stance`

```wat
(import "gearbox:neural" "country_stance" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |

**Returns** `i32`.

The posture the AI has chosen for this country -- 0 expand, 1 consolidate, 2 defend, 3 develop -- or GEARBOX_INVALID if it holds none (a country the AI does not play, or one that has not been given a stance yet). Held for several turns at a time rather than chosen fresh each turn.

#### `stance_name`

```wat
(import "gearbox:neural" "stance_name" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `index` | `i32` | — |
| `buf` | `i32` | pointer into your linear memory |
| `cap` | `i32` | byte length |

**Returns** `i32` — byte length.

The stance's name: "expand", "consolidate", "defend", "develop". Never translated, and stable within an ARCH. Two-call sizing: call with cap 0 to learn the length, allocate, call again. Returns the full length either way; the copy is truncated to cap.

#### `stance_count`

```wat
(import "gearbox:neural" "stance_count" (func $x (result i32)))
```

**Returns** `i32`.

How many stances there are to choose between.

### `gearbox:military.read`

Requires the **Military.Read** capability.

#### `ship_count`

```wat
(import "gearbox:military.read" "ship_count" (func $x (result i32)))
```

**Returns** `i32`.

How many ships exist in the world, across all owners.

#### `ship_at`

```wat
(import "gearbox:military.read" "ship_at" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `index` | `i32` | — |

**Returns** `i32`.

The ship id at `index` in 0..ship_count-1, or 0xFFFFFFFF past the end. Ids are stable within a turn and not across turns -- do not store one.

#### `ship_exists`

```wat
(import "gearbox:military.read" "ship_exists" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `ship` | `i32` | — |

**Returns** `i32` — 0 or 1.

Whether a ship id is still live. Check this before acting on an id you read earlier in the same turn; ships sink.

#### `ship_owner`

```wat
(import "gearbox:military.read" "ship_owner" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `ship` | `i32` | — |

**Returns** `i32`.

The country that owns a ship, or 0xFFFFFFFF for an id that does not exist.

#### `ship_type`

```wat
(import "gearbox:military.read" "ship_type" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `ship` | `i32` | — |
| `buf` | `i32` | pointer into your linear memory |
| `cap` | `i32` | byte length |

**Returns** `i32` — byte length.

The hull type as a lowercase string: "transport", "destroyer", "battleship", "carrier", "submarine". Two-call sizing: call with cap 0 to learn the length, allocate, call again. Returns the full length either way; the copy is truncated to cap.

#### `ship_lon`

```wat
(import "gearbox:military.read" "ship_lon" (func $x (param i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `ship` | `i32` | — |

**Returns** `f64`.

Longitude in degrees, -180..180. Ships live in world coordinates, not provinces.

#### `ship_lat`

```wat
(import "gearbox:military.read" "ship_lat" (func $x (param i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `ship` | `i32` | — |

**Returns** `f64`.

Latitude in degrees, -90..90.

#### `ship_health`

```wat
(import "gearbox:military.read" "ship_health" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `ship` | `i32` | — |

**Returns** `i32`.

Hull integrity, 0..100. A ship at 0 has already sunk and will not appear.

#### `ship_crew`

```wat
(import "gearbox:military.read" "ship_crew" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `ship` | `i32` | — |

**Returns** `i32`.

Crew aboard. For a transport this includes the embarked army, which is why a sunk transport costs so much more than its hull.

#### `ship_range`

```wat
(import "gearbox:military.read" "ship_range" (func $x (param i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `ship` | `i32` | — |

**Returns** `f64`.

How far this hull may move in one turn, in degrees. The resolver clamps any order beyond it, so read this before ordering a move rather than discovering the clamp afterwards.

#### `army_stack_count`

```wat
(import "gearbox:military.read" "army_stack_count" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |

**Returns** `i32`.

How many distinct owners have troops in a province. Usually 1; more than one means a contested or garrisoned province.

#### `army_stack_owner`

```wat
(import "gearbox:military.read" "army_stack_owner" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |
| `index` | `i32` | — |

**Returns** `i32`.

The country owning stack `index` in a province, or 0xFFFFFFFF past the end.

#### `army_stack_size`

```wat
(import "gearbox:military.read" "army_stack_size" (func $x (param i32 i32) (result i64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |
| `index` | `i32` | — |

**Returns** `i64`.

How many troops are in that stack.

#### `country_army`

```wat
(import "gearbox:military.read" "country_army" (func $x (param i32) (result i64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |

**Returns** `i64`.

A country's total troops everywhere, which is the number its own army screen shows.

#### `province_fortification`

```wat
(import "gearbox:military.read" "province_fortification" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |

**Returns** `i32`.

Fortification level, 0..5. Multiplies the defender's strength.

#### `province_port_level`

```wat
(import "gearbox:military.read" "province_port_level" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |

**Returns** `i32`.

Port level, 0..3. 0 means no port, so no embarking and no ship repair.

#### `troop_type_count`

```wat
(import "gearbox:military.read" "troop_type_count" (func $x (result i32)))
```

**Returns** `i32`.

How many kinds of soldier exist.

#### `troop_type_id`

```wat
(import "gearbox:military.read" "troop_type_id" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `index` | `i32` | — |
| `buf` | `i32` | pointer into your linear memory |
| `cap` | `i32` | byte length |

**Returns** `i32` — byte length.

The stable id of troop type `index` -- line, militia, assault, mech, para. Never translated. Two-call sizing: call with cap 0 to learn the length, allocate, call again. Returns the full length either way; the copy is truncated to cap.

#### `country_army_of_type`

```wat
(import "gearbox:military.read" "country_army_of_type" (func $x (param i32 i32 i32) (result i64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `troop_type` | `i32` | pointer into your linear memory |
| `troop_type_len` | `i32` | byte length |

**Returns** `i64`.

How many soldiers of that kind this country has, everywhere. 0 for a troop type that does not exist.

#### `province_troops_of_type`

```wat
(import "gearbox:military.read" "province_troops_of_type" (func $x (param i32 i32 i32 i32) (result i64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |
| `country` | `i32` | — |
| `troop_type` | `i32` | pointer into your linear memory |
| `troop_type_len` | `i32` | byte length |

**Returns** `i64`.

How many soldiers of that kind this country has standing in that province.

#### `province_combat_width`

```wat
(import "gearbox:military.read" "province_combat_width" (func $x (param i32) (result i64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |

**Returns** `i64`.

How many men either side can bring to bear in one assault on this province: its frontage, from its area, narrowed by fortification. Beyond it, numbers add depth rather than strength. 0 for an unknown province.

#### `province_battle_attacker`

```wat
(import "gearbox:military.read" "province_battle_attacker" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |

**Returns** `i32`.

The country attacking this province in a standing battle, or 0 when there is none. If more than one country is attacking it, the first battle opened is the one reported.

#### `country_military_budget`

```wat
(import "gearbox:military.read" "country_military_budget" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `branch` | `i32` | see [military_branch](#enums) |

**Returns** `i32`.

How much of this branch's bill the country pays, in per-mille: 500 to 1500, on steps of 50. 1000 is the bill exactly, and is also what a country that never touched its sliders reads. 0 for an unknown country or branch.

#### `country_military_bill`

```wat
(import "gearbox:military.read" "country_military_bill" (func $x (param i32 i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `branch` | `i32` | see [military_branch](#enums) |

**Returns** `f64`.

What the branch strictly needs a turn, before the budget scales it: the army's pay, the navy's upkeep, and for AIR the airfields, AA sites and aircraft together. The figure the Army screen shows as "Required". 0 for an unknown country or branch.

#### `ship_wear`

```wat
(import "gearbox:military.read" "ship_wear" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `ship` | `i32` | — |

**Returns** `i32`.

Turns this hull has run without full maintenance: 0 whenever its navy is paid at least the bill. Each hull type has a few turns' grace before it starts to lose health, and it never loses the last point to the budget alone. 0 for a ship that does not exist.

#### `province_air_structure`

```wat
(import "gearbox:military.read" "province_air_structure" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |

**Returns** `i32` — see [air_structure](#enums).

What air structure stands here: NONE, AIRFIELD or AA_SITE. A province holds one or the other, never both, and it belongs to whoever owns the province.

#### `province_air_level`

```wat
(import "gearbox:military.read" "province_air_level" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |

**Returns** `i32`.

The air structure's level, 1 to 3; 0 when there is none. An airfield flies transports at 1, fighters at 2 and bombers at 3, and bases 12, 30 or 60 aircraft. An AA site covers its own province at 1, one ring of neighbours at 2 and two at 3.

#### `province_air_damage`

```wat
(import "gearbox:military.read" "province_air_damage" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |

**Returns** `i32`.

Damage to the air structure, in per-mille. At 500 or more it is out of service: an airfield launches nothing and an AA site fires at nothing until it is repaired. 0 when there is none.

#### `province_aircraft`

```wat
(import "gearbox:military.read" "province_aircraft" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |

**Returns** `i32`.

Aircraft based here, of every design and owner. Aircraft only ever exist parked at an airfield; there are none in the air between turns.

#### `country_aircraft`

```wat
(import "gearbox:military.read" "country_aircraft" (func $x (param i32) (result i64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |

**Returns** `i64`.

Every aircraft this country has, at all of its airfields. Aircraft on order are not counted until they are delivered.

#### `country_territory_lost`

```wat
(import "gearbox:military.read" "country_territory_lost" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |

**Returns** `i32`.

How much of its land a country has lost to the countries it is at war with, per mille: its claims on provinces an enemy holds, over those plus what it still owns. 0 for a country that owns nothing (a government in exile) or is at peace. At 900 and above the AI capitulates: it asks its enemies for peace and accepts any peace offered.

#### `troop_type_stat`

```wat
(import "gearbox:military.read" "troop_type_stat" (func $x (param i32 i32 i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `troop_type` | `i32` | pointer into your linear memory |
| `troop_type_len` | `i32` | byte length |
| `stat` | `i32` | see [troop_stat](#enums) |

**Returns** `f64`.

One column of a kind's row in the troop table, as multipliers on line infantry (whose every column is 1, except frontage): what it costs in money, munitions, people and fuel per man, how much of the combat width a man takes, and his attack and defence. The table the recruit panel's comparison card and the battle resolver read. 0 for an unknown kind or stat.

#### `country_troop_type_unlocked`

```wat
(import "gearbox:military.read" "country_troop_type_unlocked" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `troop_type` | `i32` | pointer into your linear memory |
| `troop_type_len` | `i32` | byte length |

**Returns** `i32` — 0 or 1.

1 if the country has researched that kind and may raise it, 0 if not. Line infantry is always 1. Paratroopers also need an airfield where they are raised; this does not check that.

#### `forecast_assault`

```wat
(import "gearbox:military.read" "forecast_assault" (func $x (param i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `from` | `i32` | — |
| `to` | `i32` | — |
| `percent` | `i32` | — |

**Returns** `i32` — see [assault_outcome](#enums).

What an attack of `percent` of the country's soldiers in `from` on `to` would do if the turn resolved now, by the same weighing the move panel's forecast shows and the battle resolver uses: nobody to fight, carried, repulsed with a battle left standing, or repulsed. It does not see what anyone else will order this turn.

#### `forecast_assault_losses`

```wat
(import "gearbox:military.read" "forecast_assault_losses" (func $x (param i32 i32 i32 i32 i32) (result i64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `from` | `i32` | — |
| `to` | `i32` | — |
| `percent` | `i32` | — |
| `side` | `i32` | see [battle_side](#enums) |

**Returns** `i64`.

The men that attack would lose, on the attacker's or the defender's side, by the forecast_assault weighing. 0 when there is nothing to send.

#### `forecast_men_to_carry`

```wat
(import "gearbox:military.read" "forecast_men_to_carry" (func $x (param i32 i32 i32 i32) (result i64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `from` | `i32` | — |
| `to` | `i32` | — |
| `percent` | `i32` | — |

**Returns** `i64`.

How many more men, of the same mix, would make that attack carry. 0 if it already does.

#### `battle_count`

```wat
(import "gearbox:military.read" "battle_count" (func $x (result i32)))
```

**Returns** `i32`.

How many assaults the last turn resolved, everybody's: the record the battles-this-turn panel and the replays are drawn from. Indexes 0..count-1 for the battle_* calls below; rebuilt every turn.

#### `battle_province`

```wat
(import "gearbox:military.read" "battle_province" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `index` | `i32` | — |

**Returns** `i32`.

Where that assault was. 0 for an index out of range.

#### `battle_attacker`

```wat
(import "gearbox:military.read" "battle_attacker" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `index` | `i32` | — |

**Returns** `i32`.

Who attacked. 0 for an index out of range.

#### `battle_defender`

```wat
(import "gearbox:military.read" "battle_defender" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `index` | `i32` | — |

**Returns** `i32`.

Who held the province when it was attacked. 0 for an index out of range.

#### `battle_captured`

```wat
(import "gearbox:military.read" "battle_captured" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `index` | `i32` | — |

**Returns** `i32` — 0 or 1.

1 if the assault took the province.

#### `battle_walk_in`

```wat
(import "gearbox:military.read" "battle_walk_in" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `index` | `i32` | — |

**Returns** `i32` — 0 or 1.

1 if nobody was there to fight: the province was simply occupied.

#### `battle_men`

```wat
(import "gearbox:military.read" "battle_men" (func $x (param i32 i32) (result i64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `index` | `i32` | — |
| `which` | `i32` | see [battle_men](#enums) |

**Returns** `i64`.

A count from that assault: the men who marched, how many of them the ground let fight (the combat width), the defenders, and the attackers who survived it. 0 for an index or `which` out of range.

### `gearbox:military.write`

Requires the **Military.Write** capability.

#### `order_army_move`

```wat
(import "gearbox:military.write" "order_army_move" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `from` | `i32` | — |
| `to` | `i32` | — |
| `percent` | `i32` | — |

**Returns** `i32` — 0 or 1.

Move `percent` (0..100) of the troops in `from` into the adjacent province `to`. Into an enemy province this is an attack; into your own or an ally's it is a transfer. Non-adjacent moves are refused. QUEUES AN ORDER; it does not move anything. It lands in the same queue the player's own click writes to and is validated by the same resolver at end of turn, so a mod cannot teleport, cheat range, or attack across an ocean. Returns 0 if the order is rejected outright.

#### `order_ship_move`

```wat
(import "gearbox:military.write" "order_ship_move" (func $x (param i32 f64 f64) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `ship` | `i32` | — |
| `lon` | `f64` | — |
| `lat` | `f64` | — |

**Returns** `i32` — 0 or 1.

Sail a ship toward (lon,lat). The resolver routes around land and clamps to ship_range, so a destination on land or beyond range moves the ship as far as it legally can rather than failing. QUEUES AN ORDER; it does not move anything. It lands in the same queue the player's own click writes to and is validated by the same resolver at end of turn, so a mod cannot teleport, cheat range, or attack across an ocean. Returns 0 if the order is rejected outright.

#### `order_ship_engage`

```wat
(import "gearbox:military.write" "order_ship_engage" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `ship` | `i32` | — |
| `target` | `i32` | — |

**Returns** `i32` — 0 or 1.

Attack another ship. Requires that you are at war with its owner and that it is within range; both are checked by the resolver. QUEUES AN ORDER; it does not move anything. It lands in the same queue the player's own click writes to and is validated by the same resolver at end of turn, so a mod cannot teleport, cheat range, or attack across an ocean. Returns 0 if the order is rejected outright.

#### `order_ship_bombard`

```wat
(import "gearbox:military.write" "order_ship_bombard" (func $x (param i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `ship` | `i32` | — |
| `province` | `i32` | — |
| `ammo` | `i32` | pointer into your linear memory |
| `ammo_len` | `i32` | byte length |

**Returns** `i32` — 0 or 1.

Bombard a coastal province. `ammo` names the shell type; pass an empty string for the default. QUEUES AN ORDER; it does not move anything. It lands in the same queue the player's own click writes to and is validated by the same resolver at end of turn, so a mod cannot teleport, cheat range, or attack across an ocean. Returns 0 if the order is rejected outright.

#### `order_withdraw`

```wat
(import "gearbox:military.write" "order_withdraw" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `province` | `i32` | — |

**Returns** `i32` — 0 or 1.

Withdraw `country`'s attack on `province` at the next resolution: the survivors go home if the country still holds the province they came from. The check the multiplayer host makes of a player's order: refused (0) unless a battle of THIS country's stands there. Ordering it twice is the same as once.

#### `set_country_military_budget`

```wat
(import "gearbox:military.write" "set_country_military_budget" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `branch` | `i32` | see [military_branch](#enums) |
| `permille` | `i32` | — |

**Returns** `i32` — 0 or 1.

Set how much of the branch's bill the country pays, 500 to 1500 per-mille, as the Army screen's slider does; values between steps snap to the nearest 50. Out of range is REFUSED, not clamped: the range is a rule of the game, and a mod asking for 3000 should learn it cannot have it. Underpaying the army costs deserters and unrest, underpaying the navy wears hulls, and underpaying the air force wears its structures; paying over the bill buys the opposite. At exactly 1000 nothing happens.

#### `build_air_structure`

```wat
(import "gearbox:military.write" "build_air_structure" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `province` | `i32` | — |
| `kind` | `i32` | see [air_structure](#enums) |

**Returns** `i32` — 0 or 1.

Start building, or raising one level, an AIRFIELD or AA_SITE in a province the country owns. QUEUES A BUILD through the same upgrade queue as the province panel's button: it is priced and paid now, takes turns, and needs the research for the next level. Refused where the other kind already stands or is being built, at level 3, or without the money.

#### `order_aircraft`

```wat
(import "gearbox:military.write" "order_aircraft" (func $x (param i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `role` | `i32` | see [air_role](#enums) |
| `airfield` | `i32` | — |
| `quantity` | `i32` | — |

**Returns** `i32`.

Order aircraft for a role at one of the country's airfields. The design is the country's "<Role> Mk 1" -- the best its research allows for that role, made by the same exhaustive search as the designer's Suggest button and saved the first time it is needed, which is also how a map's starting air force is equipped. Paid in full now and delivered after the build time, through the same production queue as the Army screen. Returns the order's id, or 0 if refused: not an airfield of this country, a level too low for the design, no room, no money, or no research that builds anything for the role.

#### `order_air_mission`

```wat
(import "gearbox:military.write" "order_air_mission" (func $x (param i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `mission` | `i32` | see [air_mission](#enums) |
| `airfield` | `i32` | — |
| `target` | `i32` | — |

**Returns** `i32`.

Fly a mission from one of the country's airfields with the aircraft there that suit it -- the package the planning window proposes, without escorts. `target` is a PROVINCE for every mission but SHIP_STRIKE, which takes a SHIP id and flies at where that ship is now. QUEUES A MISSION: a strike flies when the turn resolves and comes home, a patrol stays up until it is recalled. Checked exactly as the player's is -- range there and back, a target at war with the country, a package that can do the job. Returns the mission's id, or 0 if refused. A PARADROP carries the paratroopers stationed at the airfield, as many as the transports hold, and is refused when none are there (raise them with order_recruit, kind "para").

#### `order_recruit`

```wat
(import "gearbox:military.write" "order_recruit" (func $x (param i32 i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `province` | `i32` | — |
| `troop_type` | `i32` | pointer into your linear memory |
| `troop_type_len` | `i32` | byte length |
| `count` | `i32` | — |

**Returns** `i32`.

Raise `count` soldiers of a kind (its troop_type_id: "line", "militia", "assault", "mech", "para") in a province the country owns. The same check and price as the player's Recruit button and the multiplayer host: the kind must be researched, paratroopers only where the province has an airfield, and the money and munitions are charged now. The men arrive at the end of the turn. Returns 1 if the order was queued, 0 if refused.

#### `order_army_move_kind`

```wat
(import "gearbox:military.write" "order_army_move_kind" (func $x (param i32 i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `from` | `i32` | — |
| `to` | `i32` | — |
| `percent` | `i32` | — |
| `troop_type` | `i32` | pointer into your linear memory |
| `troop_type_len` | `i32` | byte length |

**Returns** `i32` — 0 or 1.

Like order_army_move, limited to one kind: move `percent` (0..100) of that kind's soldiers in `from` into the adjacent province `to`, leaving the other kinds where they are -- what the player's move panel does with a kind's tab selected. Queued for the owner of `from`. Returns 1 if queued, 0 for an unknown kind or province.

### `gearbox:research.read`

Requires the **Research.Read** capability.

#### `node_count`

```wat
(import "gearbox:research.read" "node_count" (func $x (result i32)))
```

**Returns** `i32`.

How many technologies exist in the tree.

#### `node_id`

```wat
(import "gearbox:research.read" "node_id" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `index` | `i32` | — |
| `buf` | `i32` | pointer into your linear memory |
| `cap` | `i32` | byte length |

**Returns** `i32` — byte length.

The stable string id of technology `index`, which is what country_has_researched takes. Two-call sizing: call with cap 0 to learn the length, allocate, call again. Returns the full length either way; the copy is truncated to cap.

#### `node_name`

```wat
(import "gearbox:research.read" "node_name" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `index` | `i32` | — |
| `buf` | `i32` | pointer into your linear memory |
| `cap` | `i32` | byte length |

**Returns** `i32` — byte length.

The technology's display name, which is localised and NOT stable -- never match on it. Two-call sizing: call with cap 0 to learn the length, allocate, call again. Returns the full length either way; the copy is truncated to cap.

#### `node_category`

```wat
(import "gearbox:research.read" "node_category" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `index` | `i32` | — |
| `buf` | `i32` | pointer into your linear memory |
| `cap` | `i32` | byte length |

**Returns** `i32` — byte length.

Which branch of the tree it sits in. Two-call sizing: call with cap 0 to learn the length, allocate, call again. Returns the full length either way; the copy is truncated to cap.

#### `node_cost`

```wat
(import "gearbox:research.read" "node_cost" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `index` | `i32` | — |

**Returns** `i32`.

Research points required.

#### `country_has_researched`

```wat
(import "gearbox:research.read" "country_has_researched" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `node_id` | `i32` | pointer into your linear memory |
| `node_id_len` | `i32` | byte length |

**Returns** `i32` — 0 or 1.

Whether a country has completed a technology. Takes the id from node_id, not the display name.

#### `country_funding`

```wat
(import "gearbox:research.read" "country_funding" (func $x (param i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |

**Returns** `f64`.

Research funding as A SHARE OF INCOME, 0..1 -- not an absolute sum. That is how the game stores it and how its own economy screen presents it.

#### `country_research_groups`

```wat
(import "gearbox:research.read" "country_research_groups" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |

**Returns** `i32`.

How many research programmes this country may run at once, 1 to 3. This is the effective number, including any override a script or a mod has set.

### `gearbox:research.write`

Requires the **Research.Write** capability.

#### `set_country_funding`

```wat
(import "gearbox:research.write" "set_country_funding" (func $x (param i32 f64) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `share` | `f64` | — |

**Returns** `i32` — 0 or 1.

Set research funding as a share of income. Clamped to 0..1; a value in 'points per turn' is not a quantity this game has.

#### `set_country_research_groups`

```wat
(import "gearbox:research.write" "set_country_research_groups" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `groups` | `i32` | — |

**Returns** `i32`.

Force how many research programmes a country may run, 1 to 3, or 0 to hand the decision back to its economy. Outranks the economic gate in both directions and is saved with the game. Returns 1 on success.

### `gearbox:politics.read`

Requires the **Politics.Read** capability.

#### `country_compass_econ`

```wat
(import "gearbox:politics.read" "country_compass_econ" (func $x (param i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |

**Returns** `f64`.

Economic axis of the political compass, -100 (planned) to 100 (market).

#### `country_compass_social`

```wat
(import "gearbox:politics.read" "country_compass_social" (func $x (param i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |

**Returns** `f64`.

Social axis, -100 (authoritarian) to 100 (libertarian).

#### `province_unrest`

```wat
(import "gearbox:politics.read" "province_unrest" (func $x (param i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |

**Returns** `f64`.

This province's chance of rebelling, as the game itself computes it.

#### `policy_count`

```wat
(import "gearbox:politics.read" "policy_count" (func $x (result i32)))
```

**Returns** `i32`.

How many policies exist.

#### `policy_id`

```wat
(import "gearbox:politics.read" "policy_id" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `index` | `i32` | — |
| `buf` | `i32` | pointer into your linear memory |
| `cap` | `i32` | byte length |

**Returns** `i32` — byte length.

The stable string id of policy `index`. Two-call sizing: call with cap 0 to learn the length, allocate, call again. Returns the full length either way; the copy is truncated to cap.

#### `policy_name`

```wat
(import "gearbox:politics.read" "policy_name" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `index` | `i32` | — |
| `buf` | `i32` | pointer into your linear memory |
| `cap` | `i32` | byte length |

**Returns** `i32` — byte length.

The policy's display name; localised, not stable, do not match on it. Two-call sizing: call with cap 0 to learn the length, allocate, call again. Returns the full length either way; the copy is truncated to cap.

#### `country_has_policy`

```wat
(import "gearbox:politics.read" "country_has_policy" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `policy_id` | `i32` | pointer into your linear memory |
| `policy_id_len` | `i32` | byte length |

**Returns** `i32` — 0 or 1.

Whether a country currently has a policy active or implementing.

#### `province_minority_count`

```wat
(import "gearbox:politics.read" "province_minority_count" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |

**Returns** `i32`.

How many named minority groups live in a province.

#### `province_minority_name`

```wat
(import "gearbox:politics.read" "province_minority_name" (func $x (param i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |
| `index` | `i32` | — |
| `buf` | `i32` | pointer into your linear memory |
| `cap` | `i32` | byte length |

**Returns** `i32` — byte length.

The minority's name. Two-call sizing: call with cap 0 to learn the length, allocate, call again. Returns the full length either way; the copy is truncated to cap.

#### `province_minority_share`

```wat
(import "gearbox:politics.read" "province_minority_share" (func $x (param i32 i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |
| `index` | `i32` | — |

**Returns** `f64`.

That minority's share of the province's population, 0..1.

#### `country_district_count`

```wat
(import "gearbox:politics.read" "country_district_count" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |

**Returns** `i32`.

How many districts this country is divided into. Districts are built on demand, so asking is what creates the default one for a country that has never been divided.

#### `country_district_name`

```wat
(import "gearbox:politics.read" "country_district_name" (func $x (param i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `index` | `i32` | — |
| `buf` | `i32` | pointer into your linear memory |
| `cap` | `i32` | byte length |

**Returns** `i32` — byte length.

The district's name. Two-call sizing: call with cap 0 to learn the length, allocate, call again. Returns the full length either way; the copy is truncated to cap.

#### `country_district_share`

```wat
(import "gearbox:politics.read" "country_district_share" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `index` | `i32` | — |

**Returns** `i32`.

This district's claim on the country's pacification budget, in percent. The shares of a country's districts sum to 100.

#### `country_district_province_count`

```wat
(import "gearbox:politics.read" "country_district_province_count" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `index` | `i32` | — |

**Returns** `i32`.

How many provinces this district holds.

#### `country_district_province`

```wat
(import "gearbox:politics.read" "country_district_province" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `index` | `i32` | — |
| `n` | `i32` | — |

**Returns** `i32`.

Province `n` of this district, or GEARBOX_INVALID if there is no such one.

#### `country_district_law_count`

```wat
(import "gearbox:politics.read" "country_district_law_count" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `index` | `i32` | — |

**Returns** `i32`.

How many regional laws this district runs.

#### `country_district_law`

```wat
(import "gearbox:politics.read" "country_district_law" (func $x (param i32 i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `index` | `i32` | — |
| `n` | `i32` | — |
| `buf` | `i32` | pointer into your linear memory |
| `cap` | `i32` | byte length |

**Returns** `i32` — byte length.

The stable id of regional law `n` in this district. Two-call sizing: call with cap 0 to learn the length, allocate, call again. Returns the full length either way; the copy is truncated to cap.

#### `district_law_count`

```wat
(import "gearbox:politics.read" "district_law_count" (func $x (result i32)))
```

**Returns** `i32`.

How many regional laws exist to choose from.

#### `district_law_id`

```wat
(import "gearbox:politics.read" "district_law_id" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `index` | `i32` | — |
| `buf` | `i32` | pointer into your linear memory |
| `cap` | `i32` | byte length |

**Returns** `i32` — byte length.

The stable id of regional law `index`. Two-call sizing: call with cap 0 to learn the length, allocate, call again. Returns the full length either way; the copy is truncated to cap.

#### `district_law_name`

```wat
(import "gearbox:politics.read" "district_law_name" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `index` | `i32` | — |
| `buf` | `i32` | pointer into your linear memory |
| `cap` | `i32` | byte length |

**Returns** `i32` — byte length.

The display name of regional law `index`, untranslated. Two-call sizing: call with cap 0 to learn the length, allocate, call again. Returns the full length either way; the copy is truncated to cap.

#### `country_discloses`

```wat
(import "gearbox:politics.read" "country_discloses" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `field` | `i32` | see [disclosure_field](#enums) |

**Returns** `i32`.

Whether this country publishes that figure in its profile: 1 if it does, 0 if it keeps it to itself. See the disclosure_field enum. Publishing is a decision with a consequence -- migrants read it -- rather than a display setting.

#### `country_party_count`

```wat
(import "gearbox:politics.read" "country_party_count" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |

**Returns** `i32`.

How many parties sit in a country's legislature. 0 when the party rules are off, which is the default -- so a mod must treat 0 as 'this world has no party politics' rather than as an error.

#### `country_party_name`

```wat
(import "gearbox:politics.read" "country_party_name" (func $x (param i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `index` | `i32` | — |
| `buf` | `i32` | pointer into your linear memory |
| `cap` | `i32` | byte length |

**Returns** `i32` — byte length.

The party's name. Two-call sizing: call with cap 0 to learn the length, allocate, call again. Returns the full length either way; the copy is truncated to cap.

#### `country_party_short_name`

```wat
(import "gearbox:politics.read" "country_party_short_name" (func $x (param i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `index` | `i32` | — |
| `buf` | `i32` | pointer into your linear memory |
| `cap` | `i32` | byte length |

**Returns** `i32` — byte length.

The party's abbreviation, for a list that has to fit -- "SPD", "INC". Same two-call sizing as country_party_name. May be empty.

#### `country_party_support`

```wat
(import "gearbox:politics.read" "country_party_support" (func $x (param i32 i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `index` | `i32` | — |

**Returns** `f64`.

That party's share of the country, 0..1. The shares of one country's parties are a partition and sum to 1, so they may be compared directly but must never be added across countries.

#### `country_party_compass_econ`

```wat
(import "gearbox:politics.read" "country_party_compass_econ" (func $x (param i32 i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `index` | `i32` | — |

**Returns** `f64`.

Where the party stands on the economic axis, -100 (planned) to 100 (market) -- the same axis and scale as country_compass_econ, so the distance between a party and its government is meaningful.

#### `country_party_compass_social`

```wat
(import "gearbox:politics.read" "country_party_compass_social" (func $x (param i32 i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `index` | `i32` | — |

**Returns** `f64`.

Where the party stands on the social axis, -100 (authoritarian) to 100 (libertarian). Same scale as country_compass_social.

#### `country_party_is_historical`

```wat
(import "gearbox:politics.read" "country_party_is_historical" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `index` | `i32` | — |

**Returns** `i32`.

1 when this party is a matter of record for the scenario's date -- it existed, under this name -- and 0 when the name was generated from its stance. A mod that displays party names should say which it is showing: "Workers' Party" is a description, "SPD" is a claim. See data/parties.json.

#### `country_ruling_party`

```wat
(import "gearbox:politics.read" "country_ruling_party" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |

**Returns** `i32`.

The index of the party that governs, or -1 if none does. That party pulls the government compass toward its own stance every turn it holds power, which is why the two are on the same scale.

### `gearbox:politics.write`

Requires the **Politics.Write** capability.

#### `set_country_policy`

```wat
(import "gearbox:politics.write" "set_country_policy" (func $x (param i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `policy_id` | `i32` | pointer into your linear memory |
| `policy_id_len` | `i32` | byte length |
| `enabled` | `i32` | 0 or 1 |

**Returns** `i32` — 0 or 1.

Enact or cancel a policy. GOES THROUGH THE GAME'S OWN enactPolicy, so the cost, the prerequisites and the per-turn enactment cap all still apply -- a country cannot end up running policies it could never have afforded. Returns 1 if the policy is already in the requested state.

#### `set_country_district_share`

```wat
(import "gearbox:politics.write" "set_country_district_share" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `index` | `i32` | — |
| `percent` | `i32` | — |

**Returns** `i32`.

Set this district's claim on the pacification budget. The other districts are rebalanced so the shares still sum to 100, exactly as dragging the slider does. Returns 1 on success.

#### `set_country_district_law`

```wat
(import "gearbox:politics.write" "set_country_district_law" (func $x (param i32 i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `index` | `i32` | — |
| `law` | `i32` | pointer into your linear memory |
| `law_len` | `i32` | byte length |
| `on` | `i32` | — |

**Returns** `i32`.

Pass or repeal a regional law in this district. Returns 1 on success, 0 for an unknown law or district.

#### `set_country_disclosure`

```wat
(import "gearbox:politics.write" "set_country_disclosure" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `field` | `i32` | see [disclosure_field](#enums) |
| `on` | `i32` | — |

**Returns** `i32`.

Publish or withhold one of the figures in this country's profile. Returns 1 on success.

### `gearbox:economy.read`

Requires the **Economy.Read** capability.

#### `country_income_gross`

```wat
(import "gearbox:economy.read" "country_income_gross" (func $x (param i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |

**Returns** `f64`.

Income per turn before upkeep.

#### `country_income_net`

```wat
(import "gearbox:economy.read" "country_income_net" (func $x (param i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |

**Returns** `f64`.

Income per turn after army and navy upkeep. Negative means the treasury is draining.

#### `country_army_upkeep`

```wat
(import "gearbox:economy.read" "country_army_upkeep" (func $x (param i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |

**Returns** `f64`.

What the standing army costs per turn.

#### `country_navy_upkeep`

```wat
(import "gearbox:economy.read" "country_navy_upkeep" (func $x (param i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |

**Returns** `f64`.

What the fleet costs per turn. Ships a country is not using still cost this, which is what makes scrapping a real decision.

#### `country_is_bankrupt`

```wat
(import "gearbox:economy.read" "country_is_bankrupt" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |

**Returns** `i32` — 0 or 1.

Whether a country is currently bankrupt.

#### `province_industry_level`

```wat
(import "gearbox:economy.read" "province_industry_level" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |

**Returns** `i32`.

Industry level, 0..10.

#### `province_industry_specialization`

```wat
(import "gearbox:economy.read" "province_industry_specialization" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |
| `buf` | `i32` | pointer into your linear memory |
| `cap` | `i32` | byte length |

**Returns** `i32` — byte length.

What this province's industry specialises in, or an empty string for none. Two-call sizing: call with cap 0 to learn the length, allocate, call again. Returns the full length either way; the copy is truncated to cap.

#### `province_resource`

```wat
(import "gearbox:economy.read" "province_resource" (func $x (param i32 i32 i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |
| `which` | `i32` | pointer into your linear memory |
| `which_len` | `i32` | byte length |

**Returns** `f64`.

How much of a resource a province holds, 0..100. `which` is one of "oil", "gold", "rubber", "gemstones", "metal"; anything else reads 0.

#### `country_expenses`

```wat
(import "gearbox:economy.read" "country_expenses" (func $x (param i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |

**Returns** `f64`.

What this country spent last turn, in total. The same figure its profile publishes and the economy screen draws.

#### `country_national_value`

```wat
(import "gearbox:economy.read" "country_national_value" (func $x (param i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |

**Returns** `f64`.

What the whole country is worth: every industry level, fort, port and division at what it cost to raise. A stock, where the income figures are flows.

#### `country_population`

```wat
(import "gearbox:economy.read" "country_population" (func $x (param i32) (result i64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |

**Returns** `i64`.

How many people live in this country.

#### `can_build_monument`

```wat
(import "gearbox:economy.read" "can_build_monument" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `province` | `i32` | — |
| `kind` | `i32` | see [monument_kind](#enums) |

**Returns** `i32` — 0 or 1.

1 when this country could build a monument of this kind in this province right now, 0 otherwise. The SAME test build_monument makes before it spends anything: the province is the country's, has no monument yet (one per province), the unlocking research is done, a coastal kind stands on the coast, and the treasury covers the build. 0 for an unknown country, province or kind.

#### `country_monument_slots_used`

```wat
(import "gearbox:economy.read" "country_monument_slots_used" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |

**Returns** `i32`.

How many of this country's monuments are switched on, which is how many slots it is paying for. 0 for an unknown country.

#### `country_monument_upkeep`

```wat
(import "gearbox:economy.read" "country_monument_upkeep" (func $x (param i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |

**Returns** `f64`.

What those slots cost per turn, all summed. The n-th active slot costs more than the one before it (50, 75, 125, 200, ...), so this is not slots_used times a price. 0 for an unknown country.

#### `country_monument_next_slot_cost`

```wat
(import "gearbox:economy.read" "country_monument_next_slot_cost" (func $x (param i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |

**Returns** `f64`.

What switching on one more monument would add to the per-turn upkeep -- the price of the next slot. 0 for an unknown country.

#### `country_sector_tax`

```wat
(import "gearbox:economy.read" "country_sector_tax" (func $x (param i32 i32 i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `resource` | `i32` | pointer into your linear memory |
| `resource_len` | `i32` | byte length |

**Returns** `f64`.

The sector tax IN FORCE on a speciality, in percent: positive is a tax, negative a subsidy. It walks toward the target a few points a turn rather than jumping, and it is clamped to what the country's doctrines allow today. `resource` is one of the five speciality sectors -- "oil", "gold", "metal", "rubber", "gemstones", the spelling province_resource uses; case does not matter. 0 for an unknown country or sector.

#### `country_sector_tax_target`

```wat
(import "gearbox:economy.read" "country_sector_tax_target" (func $x (param i32 i32 i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `resource` | `i32` | pointer into your linear memory |
| `resource_len` | `i32` | byte length |

**Returns** `f64`.

The sector tax the country has SET, in percent, which the rate in force is moving toward. It can sit outside today's room if a doctrine narrowed it since; the rate in force is what is charged. `resource` is one of the five speciality sectors -- "oil", "gold", "metal", "rubber", "gemstones", the spelling province_resource uses; case does not matter. 0 for an unknown country or sector.

#### `country_sector_tax_room`

```wat
(import "gearbox:economy.read" "country_sector_tax_room" (func $x (param i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |

**Returns** `f64`.

The highest sector tax this country's doctrines allow, in percent. 0 for an unknown country.

#### `country_sector_subsidy_room`

```wat
(import "gearbox:economy.read" "country_sector_subsidy_room" (func $x (param i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |

**Returns** `f64`.

The deepest sector subsidy this country's doctrines allow, in percent, as a positive number: a subsidy may go down to minus this. 0 for an unknown country.

#### `goods_economy_on`

```wat
(import "gearbox:economy.read" "goods_economy_on" (func $x (result i32)))
```

**Returns** `i32` — 0 or 1.

1 when this world runs the goods economy -- factories make goods, deposits yield raw materials, and both are stockpiled. 0 when it is the money economy, in which case every stock, demand and shortfall read is 0 and living standards read 1.

#### `country_good_stock`

```wat
(import "gearbox:economy.read" "country_good_stock" (func $x (param i32 i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `good` | `i32` | see [good](#enums) |

**Returns** `f64`.

How much of a good this country has stockpiled. 0 for an unknown country or good, and outside the goods economy.

#### `country_raw_stock`

```wat
(import "gearbox:economy.read" "country_raw_stock" (func $x (param i32 i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `raw` | `i32` | see [raw](#enums) |

**Returns** `f64`.

How much of a raw material this country has stockpiled. Gold is not a raw material -- it stays money. 0 for an unknown country or material, and outside the goods economy.

#### `country_good_demand`

```wat
(import "gearbox:economy.read" "country_good_demand" (func $x (param i32 i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `good` | `i32` | see [good](#enums) |

**Returns** `f64`.

What this country needs of a good this turn: for consumer goods, what its population wants; for the other three, the reserve the economy recorded last turn. The same figure country_good_shortfall subtracts the stock from. 0 for an unknown country or good, and outside the goods economy.

#### `country_good_shortfall`

```wat
(import "gearbox:economy.read" "country_good_shortfall" (func $x (param i32 i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `good` | `i32` | see [good](#enums) |

**Returns** `f64`.

How short this country is of a good this turn: demand minus stock, never below 0. The number the economy's own allocator and the AI's trade valuation read. 0 for an unknown country or good, and outside the goods economy.

#### `country_living_standards`

```wat
(import "gearbox:economy.read" "country_living_standards" (func $x (param i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |

**Returns** `f64`.

Consumer supply over consumer demand last turn: 1 means fed, below 1 short, above 1 a surplus. It feeds unrest and population growth. 1 for a real country with no production record (the money economy, or before the first turn); 0 for an unknown country.

#### `province_output`

```wat
(import "gearbox:economy.read" "province_output" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |

**Returns** `i32` — see [good](#enums).

The good this province's factories are making, as a good -- whether its government directed it or the economy allocated it (province_output_directed tells the two apart). -1 when nothing is assigned, for a province with no industry, and for an unknown province.

#### `province_output_directed`

```wat
(import "gearbox:economy.read" "province_output_directed" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |

**Returns** `i32` — 0 or 1.

1 when a government chose this province's output by hand and it keeps that order until changed; 0 when the economy allocates it each turn, the province has no industry, or it is unknown.

#### `country_directable_factories`

```wat
(import "gearbox:economy.read" "country_directable_factories" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |

**Returns** `i32`.

How many factories this country's government may direct by hand. Its economic compass sets it: a planned economy directs every factory, a free market none. 0 for an unknown country.

#### `country_directed_factories`

```wat
(import "gearbox:economy.read" "country_directed_factories" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |

**Returns** `i32`.

How many of its factories are directed right now. set_province_output refuses a new one once this reaches country_directable_factories. 0 for an unknown country.

#### `country_auto_sell_pct`

```wat
(import "gearbox:economy.read" "country_auto_sell_pct" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |

**Returns** `i32`.

The share of this country's surplus raw materials sold automatically each turn, 0-100: the world's setting scaled down by how planned its economy is. 0 for an unknown country.

#### `country_nationalised`

```wat
(import "gearbox:economy.read" "country_nationalised" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `resource` | `i32` | pointer into your linear memory |
| `resource_len` | `i32` | byte length |

**Returns** `i32` — 0 or 1.

1 when this country holds a speciality sector in state hands. A released sector winds down over turns but reads 0 here from the moment it is released. `resource` is one of the five speciality sectors -- "oil", "gold", "metal", "rubber", "gemstones", the spelling province_resource uses; case does not matter. 0 for an unknown country or sector, and when the nationalisation rules are switched off.

#### `country_nationalisation_cap`

```wat
(import "gearbox:economy.read" "country_nationalisation_cap" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |

**Returns** `i32`.

How many speciality sectors this country may hold in state hands, from its economic compass: 5 at the command end down to 0 at the market end. 0 for an unknown country, and when the rules are off.

### `gearbox:economy.write`

Requires the **Economy.Write** capability.

#### `set_province_industry_level`

```wat
(import "gearbox:economy.write" "set_province_industry_level" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |
| `level` | `i32` | — |

**Returns** `i32` — 0 or 1.

Set a province's industry level, clamped to 0..10. This writes the built level directly and does not charge for it -- it is a scenario-authoring tool, not a build order.

#### `build_monument`

```wat
(import "gearbox:economy.write" "build_monument" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `province` | `i32` | — |
| `kind` | `i32` | see [monument_kind](#enums) |

**Returns** `i32` — 0 or 1.

Build a monument for this country, through the game's own buildMonument: the checks can_build_monument reports, the price taken from the treasury, active on arrival. 1 if it was built, 0 if anything refused it.

#### `upgrade_monument`

```wat
(import "gearbox:economy.write" "upgrade_monument" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `province` | `i32` | — |

**Returns** `i32` — 0 or 1.

Raise this country's monument in a province one level, paying for it. 0 if the province holds no monument of this country's, it is at its top level, or the treasury cannot cover it.

#### `dismantle_monument`

```wat
(import "gearbox:economy.write" "dismantle_monument" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `province` | `i32` | — |

**Returns** `i32` — 0 or 1.

Take down this country's monument in a province. That costs money too -- a flat 50 -- so 0 if the treasury cannot cover it, or the province holds no monument of this country's.

#### `set_monument_active`

```wat
(import "gearbox:economy.write" "set_monument_active" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `province` | `i32` | — |
| `active` | `i32` | 0 or 1 |

**Returns** `i32` — 0 or 1.

Switch this country's monument on or off. Off frees its slot and stops its effect entirely; on takes a slot again. 1 if it is now in the requested state (including already being so), 0 if the province holds no monument of this country's.

#### `move_monument`

```wat
(import "gearbox:economy.write" "move_monument" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `from_province` | `i32` | — |
| `to_province` | `i32` | — |

**Returns** `i32` — 0 or 1.

Move one of the movable kinds (defence_corporation, signals_directorate) to any province this country holds that has none, paying the move price. 0 for a kind that cannot move, a destination that is taken, not the country's or (for a coastal kind) inland, or a treasury that cannot cover it.

#### `set_country_sector_tax`

```wat
(import "gearbox:economy.write" "set_country_sector_tax" (func $x (param i32 i32 i32 f64) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `resource` | `i32` | pointer into your linear memory |
| `resource_len` | `i32` | byte length |
| `percent` | `f64` | — |

**Returns** `i32` — 0 or 1.

Set the TARGET sector tax on a speciality, in percent; negative is a subsidy. Through the game's own setSpecTaxPct: snapped to a multiple of 5 and clamped to the doctrine room, and the rate in force then walks toward it a few points a turn -- nothing is charged differently this turn. `resource` is one of the five speciality sectors -- "oil", "gold", "metal", "rubber", "gemstones", the spelling province_resource uses; case does not matter. 1 when accepted, 0 for an unknown country or sector or a percent that is not a finite number.

#### `set_province_output`

```wat
(import "gearbox:economy.write" "set_province_output" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `province` | `i32` | — |
| `good` | `i32` | see [good](#enums) |

**Returns** `i32` — 0 or 1.

Direct a province's factories to make a good, or pass -1 to hand them back to the economy. Through the game's own setProvinceOutput: the province must be this country's and have industry, and directing a new one is refused once country_directed_factories reaches country_directable_factories (re-directing one already directed is always allowed, and handing back always is). 1 on success.

#### `set_country_nationalised`

```wat
(import "gearbox:economy.write" "set_country_nationalised" (func $x (param i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `resource` | `i32` | pointer into your linear memory |
| `resource_len` | `i32` | byte length |
| `held` | `i32` | 0 or 1 |

**Returns** `i32` — 0 or 1.

Take a speciality sector into state hands, or release it, through the game's own nationalise / releaseNationalised. Taking one is refused when the country is at its cap; a released one winds down over turns rather than stopping. `resource` is one of the five speciality sectors -- "oil", "gold", "metal", "rubber", "gemstones", the spelling province_resource uses; case does not matter. 1 if it is now in the requested state (including already being so); 0 for an unknown country or sector, a full cap, or when the rules are switched off.

### `gearbox:map.write`

Requires the **Map.Write** capability.

#### `morph_province`

```wat
(import "gearbox:map.write" "morph_province" (func $x (param i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | opaque province handle |
| `path_ptr` | `i32` | — |
| `path_len` | `i32` | — |
| `mode` | `i32` | — |

**Returns** `i32`.

Reshape a province while the game runs. The path is an SVG string (M L H V C Q Z) in degrees -- x longitude, y latitude. The pixels it covers join the province; mode 0 moves the national border with them, mode 1 keeps the reshape inside the province's own country. Recorded in the turn delta, so it persists in saves and reaches every client, and logged as province:<id>:shape.

#### `terrain`

```wat
(import "gearbox:map.write" "terrain" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `to_land` | `i32` | 0 or 1 |
| `path_ptr` | `i32` | — |
| `path_len` | `i32` | — |

**Returns** `i32`.

Raise sea to land (to_land 1) or sink land to sea (0) over an SVG path, same format as morph_province. Sinking also clears any province on those pixels; raised sea is bare land until a morph puts a province on it. Recorded in the turn delta and logged as terrain:land or terrain:sea.

### `gearbox:mapeditor`

Requires the **MapEditor** capability.

#### `editor_active`

```wat
(import "gearbox:mapeditor" "editor_active" (func $x (result i32)))
```

**Returns** `i32` — 0 or 1.

Whether the map editor is open with a project loaded. EVERY OTHER CALL IN THIS MODULE returns 0 or an empty string when this is 0, including from inside a running game: the data behind them is an editor project, and a game does not have one. Check this first.

#### `editor_province_count`

```wat
(import "gearbox:mapeditor" "editor_province_count" (func $x (result i32)))
```

**Returns** `i32`.

How many provinces the open project has. Returns a neutral value unless the map editor is open with a project loaded -- see mapeditor/active.

#### `editor_province_at`

```wat
(import "gearbox:mapeditor" "editor_province_at" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `index` | `i32` | — |

**Returns** `i32`.

The province id at `index`, in ascending id order, or 0xFFFFFFFF past the end. Returns a neutral value unless the map editor is open with a project loaded -- see mapeditor/active.

#### `editor_province_population`

```wat
(import "gearbox:mapeditor" "editor_province_population" (func $x (param i32) (result i64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |

**Returns** `i64`.

Population. Returns a neutral value unless the map editor is open with a project loaded -- see mapeditor/active.

#### `editor_province_industry_level`

```wat
(import "gearbox:mapeditor" "editor_province_industry_level" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |

**Returns** `i32`.

Industry level, 0..10. Returns a neutral value unless the map editor is open with a project loaded -- see mapeditor/active.

#### `editor_province_fortification`

```wat
(import "gearbox:mapeditor" "editor_province_fortification" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |

**Returns** `i32`.

Fortification, 0..5. Returns a neutral value unless the map editor is open with a project loaded -- see mapeditor/active.

#### `editor_province_port_level`

```wat
(import "gearbox:mapeditor" "editor_province_port_level" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |

**Returns** `i32`.

Port level, 0..3. Returns a neutral value unless the map editor is open with a project loaded -- see mapeditor/active.

#### `editor_province_resource`

```wat
(import "gearbox:mapeditor" "editor_province_resource" (func $x (param i32 i32 i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |
| `which` | `i32` | pointer into your linear memory |
| `which_len` | `i32` | byte length |

**Returns** `f64`.

Resource amount, 0..100. `which` is "oil", "gold", "rubber", "gemstones" or "metal". Returns a neutral value unless the map editor is open with a project loaded -- see mapeditor/active.

#### `editor_province_compass_econ`

```wat
(import "gearbox:mapeditor" "editor_province_compass_econ" (func $x (param i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |

**Returns** `f64`.

Province economic compass, -100..100. Returns a neutral value unless the map editor is open with a project loaded -- see mapeditor/active.

#### `editor_province_compass_social`

```wat
(import "gearbox:mapeditor" "editor_province_compass_social" (func $x (param i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |

**Returns** `f64`.

Province social compass, -100..100. Returns a neutral value unless the map editor is open with a project loaded -- see mapeditor/active.

#### `editor_set_province_population`

```wat
(import "gearbox:mapeditor" "editor_set_province_population" (func $x (param i32 i64) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |
| `value` | `i64` | — |

**Returns** `i32` — 0 or 1.

Set population, clamped to 0..2e9. Writes the SAME per-province data the editor's own tools write, so it saves, exports and shows up in the unsaved-changes prompt like any other edit. A province the project does not have is refused rather than created: data without a shape on the province bitmap exports a map the game cannot load.

#### `editor_set_province_industry_level`

```wat
(import "gearbox:mapeditor" "editor_set_province_industry_level" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |
| `level` | `i32` | — |

**Returns** `i32` — 0 or 1.

Set industry level, clamped to 0..10. Writes the SAME per-province data the editor's own tools write, so it saves, exports and shows up in the unsaved-changes prompt like any other edit. A province the project does not have is refused rather than created: data without a shape on the province bitmap exports a map the game cannot load.

#### `editor_set_province_fortification`

```wat
(import "gearbox:mapeditor" "editor_set_province_fortification" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |
| `level` | `i32` | — |

**Returns** `i32` — 0 or 1.

Set fortification, clamped to 0..5. Writes the SAME per-province data the editor's own tools write, so it saves, exports and shows up in the unsaved-changes prompt like any other edit. A province the project does not have is refused rather than created: data without a shape on the province bitmap exports a map the game cannot load.

#### `editor_set_province_port_level`

```wat
(import "gearbox:mapeditor" "editor_set_province_port_level" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |
| `level` | `i32` | — |

**Returns** `i32` — 0 or 1.

Set port level, clamped to 0..3. Writes the SAME per-province data the editor's own tools write, so it saves, exports and shows up in the unsaved-changes prompt like any other edit. A province the project does not have is refused rather than created: data without a shape on the province bitmap exports a map the game cannot load.

#### `editor_set_province_resource`

```wat
(import "gearbox:mapeditor" "editor_set_province_resource" (func $x (param i32 i32 i32 f64) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |
| `which` | `i32` | pointer into your linear memory |
| `which_len` | `i32` | byte length |
| `amount` | `f64` | — |

**Returns** `i32` — 0 or 1.

Set a resource amount, clamped to 0..100. An unrecognised name is refused rather than silently mapped onto oil. Writes the SAME per-province data the editor's own tools write, so it saves, exports and shows up in the unsaved-changes prompt like any other edit. A province the project does not have is refused rather than created: data without a shape on the province bitmap exports a map the game cannot load.

#### `editor_set_province_compass`

```wat
(import "gearbox:mapeditor" "editor_set_province_compass" (func $x (param i32 f64 f64) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | — |
| `econ` | `f64` | — |
| `social` | `f64` | — |

**Returns** `i32` — 0 or 1.

Set both compass axes, each clamped to -100..100. Writes the SAME per-province data the editor's own tools write, so it saves, exports and shows up in the unsaved-changes prompt like any other edit. A province the project does not have is refused rather than created: data without a shape on the province bitmap exports a map the game cannot load.

#### `editor_map_name`

```wat
(import "gearbox:mapeditor" "editor_map_name" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `buf` | `i32` | pointer into your linear memory |
| `cap` | `i32` | byte length |

**Returns** `i32` — byte length.

The project's map name. Two-call sizing: call with cap 0 to learn the length, allocate, call again. Returns the full length either way; the copy is truncated to cap.

#### `editor_set_map_name`

```wat
(import "gearbox:mapeditor" "editor_set_map_name" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `name` | `i32` | pointer into your linear memory |
| `name_len` | `i32` | byte length |

**Returns** `i32` — 0 or 1.

Rename the map. Refused if empty or over 96 bytes.

#### `editor_set_author`

```wat
(import "gearbox:mapeditor" "editor_set_author" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `author` | `i32` | pointer into your linear memory |
| `author_len` | `i32` | byte length |

**Returns** `i32` — 0 or 1.

Set the author recorded in the exported .odmap. Up to 96 bytes.

#### `editor_set_license`

```wat
(import "gearbox:mapeditor" "editor_set_license" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `license` | `i32` | pointer into your linear memory |
| `license_len` | `i32` | byte length |

**Returns** `i32` — 0 or 1.

Set the licence recorded in the exported .odmap. Up to 96 bytes.

### `gearbox:neural.decide`

Requires the **Neural.Decide** capability.

#### `action_valid`

```wat
(import "gearbox:neural.decide" "action_valid" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `module` | `i32` | — |
| `buf` | `i32` | pointer into your linear memory |
| `cap` | `i32` | byte length |

**Returns** `i32`.

Which actions the host will accept for this module right now, one byte per action: 1 legal, 0 not. Two-call sizing, like every other copy here. MEANINGFUL ONLY INSIDE mod_ai_choose, because a legality mask is a fact about a decision in progress; outside one it returns 0 and writes nothing. Choosing an action whose byte is 0 is the same as deciding nothing -- the host keeps its own choice, because an illegal action is not a move it can make.

### `gearbox:core.protected`

Requires the **Core.Protected** capability.

#### `process_bytes`

```wat
(import "gearbox:core.protected" "process_bytes" (func $x (result i64)))
```

**Returns** `i64`.

Resident memory the whole game is using, in bytes. 0 where the platform does not report it -- Windows and the web build both return 0 today, and 0 means UNKNOWN rather than 'no memory'.\n\nTHIS IS A FACT ABOUT THE MACHINE, not about the game, which is why it needs its own capability. Every other reading a mod can take is deliberately opaque about the host.

#### `image_bytes`

```wat
(import "gearbox:core.protected" "image_bytes" (func $x (result i64)))
```

**Returns** `i64`.

How large the game's own executable is on disk, in bytes. 0 if it cannot be determined. Useful to a mod that reports build size or checks it is running against the build it expects; useless for anything else, which is the point.

#### `mod_count`

```wat
(import "gearbox:core.protected" "mod_count" (func $x (result i32)))
```

**Returns** `i32`.

How many mods are INSTALLED, enabled or not. A compatibility checker needs to see the mod it conflicts with even when that mod is switched off, because switching it on is what breaks things.

#### `mod_id`

```wat
(import "gearbox:core.protected" "mod_id" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `index` | `i32` | — |
| `buf` | `i32` | pointer into your linear memory |
| `cap` | `i32` | byte length |

**Returns** `i32` — byte length.

The installed mod's manifest id -- the stable one, safe to compare. Two-call sizing: call with cap 0 to learn the length, allocate, call again.

#### `mod_name`

```wat
(import "gearbox:core.protected" "mod_name" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `index` | `i32` | — |
| `buf` | `i32` | pointer into your linear memory |
| `cap` | `i32` | byte length |

**Returns** `i32` — byte length.

Its display name, which is for showing a player and NOT for matching on: it is author-chosen, may be translated, and two mods may share one. Match on mod_id.

### `gearbox:country`

Requires the **Country** capability.

#### `field_add`

```wat
(import "gearbox:country" "field_add" (func $x (param i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `name` | `i32` | pointer into your linear memory |
| `name_len` | `i32` | byte length |
| `mode` | `i32` | see [field_mode](#enums) |
| `type` | `i32` | see [field_type](#enums) |

**Returns** `i32` — 0 or 1.

Declare a field on every country. mode 0 HOLLOW, 1 PERSIST; type 0 number, 1 text.

PERSIST is written into the save and read back. HOLLOW is not: the mod redeclares it on every load and fills it from whatever it can recompute, which is right for a cache and wrong for anything a player would be upset to lose.

Redeclaring the same field identically SUCCEEDS -- that is what a hollow field does on every load. Redeclaring it with a different type fails, because the values already stored are of the old one. Refused for an empty name, a name over 64 bytes, or one containing anything but printable ASCII.

#### `field_remove`

```wat
(import "gearbox:country" "field_remove" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `name` | `i32` | pointer into your linear memory |
| `name_len` | `i32` | byte length |

**Returns** `i32` — 0 or 1.

Forget one of YOUR fields and every country's value for it. Returns whether it existed. A mod cannot remove another mod's field: fields are keyed by (mod, name), so two mods may both add a field called morale and neither can see the other's.

#### `field_has`

```wat
(import "gearbox:country" "field_has" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `name` | `i32` | pointer into your linear memory |
| `name_len` | `i32` | byte length |

**Returns** `i32` — 0 or 1.

Whether you have declared this field AND own it right now. False for a field read back from a save whose mod is not loaded -- such a field is inert, though its values are kept.

#### `field_count`

```wat
(import "gearbox:country" "field_count" (func $x (result i32)))
```

**Returns** `i32`.

How many fields YOU have declared. Not how many exist: another mod's fields are not yours to enumerate.

#### `field_name`

```wat
(import "gearbox:country" "field_name" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `index` | `i32` | — |
| `buf` | `i32` | pointer into your linear memory |
| `cap` | `i32` | byte length |

**Returns** `i32` — byte length.

The name of your field at index, sorted by name so the order does not shift between runs. Two-call sizing.

#### `set_number`

```wat
(import "gearbox:country" "set_number" (func $x (param i32 i32 i32 f64) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `name` | `i32` | pointer into your linear memory |
| `name_len` | `i32` | byte length |
| `country` | `i32` | opaque country handle |
| `value` | `f64` | — |

**Returns** `i32` — 0 or 1.

Set a country's value for one of your NUMBER fields. Refused if the field is text, was never declared, or belongs to a mod that is not loaded.

#### `get_number`

```wat
(import "gearbox:country" "get_number" (func $x (param i32 i32 i32) (result f64)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `name` | `i32` | pointer into your linear memory |
| `name_len` | `i32` | byte length |
| `country` | `i32` | opaque country handle |

**Returns** `f64`.

A country's value, or 0 when the field or the country has none. 0 is a real value too, so a mod that needs to tell unset from zero should keep its own sentinel.

#### `set_text`

```wat
(import "gearbox:country" "set_text" (func $x (param i32 i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `name` | `i32` | pointer into your linear memory |
| `name_len` | `i32` | byte length |
| `country` | `i32` | opaque country handle |
| `value` | `i32` | pointer into your linear memory |
| `value_len` | `i32` | byte length |

**Returns** `i32` — 0 or 1.

Set a country's value for one of your TEXT fields.

#### `get_text`

```wat
(import "gearbox:country" "get_text" (func $x (param i32 i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `name` | `i32` | pointer into your linear memory |
| `name_len` | `i32` | byte length |
| `country` | `i32` | opaque country handle |
| `buf` | `i32` | pointer into your linear memory |
| `cap` | `i32` | byte length |

**Returns** `i32` — byte length.

A country's text value, or empty. Two-call sizing.

### `gearbox:scripts`

Requires the **Scripts** capability.

#### `command_add`

```wat
(import "gearbox:scripts" "command_add" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `name` | `i32` | pointer into your linear memory |
| `name_len` | `i32` | byte length |

**Returns** `i32` — 0 or 1.

Claim a command name in the map script language. A script line beginning with it is then handed to your mod_script_command export, whole.

FIRST COME. A script writes `reinforce FRA 3`, not a mod id and a colon, so the name is global: the first mod to claim it keeps it and the second gets false rather than a silent overwrite, which would make the meaning of a line depend on load order. Re-claiming your own succeeds, because a mod redeclares its commands on every load.

The language's own keywords are refused. A mod that could register `if` or `set` would take over every script in the game -- including maps that never asked for it, since scripts ship inside .odmap files and mods are enabled globally. Names must be an identifier: a letter, then letters, digits or underscores, up to 48 bytes.

#### `command_remove`

```wat
(import "gearbox:scripts" "command_remove" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `name` | `i32` | pointer into your linear memory |
| `name_len` | `i32` | byte length |

**Returns** `i32` — 0 or 1.

Give up one of your own commands. False if it was not yours -- a mod cannot unregister another mod's.

#### `command_count`

```wat
(import "gearbox:scripts" "command_count" (func $x (result i32)))
```

**Returns** `i32`.

How many commands YOU have claimed.

#### `command_name`

```wat
(import "gearbox:scripts" "command_name" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `index` | `i32` | — |
| `buf` | `i32` | pointer into your linear memory |
| `cap` | `i32` | byte length |

**Returns** `i32` — byte length.

The name of your command at index, sorted. Two-call sizing.

#### `command_text`

```wat
(import "gearbox:scripts" "command_text" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `buf` | `i32` | pointer into your linear memory |
| `cap` | `i32` | byte length |

**Returns** `i32` — byte length.

Inside mod_script_command: which of your commands the script ran. Empty outside that call -- there is no command then, and reporting the last one would be a stale answer that looks like a live one. Two-call sizing.

#### `command_args`

```wat
(import "gearbox:scripts" "command_args" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `buf` | `i32` | pointer into your linear memory |
| `cap` | `i32` | byte length |

**Returns** `i32` — byte length.

Inside mod_script_command: the rest of the script line, verbatim -- unparsed and untrimmed, because your command knows its own grammar and the engine does not. Empty outside that call. Two-call sizing.

### `gearbox:render`

Requires the **Render** capability.

#### `province_tint`

```wat
(import "gearbox:render" "province_tint" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | opaque province handle |
| `rgba` | `i32` | — |

**Returns** `i32` — 0 or 1.

Tint a province on the map. rgba is 0xRRGGBBAA.

AN ALPHA OF ZERO REMOVES THE TINT. One call does set and clear, so a fading effect that paints transparent every frame cannot grow the list forever -- which is what a separate clear call invites.

Returns false when you are already holding the maximum (4096 tints per mod, which is every province on the largest map twice over). A refusal rather than a slower game: a mod's mistake should not be paid for in frame time by a player who cannot see why.

#### `province_label`

```wat
(import "gearbox:render" "province_label" (func $x (param i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `province` | `i32` | opaque province handle |
| `text` | `i32` | pointer into your linear memory |
| `text_len` | `i32` | byte length |
| `rgba` | `i32` | — |

**Returns** `i32` — 0 or 1.

Put a short label at a province. Empty text, or an alpha of zero, removes it.

Truncated at 48 characters and stripped of control characters rather than refused: a label one character too long is a cosmetic mistake, and failing the call would have an author debugging a silent nothing instead of seeing a clipped word. 512 labels per mod.

#### `clear`

```wat
(import "gearbox:render" "clear" (func $x (result i32)))
```

**Returns** `i32` — 0 or 1.

Drop every tint and label YOU have drawn. A mod cannot clear another mod's -- and unloading a mod clears its own automatically, because a mark left behind by a mod that is no longer running is indistinguishable from the game being wrong.

#### `tint_count`

```wat
(import "gearbox:render" "tint_count" (func $x (result i32)))
```

**Returns** `i32`.

How many tints you are currently holding.

#### `label_count`

```wat
(import "gearbox:render" "label_count" (func $x (result i32)))
```

**Returns** `i32`.

How many labels you are currently holding.

### `gearbox:shaders`

Requires the **Shaders** capability.

#### `set_effect`

```wat
(import "gearbox:shaders" "set_effect" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `target` | `i32` | see [shader_target](#enums) |
| `effect` | `i32` | see [shader_effect](#enums) |
| `permille` | `i32` | — |

**Returns** `i32` — 0 or 1.

Ask for one of the host's effects on a target. permille is 0..1000 and means something different per effect -- 0..360 degrees of hue, 0..2x saturation where 500 is unchanged, none..full for vignette and grain, for HUE_CYCLE a SPEED (0 to half a turn of the wheel per second), and for WOBBLE an AMPLITUDE -- how far the image is pushed around.

WOBBLE on the SCREEN target is capped well below a control's height, and the reason is worth knowing: it moves PIXELS, not hit boxes. A button drawn away from itself still answers where it really is, so the host will not let the interface lie about itself by more than a few pixels, whatever you pass.

HUE_CYCLE is the one to reach for if you want movement, because mod_draw_panel is the only per-frame export there is: without it, a mod that wants a rolling colour has to register a panel purely to use as a clock. Set the speed once and the host turns the wheel, which also means the rate is the host's and no mod can ask for a faster one. Out of range is CLAMPED, not refused: a value one past the end is an arithmetic slip, and failing the call would have you debugging a silent nothing.

Returns false when the target or effect is not one this host has (ask supported() first), or when ANOTHER MOD already holds that target. A target has one owner, first to claim it, because two mods tinting one layer produce a picture neither of them wrote and neither can debug. Within your target you may set every effect; they compose into one pass.

WHAT YOU ASK FOR IS NOT WHAT IS DRAWN THIS FRAME. The host moves the rendered value toward yours at a bounded rate, so a value that jumps every frame comes out as a fade. That is the photosensitivity guarantee and it is not negotiable: write the effect you want and let it arrive.

A player can also switch screen effects off. The call still succeeds and nothing here tells you which it was -- if you could tell, you could route round it.

#### `clear`

```wat
(import "gearbox:shaders" "clear" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `target` | `i32` | see [shader_target](#enums) |

**Returns** `i32` — 0 or 1.

Release a target. It fades back to neutral rather than snapping, and another mod may claim it at once. You cannot clear a target you do not hold, and unloading clears yours automatically -- an effect left behind by a mod that is no longer running is indistinguishable, to a player, from the game being broken.

#### `supported`

```wat
(import "gearbox:shaders" "supported" (func $x (param i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `target` | `i32` | see [shader_target](#enums) |
| `effect` | `i32` | see [shader_effect](#enums) |

**Returns** `i32` — 0 or 1.

Whether this host has that target and that effect. The lists grow by release, so ask rather than assuming: a mod that checks can fall back to what an older host does have instead of discovering refusals one call at a time. It says nothing about whether anything is being drawn -- on a server, as with audio, there is nobody to draw to.

### `gearbox:content`

Requires the **Content** capability.

#### `add`

```wat
(import "gearbox:content" "add" (func $x (param i32 i32 i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `kind` | `i32` | see [content_kind](#enums) |
| `id` | `i32` | pointer into your linear memory |
| `id_len` | `i32` | byte length |
| `json` | `i32` | pointer into your linear memory |
| `json_len` | `i32` | byte length |
| `mode` | `i32` | see [content_mode](#enums) |

**Returns** `i32` — 0 or 1.

Add or replace one entry in a catalogue. kind 0 doctrine, 1 research, 2 troop type, 3 artillery, 4 district law. mode 0 HOLLOW, 1 PERSIST.

The definition is the SAME JSON the game's own data file uses, and goes through the same parser -- not a second reading of the same fields, which is how 'it works from the file but not from the mod' is made.

AI VISIBILITY IS A FIELD IN THE JSON: "aiVisible": true. It defaults to FALSE, because content the AI was never trained against should not start appearing in its options. For RESEARCH it matters more than it looks -- the tree feeds the neural feature vector, so a visible node changes the shape of the model's input and a model whose parent no longer matches is silently re-initialised.

PERSIST writes the definition into the save, so a world played with your doctrine keeps knowing what that doctrine was after your mod is uninstalled -- otherwise the country still holds the id and nothing can say what it did. HOLLOW is redeclared every load.

Ids are GLOBAL within a catalogue, unlike country fields: a country holds a doctrine by id and a save records it that way, so two meanings for one id would make a save ambiguous. Another mod's id is refused. Lower-case letters, digits, underscore and at most one colon, 64 bytes.

#### `count`

```wat
(import "gearbox:content" "count" (func $x (param i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `kind` | `i32` | see [content_kind](#enums) |

**Returns** `i32`.

How many entries of this kind YOU have added.

#### `id_at`

```wat
(import "gearbox:content" "id_at" (func $x (param i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `kind` | `i32` | see [content_kind](#enums) |
| `index` | `i32` | — |
| `buf` | `i32` | pointer into your linear memory |
| `cap` | `i32` | byte length |

**Returns** `i32` — byte length.

The id of your entry at index within a kind, sorted. Two-call sizing.

#### `owner_of`

```wat
(import "gearbox:content" "owner_of" (func $x (param i32 i32 i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `kind` | `i32` | see [content_kind](#enums) |
| `id` | `i32` | pointer into your linear memory |
| `id_len` | `i32` | byte length |
| `buf` | `i32` | pointer into your linear memory |
| `cap` | `i32` | byte length |

**Returns** `i32` — byte length.

Which mod owns an id in a catalogue, or empty if nobody does. Lets a mod check whether the content it is about to add already exists -- including content another mod added, which is the collision it cannot otherwise see coming.

#### `remove`

```wat
(import "gearbox:content" "remove" (func $x (param i32 i32 i32) (result i32)))
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `kind` | `i32` | see [content_kind](#enums) |
| `id` | `i32` | pointer into your linear memory |
| `id_len` | `i32` | byte length |

**Returns** `i32` — 0 or 1.

Remove one of your own entries. False if it was not yours.

## Exports

Only `mod_load` is mandatory. A missing optional export is simply not
called — it is not an error.

### `mod_load`

```wat
(func (export "mod_load") (result i32) ...)
```

**Required:** yes.  **Capability:** none

Called once when your mod is enabled, before anything else. Return 0 to accept the load; non-zero refuses it and the value is shown to the user. There is no autorun, so this runs every session the user enables you -- never assume prior state.

### `mod_unload`

```wat
(func (export "mod_unload") ...)
```

**Required:** no.  **Capability:** none

Called when disabled, reloaded, or at shutdown. Release what you hold. Your state does not survive a reload and there is no hook to serialise it.

### `mod_pre_turn`

```wat
(func (export "mod_pre_turn") (param i32) ...)
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `turn` | `i32` | — |

**Required:** no.  **Capability:** `GameProcess`

Called before the host processes a turn. Only invoked if GameProcess is granted.

### `mod_post_turn`

```wat
(func (export "mod_post_turn") (param i32) ...)
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `turn` | `i32` | — |

**Required:** no.  **Capability:** `GameProcess`

Called after the host processes a turn. Only invoked if GameProcess is granted.

### `mod_draw_panel`

```wat
(func (export "mod_draw_panel") (param i32 i32 i32) ...)
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `panel` | `i32` | opaque panel handle |
| `width` | `i32` | — |
| `height` | `i32` | — |

**Required:** no.  **Capability:** `UI`

Called once per frame per visible panel you registered. Never called when headless. Re-issue all your draw calls every frame; the command list is cleared between frames.

### `mod_ai_choose`

```wat
(func (export "mod_ai_choose") (param i32 i32) (result i32) ...)
```

| Parameter | Wire type | Meaning |
|---|---|---|
| `country` | `i32` | — |
| `module` | `i32` | — |

**Required:** no.  **Capability:** `Neural.Decide`

Choose this country's action for one of the AI's decision modules, in place of the built-in AI. Called once per AI country per module per turn, and only if Neural.Decide is granted. Read the position with neural.features() and the legal moves with neural.decide.action_valid(); return an action index in [0, action_count(module)). Return GEARBOX_INVALID to decide nothing this time, which is not a failure -- the built-in AI chooses instead, so a mod may answer only the turns it has an opinion about. An out-of-range or illegal answer is treated the same way. The host keeps the last word either way: whatever is returned is still put through the same legality and execution path as its own choice, so this changes WHICH legal move is made and never what a legal move is.

### `mod_script_command`

```wat
(func (export "mod_script_command") (result i32) ...)
```

**Required:** no.  **Capability:** none

Called when a map script runs a command you claimed with command_add. Read which one with scripts.command_text and its arguments with scripts.command_args -- the rest of the line verbatim, unparsed and untrimmed, because your command knows its own grammar and the engine does not. Return 1 if you handled it; 0 reports "Unknown command" to the script author, which is the right answer for arguments you cannot make sense of.

## The `env` struct

`28` bytes on wasm32. **Layout is part of the ABI:**
fields are only ever appended, never reordered or resized.

Write your own struct size into `size` *before* calling `env`. The host
writes at most that many bytes, so a mod built against an older, smaller
struct is safe against a newer host that has appended fields.

| Offset | Field | Type | Meaning |
|---|---|---|---|
| 0 | `size` | `u32` | You write sizeof(gearbox_env_t) here before calling env |
| 4 | `gearbox_major` | `u32` | — |
| 8 | `gearbox_minor` | `u32` | — |
| 12 | `host_version` | `u32` | (major<<16)|(minor<<8)|patch |
| 16 | `platform` | `u8` | enum:platform |
| 17 | `is_web` | `u8` | 1 under Emscripten. Fuel is NOT enforced there. |
| 18 | `is_headless` | `u8` | 1 when there is no renderer. UI imports no-op. |
| 19 | `net_role` | `u8` | enum:net_role. 0 in singleplayer, which is what an older mod reading this byte as reserved already saw. |
| 20 | `screen_w` | `u32` | 0 when headless |
| 24 | `screen_h` | `u32` | 0 when headless |

## Enums

**`log_level`** — `TRACE` = 0, `INFO` = 1, `WARN` = 2, `ERROR` = 3

**`platform`** — `UNKNOWN` = 0, `WINDOWS` = 1, `MACOS` = 2, `LINUX` = 3, `WEB` = 4

**`net_role`** — `STANDALONE` = 0, `CLIENT` = 1, `SERVER` = 2, `HOST_PLAYER` = 3

**`disclosure_field`** — `EXPENSES` = 0, `DOCTRINES` = 1, `TREASURY` = 2, `DISTRICT_LAWS` = 3

**`ai_stance`** — `EXPAND` = 0, `CONSOLIDATE` = 1, `DEFEND` = 2, `DEVELOP` = 3

**`field_mode`** — `hollow` = 0, `persist` = 1

**`field_type`** — `number` = 0, `text` = 1

**`content_kind`** — `doctrine` = 0, `research` = 1, `troop` = 2, `artillery` = 3, `district_law` = 4

**`content_mode`** — `hollow` = 0, `persist` = 1

**`monument_kind`** — `$comment` = Appended to, never reordered: a save and this ABI both store the index., `university` = 0, `megacity` = 1, `missile_silo` = 2, `defence_corporation` = 3, `factory_conglomerate` = 4, `air_defence` = 5, `strategic_reserve` = 6, `grand_exchange` = 7, `admiralty_yard` = 8, `ministry_of_enlightenment` = 9, `signals_directorate` = 10

**`good`** — `$comment` = Appended to, never reordered. Mirrors GoodId in src/GameStructs.h; a static_assert in src/Game_Mods.cpp fails the build if the two disagree., `consumer` = 0, `machinery` = 1, `fuel` = 2, `munitions` = 3

**`raw`** — `$comment` = Appended to, never reordered. Mirrors RawId in src/GameStructs.h. Gold is not here on purpose: it is money, not an input to anything., `oil` = 0, `metal` = 1, `rubber` = 2, `gemstones` = 3

**`shader_target`** — `$comment` = Appended to, never reordered: a mod passes the index. There is no entry for the interface layer, by design -- see the Shaders note above., `MAP` = 0, `PANEL` = 1, `SCREEN` = 2

**`shader_effect`** — `$comment` = Appended to, never reordered. Mirrors odeffect::Effect in src/ModEffectLayer.h., `HUE_ROTATE` = 0, `SATURATION` = 1, `VIGNETTE` = 2, `GRAIN` = 3, `HUE_CYCLE` = 4, `WOBBLE` = 5

**`military_branch`** — `$comment` = Mirrors odmil::Branch in src/MilitaryBudget.h., `ARMY` = 0, `NAVY` = 1, `AIR` = 2

**`air_structure`** — `$comment` = Mirrors odair::Kind in src/AirStructures.h., `NONE` = 0, `AIRFIELD` = 1, `AA_SITE` = 2

**`air_role`** — `$comment` = Appended to, never reordered. Mirrors odair::Role in src/AirParts.h., `INTERCEPT` = 0, `ESCORT` = 1, `BOMBING` = 2, `SHIP_STRIKE` = 3, `PARADROP` = 4

**`air_mission`** — `$comment` = Appended to, never reordered. Mirrors odair::MissionType in src/AirMissions.h., `PATROL` = 0, `BOMB` = 1, `PARADROP` = 2, `SHIP_STRIKE` = 3, `MONUMENT` = 4

**`troop_stat`** — `$comment` = Appended to, never reordered. The columns of TroopCost in src/BuildCosts.h., `MONEY` = 0, `MUNITIONS` = 1, `MANPOWER` = 2, `FRONTAGE` = 3, `ATTACK` = 4, `DEFENCE` = 5, `FUEL` = 6

**`assault_outcome`** — `$comment` = Appended to, never reordered. Game::AssaultForecast., `NO_DEFENDERS` = 0, `CARRIES` = 1, `BATTLE_OPENS` = 2, `REPULSED` = 3

**`battle_side`** — `$comment` = Appended to, never reordered., `ATTACKER` = 0, `DEFENDER` = 1

**`battle_men`** — `$comment` = Appended to, never reordered. Game::BattleRecord., `SENT` = 0, `ENGAGED` = 1, `DEFENDERS` = 2, `SURVIVORS` = 3

## Constants

- `GEARBOX_INVALID` = `0xFFFFFFFF`
- `GEARBOX_MAJOR` = `1`
- `GEARBOX_MINOR` = `7`

## Writing a binding for a language we do not ship

If your language compiles to wasm32 and can declare imports with an
explicit module name, you can bind to this in an afternoon. You need three
things:

1. **Declare the imports.** Whatever your language's syntax is for
   "external function in wasm module X named Y". The module name contains
   a colon (`gearbox:core`), which some toolchains handle awkwardly — check
   that early.
2. **Export `mod_load`** with the exact name, returning `i32`.
3. **Get a pointer and a length out of a string.** Everything else follows.

At the wire level there is nothing else to it. The raw WAT in
[`sdk/wat/`](../sdk/wat) shows exactly what the bytes look like, and
`sdk/abi.json` is machine-readable if you would rather generate the
binding than write it.

Two things that trip people up:

- **Do not import anything else.** A toolchain that emits `env.abort`,
  `wasi_snapshot_preview1.fd_write`, or similar will be refused at load —
  the diagnostic names the offending import. Freestanding/no-std flags are
  usually what you need.
- **Your allocator, if any, is yours.** The host never allocates in your
  memory and never frees anything you pass it.

