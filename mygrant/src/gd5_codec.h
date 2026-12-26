#pragma once
#include <cstdint>
#include <string>
#include <optional>
#include <vector>

namespace mygrant {

// GD5 wire frame: u32 length (big-endian) + UTF-8 JSON
struct Gd5Message {
    uint32_t version;
    std::string game_version;
    std::string type;
    std::string session_id;
    std::string request_id;
    std::string payload_json; // raw JSON string of the payload object
};

// Decode one GD5 frame from a TLS TCP stream.
// Reads the 4-byte big-endian length prefix, then the JSON body.
// Returns nullopt on malformed input.
std::optional<Gd5Message> decode_gd5_frame(const uint8_t* data, size_t len);

// Encode a GD5 message into a length-prefixed JSON buffer.
std::vector<uint8_t> encode_gd5_frame(const Gd5Message& msg);

// Parse a GD5 state dict's province entries.
struct Gd5Province {
    uint32_t    id;
    std::string owner_iso;
    uint32_t    population;
    uint8_t     development;
    uint8_t     fortification;
    float       economy;
};

std::vector<Gd5Province> parse_gd5_provinces(const std::string& state_json);
std::string serialise_gd5_provinces(const std::vector<Gd5Province>& provinces);

} // namespace mygrant
