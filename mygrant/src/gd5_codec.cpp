// GD5 JSON codec — parses and builds the GD5 wire format.
// GD5 uses 4-byte big-endian length prefix + UTF-8 JSON envelope:
//   {"version":1,"type":"join","session_id":"...","payload":{...}}
//
// No external JSON library — the envelope is flat enough to parse by hand.
// No regex (banned repo-wide).

#include "gd5_codec.h"
#include "fahr_ffi.h"
#include <cstring>
#include <cstdio>

namespace mygrant {

// Find the value of a string key in a flat JSON object.
// Returns the value as a string (without quotes for strings, raw for numbers/objects).
// Empty string if not found.
static std::string jsonValue(const std::string& json, const std::string& key) {
    std::string needle = "\"" + key + "\"";
    size_t pos = json.find(needle);
    if (pos == std::string::npos) return {};

    pos += needle.size();
    // Skip whitespace and colon.
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == ':' || json[pos] == '\t'))
        pos++;
    if (pos >= json.size()) return {};

    if (json[pos] == '"') {
        // String value — find closing quote (no escapes in GD5 type/session fields).
        size_t start = pos + 1;
        size_t end = json.find('"', start);
        if (end == std::string::npos) return {};
        return json.substr(start, end - start);
    }

    if (json[pos] == '{') {
        // Object value — find matching closing brace.
        int depth = 1;
        size_t start = pos;
        pos++;
        while (pos < json.size() && depth > 0) {
            if (json[pos] == '{') depth++;
            else if (json[pos] == '}') depth--;
            pos++;
        }
        return json.substr(start, pos - start);
    }

    if (json[pos] == '[') {
        // Array value — find matching closing bracket.
        int depth = 1;
        size_t start = pos;
        pos++;
        while (pos < json.size() && depth > 0) {
            if (json[pos] == '[') depth++;
            else if (json[pos] == ']') depth--;
            pos++;
        }
        return json.substr(start, pos - start);
    }

    // Number, bool, null — read until comma, brace, or end.
    size_t start = pos;
    while (pos < json.size() && json[pos] != ',' && json[pos] != '}' && json[pos] != ']')
        pos++;
    // Trim trailing whitespace.
    while (pos > start && (json[pos - 1] == ' ' || json[pos - 1] == '\t'))
        pos--;
    return json.substr(start, pos - start);
}

static uint32_t parseUint(const std::string& s) {
    uint32_t v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') break;
        v = v * 10 + static_cast<uint32_t>(c - '0');
    }
    return v;
}

std::optional<Gd5Message> decode_gd5_frame(const uint8_t* data, size_t len) {
    if (len < 4) return std::nullopt;

    uint32_t frame_len = (uint32_t(data[0]) << 24) | (uint32_t(data[1]) << 16)
                       | (uint32_t(data[2]) << 8)  | uint32_t(data[3]);
    if (frame_len > len - 4) return std::nullopt;

    // Validate via the Fahr core.
    int64_t err = fahr::validate_gd5_envelope(static_cast<int64_t>(frame_len));
    if (err != fahr::ERR_NONE) return std::nullopt;

    std::string json(reinterpret_cast<const char*>(data + 4), frame_len);

    Gd5Message msg;
    msg.version = parseUint(jsonValue(json, "version"));
    msg.type = jsonValue(json, "type");
    msg.session_id = jsonValue(json, "session_id");
    msg.request_id = jsonValue(json, "request_id");
    msg.game_version = jsonValue(json, "game_version");
    msg.payload_json = jsonValue(json, "payload");

    if (msg.type.empty()) return std::nullopt;
    return msg;
}

std::vector<uint8_t> encode_gd5_frame(const Gd5Message& msg) {
    // Build the JSON envelope.
    std::string json = "{\"version\":";
    json += std::to_string(msg.version);
    json += ",\"type\":\"";
    json += msg.type;
    json += "\"";

    if (!msg.session_id.empty()) {
        json += ",\"session_id\":\"";
        json += msg.session_id;
        json += "\"";
    }
    if (!msg.request_id.empty()) {
        json += ",\"request_id\":\"";
        json += msg.request_id;
        json += "\"";
    }
    if (!msg.payload_json.empty()) {
        json += ",\"payload\":";
        json += msg.payload_json;
    }

    json += "}";

    uint32_t frame_len = static_cast<uint32_t>(json.size());
    std::vector<uint8_t> buf(4 + json.size());
    buf[0] = uint8_t(frame_len >> 24);
    buf[1] = uint8_t(frame_len >> 16);
    buf[2] = uint8_t(frame_len >> 8);
    buf[3] = uint8_t(frame_len);
    std::memcpy(buf.data() + 4, json.data(), json.size());
    return buf;
}

std::vector<Gd5Province> parse_gd5_provinces(const std::string& state_json) {
    std::vector<Gd5Province> result;

    // The state JSON contains "provinces":[{...},{...},...].
    std::string provList = jsonValue(state_json, "provinces");
    if (provList.empty() || provList[0] != '[') return result;

    // Walk the array, extracting each {...} object.
    size_t pos = 1; // skip '['
    while (pos < provList.size()) {
        // Skip whitespace and commas.
        while (pos < provList.size() && (provList[pos] == ' ' || provList[pos] == ',' || provList[pos] == '\n'))
            pos++;
        if (pos >= provList.size() || provList[pos] == ']') break;
        if (provList[pos] != '{') break;

        // Find matching '}'.
        int depth = 1;
        size_t start = pos;
        pos++;
        while (pos < provList.size() && depth > 0) {
            if (provList[pos] == '{') depth++;
            else if (provList[pos] == '}') depth--;
            pos++;
        }
        std::string obj = provList.substr(start, pos - start);

        Gd5Province p;
        p.id = parseUint(jsonValue(obj, "id"));
        p.owner_iso = jsonValue(obj, "owner");
        p.population = parseUint(jsonValue(obj, "population"));
        p.development = static_cast<uint8_t>(parseUint(jsonValue(obj, "development")));
        p.fortification = static_cast<uint8_t>(parseUint(jsonValue(obj, "fortification")));

        std::string econStr = jsonValue(obj, "economy");
        if (!econStr.empty()) {
            p.economy = std::strtof(econStr.c_str(), nullptr);
        } else {
            p.economy = 0.0f;
        }

        result.push_back(p);
    }

    return result;
}

std::string serialise_gd5_provinces(const std::vector<Gd5Province>& provinces) {
    std::string json = "{\"provinces\":[";
    for (size_t i = 0; i < provinces.size(); i++) {
        if (i > 0) json += ",";
        const auto& p = provinces[i];
        json += "{\"id\":";
        json += std::to_string(p.id);
        json += ",\"owner\":\"";
        json += p.owner_iso;
        json += "\",\"population\":";
        json += std::to_string(p.population);
        json += ",\"development\":";
        json += std::to_string(p.development);
        json += ",\"fortification\":";
        json += std::to_string(p.fortification);
        json += ",\"economy\":";
        char econBuf[32];
        std::snprintf(econBuf, sizeof(econBuf), "%.2f", p.economy);
        json += econBuf;
        json += "}";
    }
    json += "]}";
    return json;
}

} // namespace mygrant
