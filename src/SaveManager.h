#pragma once
#include <functional>
#include <string>
#include <vector>
#include <cstdint>
#include <unordered_map>

// .odsv = OpenDoctrines SaVe archive (ZIP)
// Contains: original map.odmap + per-turn binary delta files + metadata + state.json
//
// Format:
//   map.odmap              — embedded original map
//   metadata.json          — save metadata
//   state.json             — full game state snapshot (pending orders, claims, research, etc.)
//   turns/t_00001.dat      — binary delta for turn 1
//   turns/t_00002.dat      — binary delta for turn 2
//   ...
//
// Binary delta (.dat) packed format (little-endian):
//   Header (8 bytes):
//     uint16 turn_number
//     uint16 province_entry_count
//     uint16 ship_entry_count
//     uint16 army_entry_count
//   Province entries (variable):
//     uint16 province_id
//     uint16 changed_bitmask
//     [packed field data per set bit:
//       OWNER(0):        uint16 country_id
//       POPULATION(1):   uint32 population, saturating (see below)
//       INDUSTRY_LVL(2): uint8  level
//       FORTIFICATION(3):uint8  fort
//       INCOME(4):       float  income
//       RESOURCE_INC(5): float  resourceIncome
//       POP_INCOME(6):   float  popIncome
//       POP_MODIFIER(7): float  popModifier
//     ]
//   Ship entries:
//     uint16 ship_index
//     uint8  changed_bitmask
//     [LAT(0):float  LON(1):float  HEALTH(2):uint8  CREW(3):uint16  COUNTRY_ID(4):uint16]
//   Army entries:
//     uint16 province_id
//     uint8  unit_count
//     each unit: uint16 country_id + uint32 count
//   Actions:
//     uint16 action_count
//     each: uint8 type + [variable]
//   Trailer:
//     uint8 extra_flags
//       bit 0 — research state follows: float allocation, float pacification,
//               uint16 active_node + 1, uint16 points   (12 bytes)
//       bit 1 — wide populations follow: uint16 count, then count entries of
//               uint16 province_id + uint64 population
//       (bit 2 — troop types; bit 3 — research groups; see packTurn)
//       bit 4 — map edits follow (live province.morph / terrain, see
//               MapEditDelta): uint16 edit_count, then per edit
//                 uint8  kind         (0 = province morph, 1 = terrain)
//                 uint16 target       (morph: province id; terrain: 1=land 0=sea)
//                 uint32 run_count, then run_count runs of
//                   uint32 start_pixel, uint32 length   (row-major RLE)
//     uint8 0xFF end marker
//
// Geometry lives in the embedded map, not the province stream, so a reshape is
// carried as a pixel-delta here in the trailer -- older builds skip the flag and
// the fixed-width province entries stay aligned, exactly as the wide-population
// and army-type tables do. Because this is also the multiplayer wire format,
// one applier (Game::applyTurnDelta) replays edits for saves AND clients.
//
// Populations wider than the 32-bit field
// ---------------------------------------
// A province may hold up to Game::MAX_PROVINCE_POP (1e10), which a uint32
// cannot represent. POPULATION(1) therefore carries min(pop, UINT32_MAX), and
// any province whose population exceeds that is ALSO listed in the wide table
// with its exact 64-bit value, which the reader applies on top of the field.
//
// The split is what keeps the format compatible in both directions. A save
// below 4.29e9 -- every save that exists today, and most that ever will -- is
// byte-identical to what the previous build wrote, since the table is only
// emitted when something needs it. And because the extra bytes live in the
// trailer rather than inside the province stream, a build that predates the
// table still parses every province entry at the right offset; it just reads
// the saturated figure instead of the exact one. That matters because this is
// also the multiplayer wire format (see packTurn below): mixing builds costs a
// stale number on one screen, not a mis-framed turn.
//
// Saturating rather than wrapping is the same argument. (uint32_t)6e9 is
// 1,705,032,704 -- a province of six billion came back as one of 1.7 billion
// with nothing to indicate it had ever been anything else.

struct ProvinceDelta {
    int provinceId = 0;
    bool ownerChanged = false;       int newOwner = 0;
    bool populationChanged = false;  long long newPopulation = 0;
    bool industryLevelChanged = false; int newIndustryLevel = 0;
    bool fortificationChanged = false; int newFortification = 0;
    bool incomeChanged = false;      float newIncome = 0.0f;
    bool resourceIncomeChanged = false; float newResourceIncome = 0.0f;
    bool popIncomeChanged = false;   float newPopIncome = 0.0f;
    bool popModifierChanged = false; float newPopModifier = 1.0f;
    /**
     * The good this province's factories are directed to make; see
     * ProvinceIndustry::output. Bit 8 of the province mask, which was free --
     * the mask is a uint16 and only eight bits were spoken for.
     *
     * Stored as a SIGNED byte because -1 (undirected) is a real value and the
     * commonest one. A save written before this existed simply has the bit
     * clear, so every province in it loads undirected, which is exactly what
     * those saves meant.
     */
    bool outputChanged = false;      int newOutput = -1;
};

