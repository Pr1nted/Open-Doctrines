# Mygrant — Cross-Game Multiplayer Compatibility Layer

**Internal designations:** ODMCL (Open Doctrines), GDMCL (Greater Diplomacy 5)

## Goal

A bidirectional protocol bridge that lets an OD client join a GD5 real-time
server and a GD5 client join an OD real-time server, translating wire messages
on the fly. Each game sees a native peer; neither game's code is modified
beyond loading the bridge library (the same integration pattern as Dragoman).

## Protocol summary

| | OD | GD5 |
|---|---|---|
| Transport | WebSocket (wss://) | Raw TLS TCP socket |
| Framing | `u16 type \| u32 len \| payload` (LE) | `u32 len` (BE) + UTF-8 JSON |
| Message format | Binary (custom structs, NetWriter/NetReader) | JSON envelope `{version, type, payload}` |
| Protocol version | 2 (kNetProtocolVersion) | 1 |
| State sync | .odsv binary deltas (SaveManager) | JSON dict (build_save_dict) |
| Auth | Ed25519 join ticket (account service) | Self-signed EC cert, fingerprint pin, lobby password (PBKDF2) |
| Default port | 27015 (direct) / relay | 38475 |
| Max frame | 16 MB host, 256 KB client | 64 MB host, 8 MB guest |
| Turn model | Rapid (countdown) or Long-form (async) | Countdown (turn_minutes, default 10) |
| Connectivity | Relay (Cloudflare DO), Direct, WebRTC P2P | Direct TLS, LAN broadcast, DigitalOcean relay |
| Invite format | Account-service ticket | `gd5rt:` + base64url JSON `{host, port, session, fingerprint}` |
| Identity | Pairwise pseudonyms (HMAC) | Display name + reconnect token |

## Translation axes

### 1. Transport bridge

The bridge terminates one protocol and speaks the other. Two modes:

**OD-client → GD5-server (ODMCL mode):**
The bridge appears to the OD client as a local OD server (WebSocket on
localhost). It connects upstream to the GD5 server over TLS TCP. The OD client
sends binary frames; the bridge decodes them, translates to GD5 JSON messages,
and forwards. GD5 JSON responses are translated back to OD binary frames.

**GD5-client → OD-server (GDMCL mode):**
The bridge appears to the GD5 client as a local GD5 server (TLS TCP on
localhost with a self-signed cert). It connects upstream to the OD server over
WebSocket. The GD5 client sends JSON frames; the bridge translates to OD
binary and forwards.

### 2. Message mapping

#### Lobby phase

| OD message | GD5 message | Notes |
|---|---|---|
| Hello (1) | join | Bridge fabricates a GD5 join from OD ticket fields |
| Welcome (64) | join response + public_state | |
| ClaimCountry (6) | select_country | Country ID mapping required |
| Ready (3) | set_ready | |
| Roster (68) | public_state.players | Player list diff → full list |
| LobbyState (73) | public_state | |
| Countries (76) | public_state.countries | |
| Chat (4) / ChatFrom (72) | chat / chat_from | |
| Kick (70) | kick | |
| Reject (65) | error / version mismatch | |

#### Turn phase

| OD message | GD5 message | Notes |
|---|---|---|
| TurnBegin (69) | state update (phase=TURN) | |
| Orders (2) | sync_draft + submit | OD sends orders once; GD5 drafts then submits |
| Delta (67) | state update (phase=PROCESSING→TURN) | **Core translation**: .odsv binary → JSON state diff |
| TurnState (85) | state update subfields | Relations, claims, policies |
| Withdraw (9) | unsubmit | |

#### State sync

| OD | GD5 | Notes |
|---|---|---|
| Snapshot/SnapshotZ (66/83) | map_bundle + game_state | Full world: .odsv → JSON state dict |
| Delta (67) | game_state diff | Turn delta: binary → JSON |
| .odsv binary delta fields | JSON dict fields | See field mapping below |

### 3. Entity ID mapping

Province, country, and unit IDs differ between games. Dragoman already solves
this for map conversion; Mygrant reuses the same mapping tables at runtime:

- **Province IDs**: Dragoman's province raster mapping (OD big-endian raster ↔
  GD5 little-endian id_map)
- **Country IDs**: ISO-code-based lookup (both games key countries by ISO 3166)
- **Unit IDs**: Generated per-session; bridge maintains a bidirectional index

### 4. State field mapping

