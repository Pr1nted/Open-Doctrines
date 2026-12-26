// OD binary codec — frame, province, ship, army, research delta encode/decode.
// Matches SaveManager::packTurn / unpackTurn exactly.
// All multi-byte fields are little-endian.
//
// The Mygrant envelope: turn_delta_to_json() emits a self-describing format.
// Field names are the SOURCE game's names, not translated. The receiving side
// maps what it understands and ignores the rest. This means neither game needs
// a Mygrant-aware update to gain fields: add a field to the save format, and
// it appears in the JSON automatically once the codec is updated here.

#include "od_codec.h"
#include <cstring>
#include <cstdio>

namespace mygrant {

// --- helpers -----------------------------------------------------------------

static uint16_t readU16(const uint8_t* p) {
    uint16_t v;
    std::memcpy(&v, p, 2);
    return v;
}

static uint32_t readU32(const uint8_t* p) {
    uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}

static uint64_t readU64(const uint8_t* p) {
    uint64_t lo, hi;
    std::memcpy(&lo, p, 4);
    std::memcpy(&hi, p + 4, 4);
    return (lo & 0xFFFFFFFF) | ((hi & 0xFFFFFFFF) << 32);
}

static float readFloat(const uint8_t* p) {
    float v;
    std::memcpy(&v, p, 4);
    return v;
}

static void writeU16(std::vector<uint8_t>& buf, uint16_t v) {
    buf.push_back(uint8_t(v));
    buf.push_back(uint8_t(v >> 8));
}

static void writeU32(std::vector<uint8_t>& buf, uint32_t v) {
    buf.push_back(uint8_t(v));
    buf.push_back(uint8_t(v >> 8));
    buf.push_back(uint8_t(v >> 16));
    buf.push_back(uint8_t(v >> 24));
}

static void writeFloat(std::vector<uint8_t>& buf, float v) {
    uint8_t tmp[4];
    std::memcpy(tmp, &v, 4);
    buf.insert(buf.end(), tmp, tmp + 4);
}

// --- frame -------------------------------------------------------------------

std::optional<OdFrame> decode_od_frame(const uint8_t* data, size_t len) {
    if (len < 6) return std::nullopt;
    OdFrame f;
    f.type = readU16(data);
    f.length = readU32(data + 2);
    if (f.length > len - 6) return std::nullopt;
    f.payload.assign(data + 6, data + 6 + f.length);
    return f;
}

std::vector<uint8_t> encode_od_frame(const OdFrame& frame) {
    std::vector<uint8_t> buf;
    buf.reserve(6 + frame.payload.size());
    writeU16(buf, frame.type);
    writeU32(buf, static_cast<uint32_t>(frame.payload.size()));
    buf.insert(buf.end(), frame.payload.begin(), frame.payload.end());
    return buf;
}

// --- turn delta header -------------------------------------------------------

std::optional<TurnDeltaHeader> decode_turn_header(const uint8_t* payload, size_t len) {
    if (len < 8) return std::nullopt;
    TurnDeltaHeader h;
    h.turnNumber    = readU16(payload);
    h.provinceCount = readU16(payload + 2);
    h.shipCount     = readU16(payload + 4);
    h.armyCount     = readU16(payload + 6);
    return h;
}

// --- province deltas ---------------------------------------------------------

std::vector<ProvinceDelta> decode_province_deltas(const uint8_t* data, size_t len,
                                                   uint16_t count) {
    std::vector<ProvinceDelta> result;
    result.reserve(count);
    size_t pos = 0;

    for (uint16_t i = 0; i < count; i++) {
        if (pos + 4 > len) break;
        ProvinceDelta d;
        d.id   = readU16(data + pos); pos += 2;
        d.mask = readU16(data + pos); pos += 2;

        if ((d.mask & (1 << 0)) && pos + 2 <= len) {
            d.owner = readU16(data + pos); pos += 2;
        }
        if ((d.mask & (1 << 1)) && pos + 4 <= len) {
            d.population = readU32(data + pos); pos += 4;
        }
        if ((d.mask & (1 << 2)) && pos + 1 <= len) {
            d.industry = data[pos]; pos += 1;
        }
        if ((d.mask & (1 << 3)) && pos + 1 <= len) {
            d.fort = data[pos]; pos += 1;
        }
        if ((d.mask & (1 << 4)) && pos + 4 <= len) {
            d.income = readFloat(data + pos); pos += 4;
        }
        if ((d.mask & (1 << 5)) && pos + 4 <= len) {
            d.resourceIncome = readFloat(data + pos); pos += 4;
        }
        if ((d.mask & (1 << 6)) && pos + 4 <= len) {
            d.popIncome = readFloat(data + pos); pos += 4;
        }
        if ((d.mask & (1 << 7)) && pos + 4 <= len) {
            d.popModifier = readFloat(data + pos); pos += 4;
        }
        if ((d.mask & (1 << 8)) && pos + 1 <= len) {
            d.output = static_cast<int8_t>(data[pos]); pos += 1;
        }

        result.push_back(d);
    }

    return result;
}

// --- ship deltas -------------------------------------------------------------

static std::vector<ShipDelta> decode_ship_deltas(const uint8_t* data, size_t len,
                                                   size_t& pos, uint16_t count) {
    std::vector<ShipDelta> result;
    result.reserve(count);
    for (uint16_t i = 0; i < count; i++) {
        if (pos + 3 > len) break;
        ShipDelta s;
        s.shipIndex = readU16(data + pos); pos += 2;
        s.mask = data[pos]; pos += 1;
        if ((s.mask & (1 << 0)) && pos + 4 <= len) {
            s.lat = readFloat(data + pos); pos += 4;
        }
        if ((s.mask & (1 << 1)) && pos + 4 <= len) {
            s.lon = readFloat(data + pos); pos += 4;
        }
        if ((s.mask & (1 << 2)) && pos + 1 <= len) {
            s.health = data[pos]; pos += 1;
        }
        if ((s.mask & (1 << 3)) && pos + 2 <= len) {
            s.crew = readU16(data + pos); pos += 2;
        }
        if ((s.mask & (1 << 4)) && pos + 2 <= len) {
            s.countryId = readU16(data + pos); pos += 2;
        }
        result.push_back(s);
    }
    return result;
}

// --- army deltas -------------------------------------------------------------

static std::vector<ArmyDelta> decode_army_deltas(const uint8_t* data, size_t len,
                                                   size_t& pos, uint16_t count) {
    std::vector<ArmyDelta> result;
    result.reserve(count);
    for (uint16_t i = 0; i < count; i++) {
        if (pos + 3 > len) break;
        ArmyDelta a;
        a.provinceId = readU16(data + pos); pos += 2;
        uint8_t unitCount = data[pos]; pos += 1;
        for (uint8_t j = 0; j < unitCount; j++) {
            if (pos + 6 > len) break;
            ArmyUnitDelta u;
            u.countryId = readU16(data + pos); pos += 2;
            u.count = readU32(data + pos); pos += 4;
            a.units.push_back(u);
        }
        result.push_back(a);
    }
    return result;
}

// --- full turn decoder -------------------------------------------------------

std::optional<TurnDelta> decode_full_turn(const uint8_t* data, size_t len) {
    if (len < 8) return std::nullopt;

    TurnDelta td;
    td.header.turnNumber    = readU16(data);
    td.header.provinceCount = readU16(data + 2);
    td.header.shipCount     = readU16(data + 4);
    td.header.armyCount     = readU16(data + 6);

    size_t pos = 8;

    // Provinces.
    td.provinces = decode_province_deltas(data + pos, len - pos, td.header.provinceCount);
    // Walk past provinces to find the ship block position.
    for (const auto& p : td.provinces) {
        pos += 4; // id + mask
        if (p.mask & (1 << 0)) pos += 2;
        if (p.mask & (1 << 1)) pos += 4;
        if (p.mask & (1 << 2)) pos += 1;
        if (p.mask & (1 << 3)) pos += 1;
        if (p.mask & (1 << 4)) pos += 4;
        if (p.mask & (1 << 5)) pos += 4;
        if (p.mask & (1 << 6)) pos += 4;
        if (p.mask & (1 << 7)) pos += 4;
        if (p.mask & (1 << 8)) pos += 1;
    }

    // Ships.
    td.ships = decode_ship_deltas(data, len, pos, td.header.shipCount);

    // Armies.
    td.armies = decode_army_deltas(data, len, pos, td.header.armyCount);

    // Trailer: extraFlags + research.
    if (pos < len) {
        td.extraFlags = data[pos]; pos += 1;

        if (pos + 12 <= len) {
            td.researchAllocation = readFloat(data + pos); pos += 4;
            td.pacificationAllocation = readFloat(data + pos); pos += 4;
            uint16_t rawNode = readU16(data + pos); pos += 2;
            td.researchActiveNode = (int16_t)rawNode - 1; // 0 → -1
            td.researchPoints = readU16(data + pos); pos += 2;
        }

        // Wide populations (bit 1).
        if ((td.extraFlags & 0x02) && pos + 2 <= len) {
            uint16_t wideCount = readU16(data + pos); pos += 2;
            for (uint16_t i = 0; i < wideCount && pos + 10 <= len; i++) {
                WidePopulation wp;
                wp.provinceId = readU16(data + pos); pos += 2;
                wp.population = readU64(data + pos); pos += 8;
                td.widePopulations.push_back(wp);
            }
        }

        // Typed armies (bit 2).
        if ((td.extraFlags & 0x04) && pos + 2 <= len) {
            uint16_t typedCount = readU16(data + pos); pos += 2;
            for (uint16_t i = 0; i < typedCount && pos + 3 <= len; i++) {
                TypedArmyDelta ta;
                ta.provinceId = readU16(data + pos); pos += 2;
                uint8_t unitCount = data[pos]; pos += 1;
                for (uint8_t j = 0; j < unitCount && pos + 7 <= len; j++) {
                    TypedArmyUnit u;
                    u.countryId = readU16(data + pos); pos += 2;
                    u.type = data[pos]; pos += 1;
                    u.count = readU32(data + pos); pos += 4;
                    ta.units.push_back(u);
                }
                td.typedArmies.push_back(ta);
            }
        }

        // Research groups (bit 3).
        if ((td.extraFlags & 0x08) && pos + 18 <= len) {
            td.hasResearchGroups = true;
            for (int g = 0; g < 3; g++) {
                uint16_t rawActive = readU16(data + pos); pos += 2;
                uint16_t rawLast   = readU16(data + pos); pos += 2;
                td.researchGroups[g].activeNode = (int16_t)rawActive - 1;
                td.researchGroups[g].lastNode   = (int16_t)rawLast - 1;
                td.researchGroups[g].sharePct = data[pos]; pos += 1;
                td.researchGroups[g].autoAdvance = data[pos] != 0; pos += 1;
            }
        }
    }

    return td;
}

// --- province delta encoder --------------------------------------------------

std::vector<uint8_t> encode_province_deltas(const std::vector<ProvinceDelta>& deltas) {
    std::vector<uint8_t> buf;

    for (const auto& d : deltas) {
        writeU16(buf, d.id);

        uint16_t mask = 0;
        if (d.owner)          mask |= 1 << 0;
        if (d.population)     mask |= 1 << 1;
        if (d.industry)       mask |= 1 << 2;
        if (d.fort)           mask |= 1 << 3;
        if (d.income)         mask |= 1 << 4;
        if (d.resourceIncome) mask |= 1 << 5;
        if (d.popIncome)      mask |= 1 << 6;
        if (d.popModifier)    mask |= 1 << 7;
        if (d.output)         mask |= 1 << 8;
        writeU16(buf, mask);

        if (d.owner)          writeU16(buf, *d.owner);
        if (d.population)     writeU32(buf, *d.population);
        if (d.industry)       buf.push_back(*d.industry);
        if (d.fort)           buf.push_back(*d.fort);
        if (d.income)         writeFloat(buf, *d.income);
        if (d.resourceIncome) writeFloat(buf, *d.resourceIncome);
        if (d.popIncome)      writeFloat(buf, *d.popIncome);
        if (d.popModifier)    writeFloat(buf, *d.popModifier);
        if (d.output)         buf.push_back(static_cast<uint8_t>(*d.output));
    }

    return buf;
}

// --- self-describing JSON (Mygrant envelope) ---------------------------------
//
// The envelope carries source-game field names and raw values. The receiving
// game's adapter maps what it recognises and ignores the rest. Adding a field
// to OD's packTurn and to this emitter is enough — no GD5 change needed unless
// GD5 wants to display the new field.
//
// Format:
//   {"mygrant":1, "source":"od", "turn":<N>,
//    "provinces":[...], "ships":[...], "armies":[...],
//    "research":{...}, "typed_armies":[...], "wide_populations":[...]}

static void appendFloat(std::string& s, float v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.4g", v);
    s += buf;
}

std::string turn_delta_to_json(const TurnDelta& td) {
    std::string j;
    j.reserve(64 * 1024);

    j += "{\"mygrant\":1,\"source\":\"od\",\"turn\":";
    j += std::to_string(td.header.turnNumber);

    // Provinces.
    j += ",\"provinces\":[";
    for (size_t i = 0; i < td.provinces.size(); i++) {
        const auto& p = td.provinces[i];
        if (i) j += ',';
        j += "{\"id\":";
        j += std::to_string(p.id);
        if (p.owner)          { j += ",\"owner\":";           j += std::to_string(*p.owner); }
        if (p.population)     { j += ",\"population\":";      j += std::to_string(*p.population); }
        if (p.industry)       { j += ",\"industry\":";        j += std::to_string(*p.industry); }
        if (p.fort)           { j += ",\"fort\":";             j += std::to_string(*p.fort); }
        if (p.income)         { j += ",\"income\":";           appendFloat(j, *p.income); }
        if (p.resourceIncome) { j += ",\"resource_income\":";  appendFloat(j, *p.resourceIncome); }
        if (p.popIncome)      { j += ",\"pop_income\":";       appendFloat(j, *p.popIncome); }
        if (p.popModifier)    { j += ",\"pop_modifier\":";     appendFloat(j, *p.popModifier); }
        if (p.output)         { j += ",\"output\":";           j += std::to_string(*p.output); }
        j += '}';
    }
    j += ']';

    // Ships.
    j += ",\"ships\":[";
    for (size_t i = 0; i < td.ships.size(); i++) {
        const auto& s = td.ships[i];
        if (i) j += ',';
        j += "{\"index\":";
        j += std::to_string(s.shipIndex);
        if (s.lat)       { j += ",\"lat\":";        appendFloat(j, *s.lat); }
        if (s.lon)       { j += ",\"lon\":";        appendFloat(j, *s.lon); }
        if (s.health)    { j += ",\"health\":";     j += std::to_string(*s.health); }
        if (s.crew)      { j += ",\"crew\":";       j += std::to_string(*s.crew); }
        if (s.countryId) { j += ",\"country_id\":"; j += std::to_string(*s.countryId); }
        j += '}';
    }
    j += ']';

    // Armies.
    j += ",\"armies\":[";
    for (size_t i = 0; i < td.armies.size(); i++) {
        const auto& a = td.armies[i];
        if (i) j += ',';
        j += "{\"province_id\":";
        j += std::to_string(a.provinceId);
        j += ",\"units\":[";
        for (size_t u = 0; u < a.units.size(); u++) {
            if (u) j += ',';
            j += "{\"country_id\":";
            j += std::to_string(a.units[u].countryId);
            j += ",\"count\":";
            j += std::to_string(a.units[u].count);
            j += '}';
        }
        j += "]}";
    }
    j += ']';

    // Research state.
    j += ",\"research\":{\"allocation\":";
    appendFloat(j, td.researchAllocation);
    j += ",\"pacification\":";
    appendFloat(j, td.pacificationAllocation);
    j += ",\"active_node\":";
    j += std::to_string(td.researchActiveNode);
    j += ",\"points\":";
    j += std::to_string(td.researchPoints);
    if (td.hasResearchGroups) {
        j += ",\"groups\":[";
        for (int g = 0; g < 3; g++) {
            if (g) j += ',';
            j += "{\"active_node\":";
            j += std::to_string(td.researchGroups[g].activeNode);
            j += ",\"last_node\":";
            j += std::to_string(td.researchGroups[g].lastNode);
            j += ",\"share_pct\":";
            j += std::to_string(td.researchGroups[g].sharePct);
            j += ",\"auto_advance\":";
            j += td.researchGroups[g].autoAdvance ? "true" : "false";
            j += '}';
        }
        j += ']';
    }
    j += '}';

    // Wide populations (overrides the 32-bit field in provinces).
    if (!td.widePopulations.empty()) {
        j += ",\"wide_populations\":[";
        for (size_t i = 0; i < td.widePopulations.size(); i++) {
            if (i) j += ',';
            j += "{\"province_id\":";
            j += std::to_string(td.widePopulations[i].provinceId);
            j += ",\"population\":";
            j += std::to_string(td.widePopulations[i].population);
            j += '}';
        }
        j += ']';
    }

    // Typed armies (overrides the type-less army block with per-unit types).
    if (!td.typedArmies.empty()) {
        j += ",\"typed_armies\":[";
        for (size_t i = 0; i < td.typedArmies.size(); i++) {
            const auto& ta = td.typedArmies[i];
            if (i) j += ',';
            j += "{\"province_id\":";
            j += std::to_string(ta.provinceId);
            j += ",\"units\":[";
            for (size_t u = 0; u < ta.units.size(); u++) {
                if (u) j += ',';
                j += "{\"country_id\":";
                j += std::to_string(ta.units[u].countryId);
                j += ",\"type\":";
                j += std::to_string(ta.units[u].type);
                j += ",\"count\":";
                j += std::to_string(ta.units[u].count);
                j += '}';
            }
            j += "]}";
        }
        j += ']';
    }

    j += '}';
    return j;
}

// ── Lobby state decoder ──
//
// Wire: u8 state + u8 assignment + u32 peerCount + per-peer:
//   u16 peerId + str psid + str name + str badges + u8 official +
//   u16 countryId + u8 connected + u8 spectator + u8 submitted
// str = u32 len + bytes

static std::string readStrAdv(const uint8_t*& p, const uint8_t* end) {
    if (p + 4 > end) { p = end; return {}; }
    uint32_t len = readU32(p); p += 4;
    if (p + len > end) { p = end; return {}; }
    std::string s(reinterpret_cast<const char*>(p), len);
    p += len;
    return s;
}

std::optional<OdLobbyState> decode_lobby_state(const uint8_t* data, size_t len) {
    if (len < 6) return std::nullopt;
    const uint8_t* p = data;
    const uint8_t* end = data + len;

    OdLobbyState ls;
    ls.state = *p++;
    ls.assignment = *p++;
    uint32_t count = readU32(p); p += 4;
    if (count > 200) return std::nullopt;

    for (uint32_t i = 0; i < count && p < end; i++) {
        OdPeer peer;
        if (p + 2 > end) break;
        peer.peerId = readU16(p); p += 2;
        readStrAdv(p, end);  // psid (skip)
        peer.name = readStrAdv(p, end);
        readStrAdv(p, end);  // badges (skip)
        if (p + 1 > end) break;
        p++;  // officialIssuer
        if (p + 2 > end) break;
        peer.countryId = readU16(p); p += 2;
        if (p + 3 > end) break;
        peer.connected = *p++ != 0;
        peer.spectator = *p++ != 0;
        peer.submitted = *p++ != 0;
        ls.peers.push_back(std::move(peer));
    }
    return ls;
}

std::string lobby_state_to_json(const OdLobbyState& ls) {
    std::string j = "{\"mygrant\":1,\"source\":\"od\",\"type\":\"lobby_state\""
        ",\"state\":";
    j += (ls.state == 0) ? "\"lobby\"" : "\"playing\"";
    j += ",\"assignment\":";
    j += (ls.assignment == 0) ? "\"host_assigns\"" : "\"players_pick\"";
    j += ",\"peers\":[";
    for (size_t i = 0; i < ls.peers.size(); i++) {
        if (i > 0) j += ',';
        const auto& p = ls.peers[i];
        j += "{\"peer_id\":";
        j += std::to_string(p.peerId);
        j += ",\"name\":\"";
        // Escape the name for JSON.
        for (char c : p.name) {
            if (c == '"') j += "\\\"";
            else if (c == '\\') j += "\\\\";
            else if ((unsigned char)c < 0x20) j += ' ';
            else j += c;
        }
        j += "\",\"country_id\":";
        j += std::to_string(p.countryId);
        j += ",\"connected\":";
        j += p.connected ? "true" : "false";
        j += ",\"spectator\":";
        j += p.spectator ? "true" : "false";
        j += ",\"submitted\":";
        j += p.submitted ? "true" : "false";
        j += '}';
    }
    j += "]}";
    return j;
}

} // namespace mygrant