struct ShipDelta {
    int shipIndex = 0;
    bool latChanged = false;   double newLat = 0.0;
    bool lonChanged = false;   double newLon = 0.0;
    bool healthChanged = false; int newHealth = 100;
    bool crewChanged = false;  int newCrew = 0;
    bool countryIdChanged = false; int newCountryId = 0;
};

struct ArmyDelta {
    int provinceId = 0;
    /**
     * `type` indexes TROOP_TYPES (BuildCosts.h); 0 is line infantry.
     *
     * NOT PACKED BESIDE countryId AND count, deliberately -- see packTurn. The
     * army block is fixed-width and sits in the middle of the stream with no
     * version field, so a byte added here would shift everything after it and
     * break every save ever written and every client on an older build. The
     * types ride in the TRAILER instead, exactly as the wide populations do.
     */
    struct Unit { int countryId = 0; int count = 0; uint8_t type = 0; };
    std::vector<Unit> units;
};

// A live geometry change recorded for replay: a run-length pixel-delta on the
// province raster (a province.morph) or the terrain raster. See the trailer.
struct MapEditDelta {
    uint8_t kind = 0;        // 0 = province morph, 1 = terrain
    int     target = 0;      // morph: province id; terrain: 1 = land, 0 = sea
    std::vector<std::pair<uint32_t, uint32_t>> runs;   // {start pixel, length}, row-major
};

struct TurnDelta {
    int turnNumber = 0;
    std::vector<ProvinceDelta> provinces;
    std::vector<ShipDelta> ships;
    std::vector<ArmyDelta> armies;
    std::vector<MapEditDelta> mapEdits;   // trailer bit 2; see applyTurnDelta
    // Research/pacification state (recorded each turn for replay)
    float researchAllocation = 0.25f;
    float pacificationAllocation = 0.0f;
    int researchActiveNode = -1;
    /**
     * Groups 2 and 3, in the trailer. Group 1 stays in researchActiveNode
     * above, so a save written by this build still loads into a build that has
     * never heard of groups -- as a country running one programme, which is
     * exactly what it was before groups existed.
     */
    struct ResearchGroupDelta { int activeNode = -1, lastNode = -1, sharePct = 50; bool autoAdvance = false; };
    ResearchGroupDelta researchGroups[3];
    int researchPoints = 0;
};

struct PoliticalCompassSave {
    float economic = 0.0f;
    float social = 0.0f;
};

struct SaveMetadata {
    std::string saveName;
    std::string version;
    std::string created;
    std::string lastPlayed;
    int turnCount = 0;
    int provinceCount = 0;
    int shipCount = 0;
    int playerCountryId = 0;
    std::unordered_map<int, PoliticalCompassSave> countryCompasses;
    std::unordered_map<int, double> countryTreasuries;
    // Fog of war is a property of the WORLD, fixed when it is created: the
    // browser shows it before a save is opened, and nothing may flip it later.
    bool fogOfWar = false;
    // Salt for the sealed entries of a fog-of-war save (empty = not sealed).
    std::string sealSalt;
    // The campaign this save belongs to, by id; empty for an ordinary world.
    // Set when a save is started from a Campaigns-screen scenario, so the world
    // browser can mark it apart (the flame badge). Additive JSON: an older
    // build ignores it, so it does not bump kSaveFormat.
    std::string campaignId;
    // The metadata layout this file was written with. Absent in every save from
    // before 1.3.1b, which reads as 0; this build writes kSaveFormat.
    int format = 0;
};

// Bump when a save written by this build cannot be read correctly by an older
// one. 3 = fog of war (1.3.1b); 2 is the compass convention, kept separately.
//
// NOT bumped for turns/sd_NNNNN.bin (per-turn state as a diff, see
// SaveManager.cpp): an older build loads such a save -- the world comes from
// the turn deltas and state.json, both unchanged -- and only cannot rewind to a
// turn stored as a diff, which it reports the way it reports any save from
// before per-turn snapshots.
constexpr int kSaveFormat = 3;

// The per-turn state diff: `target` as copies out of `base` plus inserted
// bytes. Exact -- decode(base, encode(base, target)) == target for any input --
// and with no framing; SaveManager adds the header and checksums. Public so a
// test can drive it directly.
namespace savedelta {
std::string encode(const std::string& base, const std::string& target);
bool decode(const std::string& base, const std::string& ops, std::string& out);
}