| OD field | GD5 field | Conversion |
|---|---|---|
| province.owner (u16 CID) | province.owner (ISO str) | CID ↔ ISO lookup |
| province.population (u32) | province.population (int) | Direct |
| province.industry_level (u8 0-10) | province.development (int 1-20) | ×2 (OD→GD5), ÷2 (GD5→OD) |
| province.fortification (u8 0-5) | province.fortification (int 1-20) | ×4 (OD→GD5), ÷4 (GD5→OD) |
| province.income (f32) | province.economy (float) | Direct (units may differ) |
| country.compass (-100..100) | country.political_axis (-10..10) | ÷10, ×10 |
| relations.war/ally/guarantee/nap | relations.war/alliance | Flatten: guarantee+NAP → alliance |
| army.count (u32) | army.strength (int) | Direct (scaling TBD) |
| ship fields | unit.naval fields | Type mapping table |

### 5. Features with no counterpart

These are gracefully degraded — the bridge drops or synthesises them:

**OD has, GD5 lacks:**
- Fog of war (per-seat deltas) → send full state
- Ethnic minorities / population actions → omit
- Port levels → flatten to has_port boolean
- Mail (diplomacy letters) → map to chat with prefix
- Mod messages → drop
- Long-form turns → reject (real-time only)
- WebRTC P2P → not bridged (relay/direct only)

**GD5 has, OD lacks:**
- Terrain types → omit
- Research trees (GD5 style) → omit
- Factions → omit
- Tactical battles → auto-resolve
- Air units (GD5 style) → map to OD air system where possible
- Turn time limit display → map to OD TurnBegin deadline

### 6. Auth bridge

The two auth systems are incompatible. The bridge handles this:

**ODMCL mode** (OD client → GD5 server): The bridge strips the Ed25519 ticket
and fabricates a GD5 join with a display name extracted from the OD identity.
The GD5 server sees a normal GD5 client.

**GDMCL mode** (GD5 client → OD server): The bridge receives the GD5 display
name and fabricates a minimal OD Hello with a local-only ticket (no account
service needed for direct connections). The OD server sees a normal OD client.

Relay connections require the native auth of whichever server is being joined.
The bridge cannot fabricate relay tickets — relay mode requires the player to
have an account on the target game's service. Direct and LAN connections work
without this.

## Architecture

```
  OD Client                                          GD5 Server
     │                                                   │
     │  WebSocket (OD binary)                            │
     ▼                                                   │
  ┌──────────────────────────────────────────────┐       │
  │              Mygrant Bridge                  │       │
  │                                              │       │
  │  ┌────────────┐    ┌──────────────────────┐  │       │
  │  │ OD Codec   │◄──►│  Translation Core    │  │       │
  │  │ (C++ lib)  │    │  (Fahr, proven safe) │  │       │
  │  └────────────┘    └──────────────────────┘  │       │
  │                        ▲                     │       │
  │  ┌────────────┐        │                     │       │
  │  │ GD5 Codec  │◄───────┘                     │       │
  │  │ (Python)   │                              │       │
  │  └────────────┘                              │       │
  │       │                                      │       │
  └───────┼──────────────────────────────────────┘       │
          │  TLS TCP (GD5 JSON)                          │
          └──────────────────────────────────────────────┘
```

### Component responsibilities

| Component | Language | Why | Role |
|---|---|---|---|
| **Translation Core** | Fahr | Proven-safe field mapping, no buffer overflows | All value conversions, ID mapping, state diffing, validation |
| **OD Codec** | C++ | Reuses OD's NetReader/NetWriter, links against OD net lib | Encode/decode OD binary frames |
| **GD5 Codec** | Python | GD5 is Python; reuses its JSON schema | Encode/decode GD5 JSON frames |
| **Transport glue** | C++ | Performance-critical socket management | WebSocket ↔ TLS TCP termination |
| **Bridge main** | C++ | Orchestrates codecs + core | Startup, config, connection lifecycle |

### Why Fahr for the core

The translation core is the security-critical component: it processes untrusted
data from two different wire formats and must never produce a malformed message
that could crash either game. Fahr's proven-safe semantics guarantee:

- No buffer overflows in field extraction/packing
- No integer overflow in scale conversions (industry ×2, fort ×4, compass ÷10)
- Bounds checking on all ID lookups (province/country/unit maps)
- No use-after-free in the ID mapping tables
- Termination proof for all translation functions

If Fahr cannot express a particular operation (e.g., TLS socket management,
async I/O), that operation lives in C++ or Python, and the Fahr core is called
only for pure data transformation.

