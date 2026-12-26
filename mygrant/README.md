# Mygrant

Cross-game multiplayer compatibility layer for Open Doctrines and Greater
Diplomacy 5. Lets an OD client join a GD5 real-time server (ODMCL mode) and a
GD5 client join an OD real-time server (GDMCL mode).

## Architecture

The bridge sits between two game clients/servers and translates wire messages
on the fly:

- **Translation core** (Fahr) — proven-safe field mapping, ID translation,
  numeric scaling. No buffer overflows, no integer overflow, bounds-checked
  ID lookups.
- **OD codec** (C++) — encodes/decodes OD binary frames (WebSocket,
  little-endian, `u16 type | u32 len | payload`)
- **GD5 codec** (C++/Python) — encodes/decodes GD5 JSON frames (TLS TCP,
  big-endian length prefix, JSON envelope)
- **Transport glue** (C++) — WebSocket ↔ TLS TCP termination

## Usage

```
mygrant odmcl --invite "gd5rt:..." --id-map data/default_id_map.json
mygrant gdmcl --server "wss://..." --id-map data/default_id_map.json
```

## Building

```
cmake -B build
cmake --build build
```

Requires a C++17 compiler. The Fahr compiler is optional — without it, the
translation core uses C++ fallback implementations.

## Status

Design phase. See `docs/design/mygrant-design.md` for the full protocol
translation spec.

## License

MIT