class SaveManager {
public:
    // Create a .odsv from a .odmap (writes initial archive)
    static bool createSave(const std::string& odsvPath,
                           const std::string& odmData,
                           const SaveMetadata& meta);
    // Append a turn delta to an existing .odsv.
    // Optionally writes state.json and extra entries (e.g. rebellion/{cid}.svg)
    // in the SAME archive rewrite. Every save operation has to rebuild the
    // whole zip, so folding the state write in here halves the per-turn cost
    // versus calling appendTurn() then writeState().
    static bool appendTurn(const std::string& odsvPath,
                           const TurnDelta& delta,
                           const std::string* stateJson = nullptr,
                           const std::vector<std::pair<std::string, std::string>>* extraFiles = nullptr);
    // Read metadata from a .odsv
    static SaveMetadata readMetadata(const std::string& odsvPath);
    // Read a specific turn's delta
    static TurnDelta readTurn(const std::string& odsvPath, int turn);
    // Do the turns/t_NNNNN.dat entries form a contiguous 1..N run with no gaps
    // or duplicates? A gap means replay stops early and loses every turn past
    // it, so a save that fails this is damaged. `highestOut`, when given, gets
    // the largest turn number present (0 for a new world) regardless.
    static bool turnSequenceOk(const std::string& odsvPath, int* highestOut = nullptr);
    // Update only the last_played timestamp (also accepts updated meta)
    static bool updateLastPlayed(const std::string& odsvPath, const SaveMetadata* updatedMeta = nullptr);
    // Update the player country ID in metadata
    static bool updatePlayerCountry(const std::string& odsvPath, int playerCountryId);
    // Extract the embedded .odmap to memory
    static std::vector<uint8_t> extractODM(const std::string& odsvPath);
    // Write/read state.json (full game state snapshot beyond turn deltas)
    // extraFiles: additional entries to write (e.g. rebellions/{cid}.svg)
    static bool writeState(const std::string& odsvPath, const std::string& stateJson,
                           const std::vector<std::pair<std::string, std::string>>& extraFiles = {});
    static std::string readState(const std::string& odsvPath);
    // Read any single entry out of the archive by name (returns "" if absent)
    static std::string readEntry(const std::string& odsvPath, const std::string& entryName);
    // The game state as it was at the end of `turn` -- turns/s_NNNNN.json --
    // whichever way the archive stores it. "" when the save has none for that
    // turn (older saves, or a snapshot that cannot be rebuilt exactly).
    static std::string readTurnState(const std::string& odsvPath, int turn);
    // Every turn's state, 1..lastTurn, in order: "" for a turn that has none.
    static void forEachTurnState(const std::string& odsvPath, int lastTurn,
                                 const std::function<void(int, const std::string&)>& fn);
    // Estimate size of a delta in bytes
    static size_t estimateDeltaSize(const TurnDelta& delta);
    // Estimate total save growth over N turns
    static std::string estimateGrowth(const TurnDelta& avgDelta, int turns);

    // The per-turn binary codec. Public because multiplayer sends exactly this
    // format over the wire -- a turn delta is a turn delta whether it is being
    // appended to a save or handed to another player, and a second "network
    // delta format" would be a second thing to keep in step with the first.
    static std::vector<uint8_t> packTurn(const TurnDelta& delta);

    // Sealed fog-of-war saves: whether this build links an odseal with the
    // seal (OD_HAS_P2), and a fresh salt for a new save ("" when it cannot).
    static bool canSeal();
    static std::string newSealSalt();
    static bool unpackTurn(const uint8_t* data, size_t size, TurnDelta& out);

private:
    static void writeU16(std::vector<uint8_t>& buf, uint16_t v);
    static void writeU32(std::vector<uint8_t>& buf, uint32_t v);
    static void writeU64(std::vector<uint8_t>& buf, uint64_t v);
    static void writeFloat(std::vector<uint8_t>& buf, float v);
};

// One save held open for a run of reads: the load replay reads every turn in
// order, and opening the archive per turn meant parsing its whole directory
// (two entries a turn, thousands in a long campaign) once per turn. Before
// that it meant reading the whole file per turn -- a 107 MB save, 820 times.
class SaveReader {
public:
    explicit SaveReader(const std::string& odsvPath);
    ~SaveReader();
    SaveReader(const SaveReader&) = delete;
    SaveReader& operator=(const SaveReader&) = delete;
    bool ok() const { return m_ok; }
    TurnDelta readTurn(int turn);
    bool hasEntry(const std::string& name);
    // Whether `turn` has a state snapshot, full or as a diff. Does not rebuild
    // it: a diff whose chain is broken still counts, and reads back as "".
    bool hasTurnState(int turn);
private:
    void* m_zip = nullptr;   // mz_zip_archive, kept out of this header
    bool m_ok = false;
};