## File structure

```
mygrant/
├── README.md
├── LICENSE                    # MIT (same as Dragoman)
├── CMakeLists.txt             # Builds C++ components, calls Fahr compiler
├── fahr/
│   ├── translate.fahr         # Core translation functions (proven safe)
│   ├── id_map.fahr            # Province/country/unit ID bidirectional maps
│   ├── field_scale.fahr       # Numeric conversions with overflow proofs
│   └── validate.fahr          # Message validation (bounds, required fields)
├── src/
│   ├── main.cpp               # Bridge entry point, config, CLI
│   ├── od_codec.cpp           # OD binary frame encoder/decoder
│   ├── od_codec.h
│   ├── gd5_codec.cpp          # GD5 JSON frame encoder/decoder
│   ├── gd5_codec.h
│   ├── transport.cpp          # WebSocket ↔ TLS TCP bridge
│   ├── transport.h
│   ├── bridge.cpp             # Connection lifecycle, message routing
│   └── bridge.h
├── python/
│   ├── gd5_session.py         # GD5-native session wrapper (for GDMCL mode)
│   └── gd5_state.py           # GD5 state dict builder/parser
├── tests/
│   ├── translate_test.cpp     # Round-trip translation tests
│   ├── id_map_test.fahr       # Fahr-level unit tests
│   ├── field_scale_test.fahr
│   └── integration_test.py    # End-to-end with mock OD + GD5 endpoints
├── docs/
│   └── protocol-diff.md       # This document's operational summary
└── data/
    └── default_id_map.json    # Modern Day province/country ID mapping
```

## Integration with OD (ODMCL)

Same pattern as Dragoman: CMake FetchContent dependency, gated by
`OD_ENABLE_ODMCL`. The bridge runs as a local sidecar process or in-process
thread. OD's `Session` connects to `localhost:<bridge_port>` instead of the
GD5 server directly. The bridge handles the upstream GD5 connection.

```cmake
option(OD_ENABLE_ODMCL "Enable Mygrant compatibility layer" OFF)
if(OD_ENABLE_ODMCL)
  FetchContent_Declare(mygrant GIT_REPOSITORY ... GIT_TAG ...)
  FetchContent_MakeAvailable(mygrant)
  target_link_libraries(OpenDoctrines PRIVATE mygrant::bridge)
endif()
```

## Integration with GD5 (GDMCL)

GD5 is Python. The bridge exposes a Python module (via pybind11 or ctypes for
the C++/Fahr core) that plugs into GD5's `data/multiplayer/realtime/session.py`
as an alternative transport. The GD5 client thinks it is talking to a GD5
server; the bridge translates to OD wire format upstream.

## Safety invariants (enforced by Fahr proofs)

1. **No ID escapes bounds**: every province/country/unit ID lookup is
   bounds-checked; an unknown ID produces a bridge error, never a forwarded
   garbage value
2. **No numeric overflow**: industry ×2 clamped to [0,20], fort ×4 clamped to
   [0,20], compass ÷10 clamped to [-10,10], population clamped to u32 max
3. **No partial messages**: a translation either produces a complete valid
   message or an error; never a half-written frame
4. **Round-trip fidelity**: for every field that exists in both games,
   `decode(encode(x)) == x` within the quantisation step (e.g., industry
   round-trips as ×2÷2 = identity for even values, ±1 for odd)

## Open questions

1. **Map compatibility**: Can a GD5 map play on OD and vice versa? Dragoman
   already converts maps; the question is whether a live game's map can be
   translated mid-session or only at lobby time.
2. **Turn timing**: OD supports both rapid and long-form; GD5 is rapid-only.
   Bridge in ODMCL mode should refuse long-form lobbies.
3. **Relay auth**: Neither game's relay accepts the other's tickets. Direct
   and LAN connections are the initial target; relay support requires
   cooperation from both account services.
4. **Fog of war**: An OD fog game cannot be meaningfully bridged — GD5 has no
   fog concept. The bridge should refuse fog lobbies.
5. **Fahr maturity**: If the Fahr compiler cannot handle the translation core's
   complexity, the fallback is C++ with extensive fuzzing. The file structure
   supports this — `fahr/` and `src/` are independent, and the C++ side can
   call either.
6. **GD5 maintainer agreement**: This design assumes cooperation. The bridge
   is non-invasive (sidecar/library), but the GD5 integration needs a PR
   accepted upstream.
