#pragma once
#include <cstdint>
#include <vector>
#include <string>
#include <optional>

namespace mygrant {

// OD wire frame: u16 type | u32 length | payload (little-endian)
struct OdFrame {
    uint16_t type;
    uint32_t length;
    std::vector<uint8_t> payload;
};

std::optional<OdFrame> decode_od_frame(const uint8_t* data, size_t len);
std::vector<uint8_t> encode_od_frame(const OdFrame& frame);

// Province delta entry — matches SaveManager::packTurn format.
// Mask bits: 0=owner, 1=population, 2=industry, 3=fort, 4=income,
//            5=resourceIncome, 6=popIncome, 7=popModifier, 8=output
struct ProvinceDelta {
    uint16_t id = 0;
    uint16_t mask = 0;
    std::optional<uint16_t> owner;
    std::optional<uint32_t> population;
    std::optional<uint8_t>  industry;
    std::optional<uint8_t>  fort;
    std::optional<float>    income;
    std::optional<float>    resourceIncome;
    std::optional<float>    popIncome;
    std::optional<float>    popModifier;
    std::optional<int8_t>   output;
};

// Ship delta entry — matches SaveManager::packTurn ship block.
struct ShipDelta {
    uint16_t shipIndex = 0;
    uint8_t  mask = 0;
    std::optional<float>    lat;
    std::optional<float>    lon;
    std::optional<uint8_t>  health;
    std::optional<uint16_t> crew;
    std::optional<uint16_t> countryId;
};

// Army unit within an army delta.
struct ArmyUnitDelta {
    uint16_t countryId = 0;
    uint32_t count = 0;
};

// Army delta entry — matches SaveManager::packTurn army block.
struct ArmyDelta {
    uint16_t provinceId = 0;
    std::vector<ArmyUnitDelta> units;
};

// Research group state from the trailer.
struct ResearchGroupState {
    int16_t activeNode = -1;
    int16_t lastNode = -1;
    uint8_t sharePct = 50;
    bool autoAdvance = false;
};

// Typed army unit (from trailer, extends ArmyUnitDelta with a type byte).
struct TypedArmyUnit {
    uint16_t countryId = 0;
    uint8_t  type = 0;
    uint32_t count = 0;
};

struct TypedArmyDelta {
    uint16_t provinceId = 0;
    std::vector<TypedArmyUnit> units;
};

// Wide population override (from trailer, 64-bit population).
struct WidePopulation {
    uint16_t provinceId = 0;
    uint64_t population = 0;
};

// Turn delta header — first 8 bytes of the payload.
struct TurnDeltaHeader {
    uint16_t turnNumber;
    uint16_t provinceCount;
    uint16_t shipCount;
    uint16_t armyCount;
};

// Full decoded turn delta — everything from packTurn.
struct TurnDelta {
    TurnDeltaHeader header{};
    std::vector<ProvinceDelta> provinces;
    std::vector<ShipDelta>     ships;
    std::vector<ArmyDelta>     armies;

    // Research trailer (always present since extraFlags bit 0).
    float researchAllocation = 0.0f;
    float pacificationAllocation = 0.0f;
    int16_t researchActiveNode = -1;
    uint16_t researchPoints = 0;

    // Optional trailer sections.
    std::vector<WidePopulation> widePopulations;
    std::vector<TypedArmyDelta> typedArmies;
    ResearchGroupState researchGroups[3];
    bool hasResearchGroups = false;

    // Extra flags byte.
    uint8_t extraFlags = 0;
};

std::optional<TurnDeltaHeader> decode_turn_header(const uint8_t* payload, size_t len);

// Decode province deltas from a turn delta payload (after the 8-byte header).
std::vector<ProvinceDelta> decode_province_deltas(const uint8_t* data, size_t len,
                                                   uint16_t count);
std::vector<uint8_t> encode_province_deltas(const std::vector<ProvinceDelta>& deltas);

// Full turn delta decoder — provinces, ships, armies, research, trailers.
std::optional<TurnDelta> decode_full_turn(const uint8_t* data, size_t len);

// Serialize a full TurnDelta to self-describing JSON (Mygrant envelope).
std::string turn_delta_to_json(const TurnDelta& td);

// ── Lobby state ──

struct OdPeer {
    uint16_t peerId = 0;
    std::string name;
    uint16_t countryId = 0;
    bool connected = true;
    bool spectator = false;
    bool submitted = false;
};

struct OdLobbyState {
    uint8_t state = 0;     // 0=Lobby, 1=Playing
    uint8_t assignment = 1; // 0=HostAssigns, 1=PlayersPick
    std::vector<OdPeer> peers;
};

std::optional<OdLobbyState> decode_lobby_state(const uint8_t* data, size_t len);
std::string lobby_state_to_json(const OdLobbyState& ls);

} // namespace mygrant
