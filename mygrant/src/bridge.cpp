#include "bridge.h"
#include "transport.h"
#include "fahr_ffi.h"
#include "od_codec.h"
#include "gd5_codec.h"
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <chrono>
#include <atomic>
#include <map>
#include <algorithm>
#include <sstream>
#include <deque>
#include <functional>
#include <unordered_map>
#include <unordered_set>
#include <fstream>
#include <filesystem>

#if MYGRANT_HAS_DRAGOMAN
#include <dragoman/dragoman.h>
#endif

namespace mygrant {

// ISO 3166 alpha-3 → OD country ID for the Modern Day map.
// Built from countries.json at map generation time; these are the 108 playable
// countries on the shipped Modern Day map.
static const std::unordered_map<std::string, uint16_t>& isoToCid() {
    static const std::unordered_map<std::string, uint16_t> m = {
        {"USA",1},{"CAN",2},{"MEX",3},{"GTM",4},{"BLZ",5},{"SLV",6},
        {"HND",7},{"NIC",8},{"CRI",9},{"PAN",10},{"CUB",11},{"JAM",12},
        {"HTI",13},{"DOM",14},{"TTO",15},{"COL",16},{"VEN",17},{"GUY",18},
        {"SUR",19},{"ECU",20},{"PER",21},{"BRA",22},{"BOL",23},{"PRY",24},
        {"URY",25},{"ARG",26},{"CHL",27},{"GBR",28},{"IRL",29},{"ISL",30},
        {"NOR",31},{"SWE",32},{"FIN",33},{"DNK",34},{"EST",35},{"LVA",36},
        {"LTU",37},{"POL",38},{"DEU",39},{"NLD",40},{"BEL",41},{"LUX",42},
        {"FRA",43},{"ESP",44},{"PRT",45},{"ITA",46},{"CHE",47},{"AUT",48},
        {"CZE",49},{"SVK",50},{"HUN",51},{"ROU",52},{"BGR",53},{"GRC",54},
        {"ALB",55},{"MKD",56},{"SRB",57},{"MNE",58},{"BIH",59},{"HRV",60},
        {"SVN",61},{"UKR",62},{"BLR",63},{"MDA",64},{"RUS",65},{"GEO",66},
        {"ARM",67},{"AZE",68},{"TUR",69},{"CYP",70},{"SYR",71},{"IRQ",72},
        {"IRN",73},{"SAU",74},{"YEM",75},{"OMN",76},{"ARE",77},{"QAT",78},
        {"BHR",79},{"KWT",80},{"JOR",81},{"ISR",82},{"PSE",83},{"LBN",84},
        {"EGY",85},{"LBY",86},{"TUN",87},{"DZA",88},{"MAR",89},{"MRT",90},
        {"MLI",91},{"NER",92},{"TCD",93},{"SDN",94},{"SSD",95},{"ETH",96},
        {"ERI",97},{"DJI",98},{"SOM",99},{"KEN",100},{"UGA",101},{"COD",102},
        {"COG",103},{"GAB",104},{"CMR",105},{"NGA",106},{"GHA",107},{"CIV",108},
        {"SEN",109},{"GMB",110},{"GNB",111},{"GIN",112},{"SLE",113},{"LBR",114},
        {"BFA",115},{"TGO",116},{"BEN",117},{"AGO",118},{"ZMB",119},{"ZWE",120},
        {"MOZ",121},{"MWI",122},{"TZA",123},{"RWA",124},{"BDI",125},{"MDG",126},
        {"ZAF",127},{"NAM",128},{"BWA",129},{"LSO",130},{"SWZ",131},
        {"KAZ",132},{"UZB",133},{"TKM",134},{"TJK",135},{"KGZ",136},
        {"AFG",137},{"PAK",138},{"IND",139},{"NPL",140},{"BTN",141},
        {"BGD",142},{"MMR",143},{"THA",144},{"LAO",145},{"KHM",146},
        {"VNM",147},{"MYS",148},{"IDN",149},{"PHL",150},{"TWN",151},
        {"CHN",152},{"MNG",153},{"PRK",154},{"KOR",155},{"JPN",156},
        {"AUS",157},{"NZL",158},{"PNG",159},
    };
    return m;
}

static uint16_t isoCid(const std::string& iso) {
    auto& m = isoToCid();
    auto it = m.find(iso);
    return it != m.end() ? it->second : 0;
}

// Extract a string value from a JSON object by key (no regex, string methods).
static std::string jsonStr(const std::string& json, const std::string& key) {
    std::string needle = "\"" + key + "\"";
    auto pos = json.find(needle);
    if (pos == std::string::npos) return "";
    pos = json.find(':', pos + needle.size());
    if (pos == std::string::npos) return "";
    pos = json.find('"', pos + 1);
    if (pos == std::string::npos) return "";
    auto end = json.find('"', pos + 1);
    if (end == std::string::npos) return "";
    return json.substr(pos + 1, end - pos - 1);
}

// Extract an integer value from a JSON object by key.
static int jsonInt(const std::string& json, const std::string& key) {
    std::string needle = "\"" + key + "\"";
    auto pos = json.find(needle);
    if (pos == std::string::npos) return 0;
    pos = json.find(':', pos + needle.size());
    if (pos == std::string::npos) return 0;
    pos++;
    while (pos < json.size() && json[pos] == ' ') pos++;
    int sign = 1;
    if (pos < json.size() && json[pos] == '-') { sign = -1; pos++; }
    int v = 0;
    while (pos < json.size() && json[pos] >= '0' && json[pos] <= '9')
        v = v * 10 + (json[pos++] - '0');
    return v * sign;
}

// Build a minimal OD NetMsg::Welcome frame that gets NetSession past the
// handshake. All fields are little-endian. str = u32(len) + bytes.
static std::vector<uint8_t> buildOdWelcomeFrame(uint16_t playerCountryId,
                                                  const std::string& playerName) {
    std::vector<uint8_t> payload;
    auto pushU8  = [&](uint8_t v)  { payload.push_back(v); };
    auto pushU16 = [&](uint16_t v) { payload.push_back(uint8_t(v)); payload.push_back(uint8_t(v >> 8)); };
    auto pushU32 = [&](uint32_t v) { for (int i = 0; i < 4; i++) payload.push_back(uint8_t(v >> (i*8))); };
    auto pushStr = [&](const std::string& s) {
        pushU32(uint32_t(s.size()));
        payload.insert(payload.end(), s.begin(), s.end());
    };

    pushU16(1);                    // peerId
    pushStr("GD5 Bridge");        // sessionName
    pushU32(300);                  // turnSeconds (5 min)
    pushU32(0);                    // turnNumber
    pushU8(0);                     // showBadges
    pushStr("mygrant");           // issuer
    pushStr("");                   // authNotice
    pushStr("");                   // requiredMods
    pushStr("Modern Day");        // mapName
    pushU8(1);                     // state = InGame (1)
    pushU8(0);                     // assignment = PlayersPick
    pushU8(1);                     // lateJoin = Spectate
    pushU8(0);                     // absent = Ai
    pushU8(0);                     // spectator = false
    pushStr("");                   // host.psid
    pushStr("GD5 Host");          // host.name
    pushStr("");                   // host.badges
    pushStr("mygrant");           // host.issuer
    pushU8(0);                     // host.verified

    // Roster: one entry for the player so OD assigns them a country.
    pushU32(1);                    // roster count = 1
    // NetPeer fields (see writePeer in NetProtocol.cpp):
    pushU16(1);                    // peerId (matches welcome peerId above)
    pushStr("");                   // psid
    pushStr(playerName);           // name
    pushStr("");                   // badges
    pushU8(0);                     // officialIssuer
    pushU16(playerCountryId);      // countryId — the country they play
    pushU8(1);                     // connected
    pushU8(playerCountryId == 0);  // spectator if no country
    pushU8(0);                     // submitted

    // Wrap in a full OD frame: u16(type=64) | u32(payload_len) | payload.
    std::vector<uint8_t> frame;
    uint16_t type = 64; // NetMsg::Welcome
    uint32_t plen = uint32_t(payload.size());
    frame.push_back(uint8_t(type));       frame.push_back(uint8_t(type >> 8));
    frame.push_back(uint8_t(plen));       frame.push_back(uint8_t(plen >> 8));
    frame.push_back(uint8_t(plen >> 16)); frame.push_back(uint8_t(plen >> 24));
    frame.insert(frame.end(), payload.begin(), payload.end());
    return frame;
}

// Build a Roster frame (NetMsg::Roster = 68) with the full player list.
// Each entry: peerId(u16), psid(str), name(str), badges(str),
//             officialIssuer(u8), countryId(u16), connected(u8),
//             spectator(u8), submitted(u8).
struct RosterEntry {
    uint16_t peerId;
    std::string name;
    uint16_t countryId;
    bool connected;
    bool spectator;
};

static std::vector<uint8_t> buildOdRosterFrame(const std::vector<RosterEntry>& entries) {
    std::vector<uint8_t> payload;
    auto pushU8  = [&](uint8_t v)  { payload.push_back(v); };
    auto pushU16 = [&](uint16_t v) { payload.push_back(uint8_t(v)); payload.push_back(uint8_t(v >> 8)); };
    auto pushU32 = [&](uint32_t v) { for (int i = 0; i < 4; i++) payload.push_back(uint8_t(v >> (i*8))); };
    auto pushStr = [&](const std::string& s) {
        pushU32(uint32_t(s.size()));
        payload.insert(payload.end(), s.begin(), s.end());
    };

    pushU32(uint32_t(entries.size()));
    for (auto& e : entries) {
        pushU16(e.peerId);
        pushStr("");             // psid
        pushStr(e.name);
        pushStr("");             // badges
        pushU8(0);               // officialIssuer
        pushU16(e.countryId);
        pushU8(e.connected ? 1 : 0);
        pushU8(e.spectator ? 1 : 0);
        pushU8(0);               // submitted
    }

    std::vector<uint8_t> frame;
    uint16_t type = 68;
    uint32_t plen = uint32_t(payload.size());
    frame.push_back(uint8_t(type));       frame.push_back(uint8_t(type >> 8));
    frame.push_back(uint8_t(plen));       frame.push_back(uint8_t(plen >> 8));
    frame.push_back(uint8_t(plen >> 16)); frame.push_back(uint8_t(plen >> 24));
    frame.insert(frame.end(), payload.begin(), payload.end());
    return frame;
}

// Build a Snapshot frame (NetMsg::Snapshot = 66) carrying a NetWorldSnapshot.
// For turn 0 with no deltas, stateJson can be empty or "{}".
static std::vector<uint8_t> buildOdSnapshotFrame(const std::string& mapName,
                                                   uint32_t turnNumber,
                                                   const std::string& stateJson) {
    auto pushU16 = [](std::vector<uint8_t>& v, uint16_t x) {
        v.push_back(uint8_t(x)); v.push_back(uint8_t(x >> 8));
    };
    auto pushU32 = [](std::vector<uint8_t>& v, uint32_t x) {
        for (int i = 0; i < 4; i++) v.push_back(uint8_t(x >> (i * 8)));
    };
    auto pushStr = [&](std::vector<uint8_t>& v, const std::string& s) {
        pushU32(v, uint32_t(s.size()));
        v.insert(v.end(), s.begin(), s.end());
    };
    auto pushBlob = [&](std::vector<uint8_t>& v, const std::vector<uint8_t>& b) {
        pushU32(v, uint32_t(b.size()));
        v.insert(v.end(), b.begin(), b.end());
    };

    // Inner: NetWorldSnapshot::encode().
    std::vector<uint8_t> snap;
    pushStr(snap, mapName);
    pushU32(snap, turnNumber);
    pushStr(snap, stateJson);
    pushU32(snap, 0);           // zero turn deltas

    // Middle: NetWorld::encode() = u32(turnNumber) + blob(snap).
    std::vector<uint8_t> world;
    pushU32(world, turnNumber);
    pushBlob(world, snap);

    // Outer: OD frame header u16(type=66) + u32(payloadLen) + payload.
    std::vector<uint8_t> frame;
    pushU16(frame, 66);
    pushU32(frame, uint32_t(world.size()));
    frame.insert(frame.end(), world.begin(), world.end());
    return frame;
}

// ── Build an OD turn delta (NetMsg::Delta = 67) from GD5 province state ──
//
// OD deltas are binary: u16 turn | u16 provCount | u16 shipCount | u16 armyCount
// then per province: u16 id | u16 mask | fields per set bits.
// Wrapped in NetWorld: u32 turn | blob(delta).
static std::vector<uint8_t> buildOdDeltaFrame(uint32_t turnNumber,
    const std::vector<std::pair<uint16_t, std::tuple<uint16_t, uint32_t, uint8_t, uint8_t, float>>>& provs) {
    auto pushU16 = [](std::vector<uint8_t>& v, uint16_t x) {
        v.push_back(uint8_t(x)); v.push_back(uint8_t(x >> 8));
    };
    auto pushU32 = [](std::vector<uint8_t>& v, uint32_t x) {
        for (int i = 0; i < 4; i++) v.push_back(uint8_t(x >> (i * 8)));
    };
    auto pushFloat = [](std::vector<uint8_t>& v, float f) {
        uint8_t b[4]; std::memcpy(b, &f, 4);
        v.insert(v.end(), b, b + 4);
    };

    // Build the turn delta binary (matches SaveManager::packTurn).
    std::vector<uint8_t> delta;
    pushU16(delta, (uint16_t)turnNumber);  // turn number
    pushU16(delta, (uint16_t)provs.size()); // province count
    pushU16(delta, 0);                      // ship count
    pushU16(delta, 0);                      // army count

    for (auto& [pid, fields] : provs) {
        auto& [owner, pop, indLevel, fort, income] = fields;
        pushU16(delta, pid);
        // mask: owner(0) | pop(1) | industry(2) | fort(3) | income(4)
        uint16_t mask = (1<<0) | (1<<1) | (1<<2) | (1<<3) | (1<<4);
        pushU16(delta, mask);
        pushU16(delta, owner);                // newOwner
        pushU32(delta, pop);                  // newPopulation
        delta.push_back(indLevel);            // newIndustryLevel
        delta.push_back(fort);                // newFortification
        pushFloat(delta, income);             // newIncome
    }

    // Wrap in NetWorld: u32(turnNumber) + blob(delta).
    std::vector<uint8_t> world;
    pushU32(world, turnNumber);
    pushU32(world, (uint32_t)delta.size());
    world.insert(world.end(), delta.begin(), delta.end());

    // Wrap in OD frame: u16(type=67) + u32(payloadLen) + payload.
    std::vector<uint8_t> frame;
    uint16_t type = 67;
    uint32_t plen = (uint32_t)world.size();
    pushU16(frame, type);
    pushU32(frame, plen);
    frame.insert(frame.end(), world.begin(), world.end());
    return frame;
}

// Parse GD5 state_update province array into OD delta tuples.
// GD5 JSON: {"provinces":[{"id":N,"owner":"ISO","population":N,
//             "development":N,"fortification":N,"economy":F},...]}
static std::vector<std::pair<uint16_t, std::tuple<uint16_t, uint32_t, uint8_t, uint8_t, float>>>
parseGd5StateUpdate(const std::string& json) {
    std::vector<std::pair<uint16_t, std::tuple<uint16_t, uint32_t, uint8_t, uint8_t, float>>> result;

    // Walk through the provinces array by finding each {"id": pattern.
    std::string marker = "\"id\"";
    size_t pos = 0;
    while ((pos = json.find(marker, pos)) != std::string::npos) {
        // Find the enclosing object (scan back for '{', forward for '}').
        size_t objStart = json.rfind('{', pos);
        size_t objEnd = json.find('}', pos);
        if (objStart == std::string::npos || objEnd == std::string::npos) break;
        std::string obj = json.substr(objStart, objEnd - objStart + 1);

        int pid = jsonInt(obj, "id");
        std::string ownerIso = jsonStr(obj, "owner");
        int pop = jsonInt(obj, "population");
        int dev = jsonInt(obj, "development");
        int fortGd5 = jsonInt(obj, "fortification");

        // Field scaling: GD5 development 1-20 → OD industry 0-10 (÷2)
        //                GD5 fortification 1-20 → OD fort 0-5 (÷4)
        uint8_t indLevel = (uint8_t)std::max(0, dev / 2);
        uint8_t fort = (uint8_t)std::max(0, fortGd5 / 4);
        uint16_t ownerCid = isoCid(ownerIso);

        // Economy → income (direct pass-through for now).
        // Find "economy" as a float.
        float income = 0.0f;
        auto epos = obj.find("\"economy\"");
        if (epos != std::string::npos) {
            epos = obj.find(':', epos + 9);
            if (epos != std::string::npos) income = (float)std::strtod(obj.c_str() + epos + 1, nullptr);
        }

        if (pid > 0)
            result.push_back({(uint16_t)pid,
                {ownerCid, (uint32_t)pop, indLevel, fort, income}});

        pos = objEnd + 1;
    }
    return result;
}

// ── Order translation: OD JSON orders <-> GD5 JSON orders ──
//
// OD orders are JSON with keys like "pendingMoveOrders" containing arrays of
// order objects with provinceId fields. GD5 orders are JSON with a flat
// "orders" array of {type, ...} objects.
//
// We translate the subset both games understand:
// - Move troops (OD pendingMoveOrders <-> GD5 {type:"move"})
// - Recruit     (OD pendingRecruitments <-> GD5 {type:"recruit"})
// - Upgrade     (OD pendingUpgrades <-> GD5 {type:"upgrade"})
// - Diplomacy   (OD pendingDiplomaticActions <-> GD5 {type:"diplomacy"})
// - Artillery   (OD pendingArtilleryOrders <-> GD5 {type:"bombard"})

// Extract a JSON array from a larger JSON string by key name.
// Returns the array contents (without outer []).
static std::string jsonArray(const std::string& json, const std::string& key) {
    std::string needle = "\"" + key + "\":";
    // The key may also name something else earlier ("research":0.5 beside "research":[...]):
    // take the first occurrence that opens an array.
    size_t pos = std::string::npos;
    for (size_t at = json.find(needle); at != std::string::npos; at = json.find(needle, at + 1)) {
        size_t q = at + needle.size();
        while (q < json.size() && (json[q] == ' ' || json[q] == '\t')) q++;
        if (q < json.size() && json[q] == '[') { pos = q; break; }
    }
    if (pos == std::string::npos) return "";
    pos++; // skip '['
    int depth = 1;
    size_t start = pos;
    while (pos < json.size() && depth > 0) {
        if (json[pos] == '[') depth++;
        else if (json[pos] == ']') depth--;
        pos++;
    }
    if (depth != 0) return "";
    return json.substr(start, pos - 1 - start);
}

// Extract a nested JSON object by key (balanced { }).
static std::string jsonObj(const std::string& json, const std::string& key) {
    std::string needle = "\"" + key + "\":";
    auto pos = json.find(needle);
    if (pos == std::string::npos) return "";
    pos += needle.size();
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t')) pos++;
    if (pos >= json.size() || json[pos] != '{') return "";
    size_t start = pos; pos++; int depth = 1;
    while (pos < json.size() && depth > 0) {
        if (json[pos] == '{') depth++;
        else if (json[pos] == '}') depth--;
        pos++;
    }
    return depth == 0 ? json.substr(start, pos - start) : "";
}

// Extract a JSON array of integers by key.
static std::vector<int> jsonIntArray(const std::string& json, const std::string& key) {
    std::string needle = "\"" + key + "\":";
    auto pos = json.find(needle);
    if (pos == std::string::npos) return {};
    pos += needle.size();
    while (pos < json.size() && json[pos] == ' ') pos++;
    if (pos >= json.size() || json[pos] != '[') return {};
    pos++;
    std::vector<int> result;
    while (pos < json.size() && json[pos] != ']') {
        while (pos < json.size() && (json[pos] == ' ' || json[pos] == ',')) pos++;
        if (pos < json.size() && (json[pos] == '-' || (json[pos] >= '0' && json[pos] <= '9'))) {
            int sign = 1;
            if (json[pos] == '-') { sign = -1; pos++; }
            int v = 0;
            while (pos < json.size() && json[pos] >= '0' && json[pos] <= '9')
                v = v * 10 + (json[pos++] - '0');
            result.push_back(v * sign);
        } else break;
    }
    return result;
}

// Split a JSON array into its top-level objects.
static std::vector<std::string> splitJsonObjects(const std::string& arr) {
    std::vector<std::string> objs;
    int depth = 0;
    size_t start = 0;
    for (size_t i = 0; i < arr.size(); i++) {
        if (arr[i] == '{') { if (depth == 0) start = i; depth++; }
        else if (arr[i] == '}') { depth--; if (depth == 0) objs.push_back(arr.substr(start, i - start + 1)); }
    }
    return objs;
}

// Translate OD order JSON (from mpSerializeOrders) to GD5 order JSON.
// ── Ships ──
// GD5's map has no fleet; OD's does. Each OD ship is shown to GD5 as a naval unit
// in the GD5 province under it, tagged unit_id "od-ship-<index>". GD5's own
// unit_order (MOVE / BOMBARD / DISBAND) on that unit is read back as the OD
// ship order for that index. Position <-> province goes through a coarse grid
// and the province centres, both written by tools/make_nation_map.py.
struct ShipRec { std::string type; int cid = 0; double lat = 0, lon = 0; int health = 100; };
static std::vector<ShipRec> g_ships;                       // OD order
static int g_geoW = 0, g_geoH = 0, g_geoCell = 32;
static std::vector<int> g_geoGrid;                         // GD5 province id per cell
static std::unordered_map<int, std::pair<double, double>> g_geoCenter;   // id -> (lon, lat)

static std::unordered_map<int, std::pair<bool, std::vector<int>>> g_nbr;   // id -> (is water, neighbours)
// Shortest walk from a to b through provinces of the same kind as the mover
// (water for ships, land for armies); the last province may be the other kind
// (a ship ordered at a coast). Empty when there is none.
static std::vector<int> walkPath(int a, int b, bool naval) {
    if (a == b || !g_nbr.count(a) || !g_nbr.count(b)) return {};
    std::unordered_map<int, int> prev{{a, a}};
    std::deque<int> q{a};
    while (!q.empty()) {
        int c = q.front(); q.pop_front();
        for (int n : g_nbr[c].second) {
            if (prev.count(n) || !g_nbr.count(n)) continue;
            if (n != b && g_nbr[n].first != naval) continue;
            prev[n] = c;
            if (n == b) {
                std::vector<int> path;
                for (int x = b; x != a; x = prev[x]) path.push_back(x);
                std::reverse(path.begin(), path.end());
                return path.size() > 40 ? std::vector<int>{} : path;
            }
            q.push_back(n);
        }
    }
    return {};
}

static void loadGeo() {
    {   // neighbours
        std::ifstream nf("/tmp/mygrant_neighbors.txt");
        std::string line;
        while (std::getline(nf, line)) {
            std::istringstream ss(line);
            int id, water, n;
            if (!(ss >> id >> water)) continue;
            auto& e = g_nbr[id];
            e.first = water != 0;
            while (ss >> n) e.second.push_back(n);
        }
    }
    std::ifstream g("/tmp/mygrant_sea_grid.txt");
    if (g && (g >> g_geoW >> g_geoH >> g_geoCell)) {
        g_geoGrid.assign((size_t)g_geoW * g_geoH, 0);
        for (auto& v : g_geoGrid) g >> v;
    }
    std::ifstream c("/tmp/mygrant_prov_center.txt");
    int id; double lon, lat;
    while (c >> id >> lon >> lat) g_geoCenter[id] = {lon, lat};
    std::ifstream sh("/tmp/mygrant_ships.txt");
    int idx, cid, hp; std::string type; double la, lo;
    while (sh >> idx >> type >> cid >> la >> lo >> hp) {
        if ((size_t)idx >= g_ships.size()) g_ships.resize(idx + 1);
        g_ships[idx] = {type, cid, la, lo, hp};
    }
    std::printf("[GDMCL] Geo: %zu centres, grid %dx%d, %zu ships\n",
                g_geoCenter.size(), g_geoW, g_geoH, g_ships.size());
}
static int geoProvinceAt(double lat, double lon) {
    if (g_geoW <= 0) return 0;
    int cx = (int)((lon + 180.0) / 360.0 * g_geoW);
    int cy = (int)((90.0 - lat) / 180.0 * g_geoH);
    cx = std::max(0, std::min(g_geoW - 1, cx));
    cy = std::max(0, std::min(g_geoH - 1, cy));
    return g_geoGrid[(size_t)cy * g_geoW + cx];
}
static const char* gd5ShipName(const std::string& odType) {
    if (odType == "carrier") return "Aircraft Carrier I";
    if (odType == "destroyer") return "Destroyer I";
    return "Carrack I";    // OD's "boat"
}
// OD builds only destroyers and carriers; every other hull maps to the nearest.
static const char* odShipHull(const std::string& gd5Unit) {
    return gd5Unit.rfind("Aircraft Carrier", 0) == 0 ? "carrier" : "destroyer";
}
static bool gd5UnitIsAir(const std::string& n) {
    for (const char* f : {"Biplane", "Monoplane", "Jet ", "Zeppelin", "V1 Flying", "V2 Rocket"})
        if (n.find(f) != std::string::npos) return true;
    return false;
}
static bool gd5UnitIsNaval(const std::string& n) {
    for (const char* f : {"Carrack", "Ironclad", "Pre-Dreadnought", "Dreadnought", "Battleship",
                          "Destroyer", "Submarine", "Aircraft Carrier"})
        if (n.rfind(f, 0) == 0) return true;
    return false;
}

// ── OD client -> GD5 host ──
// What the GD5 host has told us it holds: units per province, in the order GD5
// numbers them (unit_index), and the nation names ISO codes stand for.
struct MirrorUnit { std::string id, type, owner; bool naval = false; };
static std::map<int, std::vector<MirrorUnit>> g_mirror;     // GD5 province id -> units
static std::unordered_map<std::string, std::string> g_isoToName;
static std::unordered_map<std::string, int> g_isoToCid;
static std::unordered_map<int, std::string> g_cidToGd5Name;
static std::unordered_map<std::string, int> g_keyToId;       // "(R, G, B)" -> GD5 province id
// What a GD5 province's building list amounts to in OD's terms: industry is the number of
// factory entries, a fortification the highest "Fort Lvl N" (Dragoman writes OD's levels
// that way, and GD5's own upgrades add to it the same way).
struct BuildLevels { int industry = 0, fort = 0; };
static BuildLevels buildLevelsOf(const std::string& provinceBody) {
    BuildLevels b;
    const std::string bl = jsonArray(provinceBody, "buildings");
    for (size_t at = 0; (at = bl.find('"', at)) != std::string::npos;) {
        auto end = bl.find('"', at + 1); if (end == std::string::npos) break;
        const std::string name = bl.substr(at + 1, end - at - 1);
        if (name.find("Factory") != std::string::npos) b.industry++;
        else if (name.rfind("Fort", 0) == 0) {
            auto sp = name.rfind(' ');
            const int n = sp == std::string::npos ? 0 : std::atoi(name.c_str() + sp + 1);
            b.fort = std::max(b.fort, n > 0 ? n : b.fort + 1);
        }
        at = end + 1;
    }
    return b;
}
static std::map<int, BuildLevels> g_mirrorBuild;            // GD5 province id -> levels
static std::unordered_map<int, std::vector<std::string>> g_queueMine;   // unit_queue items this turn
// A unit name GD5's library has at every date (its first infantry tier); the host
// refuses names it does not know. MYGRANT_RECRUIT_UNIT picks a later tier.
static std::string g_recruitUnit = "Flintlock Infantry I";

static void loadFlat(const char* path, const std::function<void(const std::string&, const std::string&)>& put) {
    std::ifstream f(path);
    std::string raw((std::istreambuf_iterator<char>(f)), {});
    size_t p = 0;
    while (p < raw.size()) {
        auto k1 = raw.find('"', p); if (k1 == std::string::npos) break;
        auto k2 = raw.find('"', k1 + 1); if (k2 == std::string::npos) break;
        auto c = raw.find(':', k2); if (c == std::string::npos) break;
        size_t v = c + 1;
        while (v < raw.size() && raw[v] == ' ') v++;
        std::string val;
        if (v < raw.size() && raw[v] == '"') {
            auto e = raw.find('"', v + 1); if (e == std::string::npos) break;
            val = raw.substr(v + 1, e - v - 1); p = e + 1;
        } else {
            size_t e = v; while (e < raw.size() && raw[e] != ',' && raw[e] != '}') e++;
            val = raw.substr(v, e - v); p = e;
        }
        put(raw.substr(k1 + 1, k2 - k1 - 1), val);
    }
}
static void loadOdSideTables() {
    if (!g_isoToName.empty()) return;
    std::unordered_map<std::string, std::string> cidName;
    loadFlat("/tmp/mygrant_cid_to_name.json", [&](const std::string& k, const std::string& v) {
        cidName[k] = v; g_cidToGd5Name[std::atoi(k.c_str())] = v; });
    loadFlat("/tmp/mygrant_nation_map.json", [&](const std::string& iso, const std::string& cid) {
        auto it = cidName.find(cid);
        if (it != cidName.end()) { g_isoToName[iso] = it->second; g_isoToCid[iso] = std::atoi(cid.c_str()); }
    });
    loadFlat("/tmp/mygrant_id_to_key.json", [&](const std::string& id, const std::string& key) {
        g_keyToId[key] = std::atoi(id.c_str());
    });
    if (const char* u = std::getenv("MYGRANT_RECRUIT_UNIT")) g_recruitUnit = u;
    loadGeo();
}

// Read the units out of a GD5 state frame: {"provinces":{"(R, G, B)":{"units":[{...}]}}}.
// Only provinces the frame names are replaced, so a delta leaves the rest alone.
static void mirrorGd5State(const std::string& json) {
    std::string provs = jsonObj(json, "provinces");
    if (provs.empty()) return;
    size_t pos = 1;
    while (pos < provs.size()) {
        auto k1 = provs.find('"', pos); if (k1 == std::string::npos) break;
        auto k2 = provs.find('"', k1 + 1); if (k2 == std::string::npos) break;
        auto ob = provs.find('{', k2); if (ob == std::string::npos) break;
        int depth = 1; size_t e = ob + 1;
        while (e < provs.size() && depth > 0) { if (provs[e] == '{') depth++; else if (provs[e] == '}') depth--; e++; }
        std::string body = provs.substr(ob, e - ob);
        auto it = g_keyToId.find(provs.substr(k1 + 1, k2 - k1 - 1));
        if (it != g_keyToId.end() && body.find("\"buildings\"") != std::string::npos)
            g_mirrorBuild[it->second] = buildLevelsOf(body);
        if (it != g_keyToId.end() && body.find("\"units\"") != std::string::npos) {
            auto& v = g_mirror[it->second];
            v.clear();
            for (auto& u : splitJsonObjects(jsonArray(body, "units"))) {
                MirrorUnit m;
                m.type = jsonStr(u, "type"); m.owner = jsonStr(u, "owner"); m.id = jsonStr(u, "unit_id");
                m.naval = u.find("\"naval_unit\": true") != std::string::npos ||
                          u.find("\"naval_unit\":true") != std::string::npos || gd5UnitIsNaval(m.type);
                v.push_back(m);
            }
        }
        pos = e;
    }
}

// ── GD5 research and unit names for the OD seat ──
// What the converter wrote (tools/make_gd5_match.py): which GD5 techs stand for
// step k of an OD research line, and the unit names of each tech level. The seat's
// own research is read from the host's state, so an order is built from what the
// host will accept now.
struct StepRow { std::string line; int k; std::string tech; int level; std::vector<std::pair<std::string, int>> needs; };
static std::vector<StepRow> g_resSteps;
static std::unordered_map<std::string, std::vector<std::pair<int, std::string>>> g_unitNames;   // tech -> (level, name)
static std::string g_seatNation;                                    // the GD5 nation the OD client plays
static std::unordered_map<std::string, int> g_seatResearch;         // that nation's tech levels
static void loadResearchTables() {
    static bool done = false;
    if (done) return;
    done = true;
    {
        std::ifstream f("/tmp/mygrant_research_steps.txt");
        std::string line;
        while (std::getline(f, line)) {
            std::istringstream in(line);
            StepRow r;
            if (!(in >> r.line >> r.k >> r.tech >> r.level)) continue;
            std::string need;
            while (in >> need) {
                auto c = need.find(':');
                if (c != std::string::npos) r.needs.push_back({need.substr(0, c), need[c + 1] == '=' ? -1 : std::atoi(need.c_str() + c + 1)});
            }
            g_resSteps.push_back(r);
        }
    }
    {
        std::ifstream f("/tmp/mygrant_units.txt");
        std::string line;
        while (std::getline(f, line)) {
            std::istringstream in(line);
            std::string tech; int level;
            if (!(in >> tech >> level)) continue;
            std::string name; std::getline(in, name);
            if (!name.empty() && name[0] == ' ') name.erase(0, 1);
            g_unitNames[tech].push_back({level, name});
        }
    }
}
static void mirrorSeatResearch(const std::string& stateJson) {
    if (g_seatNation.empty()) return;
    const std::string nd = jsonObj(stateJson, "nation_data");
    if (nd.empty()) return;
    for (const char* sep : {"\": {", "\":{"}) {
        auto at = nd.find("\"" + g_seatNation + sep);
        if (at == std::string::npos) continue;
        const std::string nation = jsonObj(nd.substr(at + g_seatNation.size() + 2), "research");
        if (nation.empty()) return;
        g_seatResearch.clear();
        size_t p = 0;
        while ((p = nation.find('"', p)) != std::string::npos) {
            auto e = nation.find('"', p + 1); if (e == std::string::npos) break;
            const std::string key = nation.substr(p + 1, e - p - 1);
            auto c = nation.find(':', e); if (c == std::string::npos) break;
            g_seatResearch[key] = (int)std::strtol(nation.c_str() + c + 1, nullptr, 10);
            p = nation.find(',', c) == std::string::npos ? nation.size() : nation.find(',', c);
        }
        return;
    }
}
// The best unit of a tech the seat has, or "" if it has none of it yet.
static std::string unitOfTech(const std::string& tech) {
    loadResearchTables();
    auto it = g_unitNames.find(tech);
    if (it == g_unitNames.end()) return "";
    const int have = g_seatResearch.count(tech) ? g_seatResearch[tech] : 1;
    std::string best; int bl = 0;
    for (auto& [lvl, name] : it->second) if (lvl <= have && lvl > bl) { best = name; bl = lvl; }
    return best;
}

// OD's client orders -> GD5's own command list (the `commands` of sync_draft).
// Unit orders name a real unit by its index in the province, building and unit
// queues are sent whole as GD5 expects, and the GD5 host revalidates all of it.
// `notes` collects what has no GD5 form so the player can be told.
static const std::vector<std::string>& odResearchLine(const std::string& cat);
static std::string odOrdersToGd5Json(const std::string& odJson, const fahr::IdMap& idMap,
                                     std::string* notes = nullptr) {
    loadOdSideTables();
    std::string out = "[";
    bool first = true;
    auto append = [&](const std::string& obj) { if (!first) out += ","; first = false; out += obj; };
    auto note = [&](const std::string& t) { if (notes && notes->find(t) == std::string::npos) *notes += t + " "; };
    auto G = [&](int64_t odPid) { return fahr::lookup_od_to_gd5(idMap, odPid); };
    auto pathJson = [&](const std::vector<int>& p, int dest) {
        std::string j = "[";
        if (p.empty()) j += std::to_string(dest);      // no walk known: let GD5 judge the single step
        for (size_t i = 0; i < p.size(); i++) j += (i ? "," : "") + std::to_string(p[i]);
        return j + "]";
    };
    auto unitOrder = [&](int64_t gp, size_t idx, const MirrorUnit& u, const std::string& order) {
        std::string o = "{\"type\":\"unit_order\",\"province_id\":" + std::to_string(gp) +
                        ",\"unit_index\":" + std::to_string(idx);
        if (!u.id.empty()) o += ",\"unit_id\":\"" + u.id + "\"";
        append(o + ",\"order\":" + order + "}");
    };
    // The i-th ship OD speaks of is the i-th naval unit this seat holds, in
    // province order (the same order the other direction numbers them).
    auto nthShip = [&](int64_t n, int64_t& gp, size_t& idx) -> const MirrorUnit* {
        int64_t k = 0;
        for (auto& [pid, units] : g_mirror)
            for (size_t i = 0; i < units.size(); i++)
                if (units[i].naval) { if (k++ == n) { gp = pid; idx = i; return &units[i]; } }
        return nullptr;
    };

    for (auto& obj : splitJsonObjects(jsonArray(odJson, "pendingMoveOrders"))) {
        int64_t gFrom = G(jsonInt(obj, "fromProvince")), gTo = G(jsonInt(obj, "toProvince"));
        int pct = jsonInt(obj, "pct");
        if (gFrom <= 0 || gTo <= 0) continue;
        auto it = g_mirror.find((int)gFrom);
        if (it == g_mirror.end()) { note("Move skipped: no units known in the source province."); continue; }
        std::vector<size_t> land;
        for (size_t i = 0; i < it->second.size(); i++)
            if (!it->second[i].naval && !gd5UnitIsAir(it->second[i].type)) land.push_back(i);
        size_t n = pct <= 0 || pct >= 100 ? land.size() : (land.size() * pct + 99) / 100;
        for (size_t k = 0; k < n && k < land.size(); k++)
            unitOrder(gFrom, land[k], it->second[land[k]],
                      "{\"type\":\"MOVE\",\"path\":" + pathJson(walkPath((int)gFrom, (int)gTo, false), (int)gTo) + "}");
    }

    // Production queues are the WHOLE queue each time.
    std::map<int, std::string> unitQ, bldQ;
    for (auto& obj : splitJsonObjects(jsonArray(odJson, "pendingRecruitments"))) {
        int64_t gp = G(jsonInt(obj, "provinceId"));
        if (gp <= 0) continue;
        int divisions = std::max(1, jsonInt(obj, "count") / 1000);
        for (int d = 0; d < divisions; d++) {
            auto& q = unitQ[(int)gp]; if (!q.empty()) q += ',';
            {
                std::string unit = std::getenv("MYGRANT_RECRUIT_UNIT") ? g_recruitUnit : unitOfTech("infantry_type");
                if (unit.empty()) unit = g_recruitUnit;
                q += "{\"unit_type\":\"" + unit + "\",\"turns_remaining\":2,\"refund\":{}}";
            }
        }
    }
    for (auto& obj : splitJsonObjects(jsonArray(odJson, "pendingShipBuilds"))) {
        int64_t gp = G(jsonInt(obj, "provinceId"));
        if (gp <= 0) continue;
        auto& q = unitQ[(int)gp]; if (!q.empty()) q += ',';
        // The hull OD asked for if GD5 has the tech for it, else the best naval
        // unit the seat does have (a carrack is always there).
        const std::string want = jsonStr(obj, "type");
        std::vector<const char*> ladder = want == "carrier" ? std::vector<const char*>{"aircraft_carrier", "destroyer", "carrack"}
                                        : want == "boat" ? std::vector<const char*>{"carrack"}
                                        : std::vector<const char*>{"destroyer", "carrack"};
        std::string hull;
        size_t used = 0;
        for (; used < ladder.size(); used++) {
            const std::string t = ladder[used];
            if (!g_seatResearch.empty() && g_seatResearch[t] <= 0) continue;
            hull = unitOfTech(t);
            if (!hull.empty()) break;
        }
        if (hull.empty()) { hull = "Carrack I"; used = ladder.size(); }
        if (used > 0) note("GD5 has not researched that hull yet: " + hull + " was queued instead.");
        q += "{\"unit_type\":\"" + hull + "\",\"turns_remaining\":8,\"refund\":{}}";
    }
    std::unordered_map<std::string, int> addedNow;
    for (auto& obj : splitJsonObjects(jsonArray(odJson, "pendingUpgrades"))) {
        int64_t gp = G(jsonInt(obj, "provinceId"));
        std::string t = jsonStr(obj, "type");
        if (gp <= 0) continue;
        const char* kind = t == "industry" ? "Factory" : t == "fortification" ? "Fort" : nullptr;
        if (!kind) { note("Upgrade '" + t + "' has no GD5 building."); continue; }
        // GD5 names a building by the level it reaches. The province's current
        // level is read from the host's own state (g_mirrorBuild), plus what this
        // same draft already adds to it.
        auto bl = g_mirrorBuild.find((int)gp);
        const int have = bl == g_mirrorBuild.end() ? 0 : (t == "industry" ? bl->second.industry : bl->second.fort);
        const int next = have + addedNow[std::to_string(gp) + kind]++;
        std::string name = t == "industry" ? (next == 0 ? "Basic Factory" : "Factory Lvl " + std::to_string(next))
                                           : "Fort Lvl " + std::to_string(next + 1);
        auto& q = bldQ[(int)gp]; if (!q.empty()) q += ',';
        q += "{\"order_type\":\"BUILDING\",\"item_name\":\"" + name + "\",\"turns_remaining\":3,\"refund\":{}}";
    }
    for (auto& [gp, items] : unitQ)
        append("{\"type\":\"province_queue\",\"province_id\":" + std::to_string(gp) +
               ",\"queue\":\"unit_queue\",\"items\":[" + items + "]}");
    for (auto& [gp, items] : bldQ)
        append("{\"type\":\"province_queue\",\"province_id\":" + std::to_string(gp) +
               ",\"queue\":\"building_queue\",\"items\":[" + items + "]}");

    // Diplomacy: {"action","target":ISO} -> country_diplomacy pending, keyed by nation name.
    std::string pend;
    for (auto& obj : splitJsonObjects(jsonArray(odJson, "diplomacy"))) {
        std::string act = jsonStr(obj, "action"), tgt = jsonStr(obj, "target");
        auto nm = g_isoToName.find(tgt);
        const char* g = act == "declare_war" ? "WAR_DECLARATION" : act == "request_ceasefire" ? "CEASEFIRE" :
                        act == "call_to_arms" ? "CALL_TO_ARMS" : act == "request_alliance" ? "FACTION_INVITE" :
                        (act == "break_alliance") ? "LEAVE_FACTION" : act == "propose_trade" ? "TRADE" : nullptr;
        if (!g || nm == g_isoToName.end()) { note("Diplomatic action '" + act + "' has no GD5 form."); continue; }
        if (!pend.empty()) pend += ',';
        pend += "\"" + nm->second + "\":{\"action\":\"" + g + "\",\"turns\":0}";
    }
    if (!pend.empty()) append("{\"type\":\"country_diplomacy\",\"pending\":{" + pend + "},\"responses\":{},\"draft_lists\":{}}");

    {   // claims
        std::string claims = jsonObj(odJson, "claims");
        std::string add, drop;
        for (int pid : jsonIntArray(claims, "add")) { int64_t g = G(pid); if (g > 0) add += (add.empty() ? "" : ",") + std::to_string(g); }
        for (int pid : jsonIntArray(claims, "drop")) { int64_t g = G(pid); if (g > 0) drop += (drop.empty() ? "" : ",") + std::to_string(g); }
        if (!add.empty() || !drop.empty())
            append("{\"type\":\"claim_draft\",\"province_ids\":[" + add + "],\"revoke_ids\":[" + drop + "],\"returns\":[]}");
    }

    // Artillery: the first artillery piece in the province bombards.
    for (auto& obj : splitJsonObjects(jsonArray(odJson, "pendingArtilleryOrders"))) {
        int64_t gFrom = G(jsonInt(obj, "fromProvince")), gTo = G(jsonInt(obj, "targetProvince"));
        auto it = g_mirror.find((int)gFrom);
        if (gFrom <= 0 || gTo <= 0 || it == g_mirror.end()) continue;
        bool done = false;
        for (size_t i = 0; i < it->second.size() && !done; i++) {
            const std::string& t = it->second[i].type;
            if (it->second[i].naval) continue;
            if (t.find("Artillery") == std::string::npos && t.find("Howitzer") == std::string::npos &&
                t.find("Cannon") == std::string::npos) continue;
            unitOrder(gFrom, i, it->second[i], "{\"type\":\"BOMBARD\",\"target_id\":" + std::to_string(gTo) + "}");
            done = true;
        }
        if (!done) note("Artillery order skipped: no artillery known in that province.");
    }

    // Ships: OD index n is this seat's n-th naval unit.
    for (auto& obj : splitJsonObjects(jsonArray(odJson, "pendingShipMoveOrders"))) {
        int64_t gp = 0; size_t idx = 0;
        const MirrorUnit* u = nthShip(jsonInt(obj, "shipIndex"), gp, idx);
        double lon = std::atof(jsonStr(obj, "destLon").c_str()), lat = std::atof(jsonStr(obj, "destLat").c_str());
        if (obj.find("\"destLon\":") != std::string::npos) {
            size_t q = obj.find("\"destLon\":") + 10; lon = std::strtod(obj.c_str() + q, nullptr);
            q = obj.find("\"destLat\":") + 10; lat = std::strtod(obj.c_str() + q, nullptr);
        }
        int dest = geoProvinceAt(lat, lon);
        if (!u || dest <= 0) { note("Ship move skipped: ship or destination not known."); continue; }
        unitOrder(gp, idx, *u, "{\"type\":\"MOVE\",\"path\":" + pathJson(walkPath((int)gp, dest, true), dest) + "}");
    }
    for (auto& obj : splitJsonObjects(jsonArray(odJson, "pendingShipBombardOrders"))) {
        int64_t gp = 0; size_t idx = 0;
        const MirrorUnit* u = nthShip(jsonInt(obj, "shipIndex"), gp, idx);
        int64_t gt = G(jsonInt(obj, "targetProvince"));
        if (!u || gt <= 0) continue;
        unitOrder(gp, idx, *u, "{\"type\":\"BOMBARD\",\"target_id\":" + std::to_string(gt) + "}");
    }
    for (auto& obj : splitJsonObjects(jsonArray(odJson, "pendingScrapShips"))) {
        int64_t gp = 0; size_t idx = 0;
        const MirrorUnit* u = nthShip(jsonInt(obj, "shipIndex"), gp, idx);
        if (u) unitOrder(gp, idx, *u, "{\"type\":\"DISBAND\"}");
    }
    for (auto& obj : splitJsonObjects(jsonArray(odJson, "pendingDisbandOrders"))) {
        int64_t gp = G(jsonInt(obj, "provinceId"));
        auto it = g_mirror.find((int)gp);
        if (gp <= 0 || it == g_mirror.end()) continue;
        size_t n = std::max(1, jsonInt(obj, "count") / 1000);
        for (size_t i = 0; i < it->second.size() && n > 0; i++)
            if (!it->second[i].naval) { unitOrder(gp, i, it->second[i], "{\"type\":\"DISBAND\"}"); n--; }
    }
    // GD5 fleets fight by moving, so an OD engage becomes a move onto the target's water.
    for (auto& obj : splitJsonObjects(jsonArray(odJson, "pendingShipEngageOrders"))) {
        int64_t gp = 0; size_t idx = 0;
        const MirrorUnit* u = nthShip(jsonInt(obj, "shipIndex"), gp, idx);
        const int64_t t = jsonInt(obj, "targetIndex");
        const int dest = (t >= 0 && (size_t)t < g_ships.size()) ? geoProvinceAt(g_ships[t].lat, g_ships[t].lon) : 0;
        if (!u || dest <= 0) { note("Engage skipped: the ship or the target's position is not known."); continue; }
        unitOrder(gp, idx, *u, "{\"type\":\"MOVE\",\"path\":" + pathJson(walkPath((int)gp, dest, true), dest) + "}");
        note("Engage was sent to GD5 as a move onto the target's position (its fleets fight by moving).");
    }
    if (!jsonArray(odJson, "pendingShipDisembarks").empty() || !jsonArray(odJson, "pendingEmbarkations").empty())
        note("Embark and disembark have no GD5 form: GD5 armies cross to a neighbouring province with an ordinary move, so order the army moves directly.");
    if (!jsonArray(odJson, "pendingSpecializations").empty()) note("Specializations have no GD5 form.");
    {
        // OD research order -> the GD5 techs that stand for it (what the seat
        // still lacks of the steps up to that node).
        loadResearchTables();
        static const std::vector<const char*> kLines = {"industry", "resources", "recruit", "artillery", "navy", "army"};
        std::vector<std::string> want;
        for (auto& obj : splitJsonObjects(jsonArray(odJson, "research"))) {
            const std::string node = jsonStr(obj, "node");
            if (node.empty()) continue;   // an idle research group
            std::string line; int k = 0;
            for (auto l : kLines) {
                const auto& nodes = odResearchLine(l);
                for (size_t i = 0; i < nodes.size(); i++) if (nodes[i] == node) { line = l; k = (int)i + 1; }
            }
            if (line.empty()) { note("OD research '" + node + "' has no GD5 tech."); continue; }
            bool any = false;
            for (auto& r : g_resSteps)
                if (r.line == line && r.k <= k && (g_seatResearch.count(r.tech) ? g_seatResearch[r.tech] : 0) < r.level &&
                    std::all_of(r.needs.begin(), r.needs.end(), [&](const std::pair<std::string, int>& n) {
                        const int have = g_seatResearch.count(n.first) ? g_seatResearch[n.first] : 0;
                        const int own = g_seatResearch.count(r.tech) ? g_seatResearch[r.tech] : 0;
                        return have >= (n.second < 0 ? own + 1 : n.second); })) {
                    if (std::find(want.begin(), want.end(), r.tech) == want.end()) want.push_back(r.tech);
                    any = true;
                }
            if (!any) note("OD research '" + node + "' is already matched in GD5.");
        }
        if (want.size() > 3) want.resize(3);
        if (!want.empty()) {
            std::string names;
            for (auto& t : want) names += (names.empty() ? "" : ",") + std::string("\"") + t + "\"";
            append("{\"type\":\"research_queue\",\"tech_names\":[" + names + "]}");
        }
    }

    out += "]";
    return out;
}

// What the translator could not carry to OD: sent back to GD5 as an error so the
// player is told, instead of the order vanishing.
static std::string g_orderNote;
// GD5 re-sends a whole production queue each sync, old items included. Only what
// is new since the last SUBMITTED turn is an order.
static std::unordered_map<std::string, int> g_queueBase, g_queueCur;
static std::unordered_map<std::string, int> g_queuePend;
static int g_queuePendTurn = -1;

// GD5 names nations by name, OD's diplomacy takes ISO codes. Filled at startup.
static std::unordered_map<std::string, std::string> g_nameToIso;

// GD5 and OD research trees are different trees (GD5: named units and factory
// techs; OD: effect nodes). They are matched by what the tech is FOR: a GD5
// tech names a category, and each category walks an ordered list of OD nodes.
// The first node of the line is sent with auto-advance on, so OD walks down the
// line itself as each node completes (a draft is re-sent many times a turn, so
// the bridge does not move a cursor). If that first node is already done, OD
// refuses it and the group idles. OD refuses a node it cannot research yet and says so in its log; a refusal
// skips that one choice, never the turn.
static const char* odResearchCategory(const std::string& tech) {
    static const std::pair<const char*, const char*> kMap[] = {
        {"basic_factory","industry"},{"factory","industry"},{"assembly_line","industry"},
        {"continuous_assembly_line","industry"},{"conveyor_belt","industry"},{"machine_tools","industry"},
        {"steam_hammer","industry"},{"bessemer_process","industry"},{"electricity","industry"},
        {"industry_4_0","industry"},{"industry_5_0","industry"},{"just_in_time_manufacturing","industry"},
        {"industrial_robot","industry"},{"computer_numerical_control","industry"},{"3d_printing","industry"},
        {"stanford_arm","industry"},{"asea_irb_6","industry"},{"waltham_system","industry"},
        {"metal_shaper","industry"},{"mechanical_reaper","industry"},{"industrial_air_compressor","industry"},
        {"lightbulb","industry"},{"diesel_engine","industry"},{"internet_of_things","industry"},
        {"fuel_refining","resources"},{"resource_refining","resources"},{"bergius_process","resources"},
        {"basic_recruitment","recruit"},{"general_recruitment","recruit"},{"recruitment_buildings","recruit"},
        {"infantry_type","recruit"},{"militia","recruit"},{"cavalry","recruit"},
        {"artillery","artillery"},{"ww1_railroad_gun","artillery"},{"ww2_railroad_gun","artillery"},
        {"railgun","artillery"},{"electromagnetic_launcher","artillery"},{"v1_flying_bomb","artillery"},
        {"v2_rocket","artillery"},{"landkreuzer_p1000_ratte","artillery"},{"landkreuzer_p1500_monster","artillery"},
        {"carrack","navy"},{"ironclad","navy"},{"pre-dreadnought","navy"},{"dreadnought","navy"},
        {"battleship","navy"},{"destroyer","navy"},{"submarine","navy"},{"aircraft_carrier","navy"}};
    for (auto& m : kMap) if (tech == m.first) return m.second;
    return "army";   // vehicles, tanks, aircraft: the closest OD line is the army doctrine
}
static const std::vector<std::string>& odResearchLine(const std::string& cat) {
    static const std::unordered_map<std::string, std::vector<std::string>> kLine = {
        {"industry",  {"ind1","ind2","ind3","ind4","ind5","ind_res","ind6","ind7","ind8","ind9","ind10"}},
        {"resources", {"ind_res","ind_res2"}},
        {"recruit",   {"conscript1","conscript2","conscript3","conscript4","conscript5","conscript6"}},
        {"artillery", {"arty1","arty2","arty3","arty4a","arty5","arty6a"}},
        {"navy",      {"navy1","navy2","navy3","navy4","navy5","navy6","navy7","navy8","navy9","navy10"}},
        {"army",      {"basic_training","professional_army","def_tactics","combined_arms",
                       "logistics","elite_training","modern_warfare"}}};
    return kLine.at(cat);
}
// What OD has already researched for the seated country at the start. OD fills
// this from a fixed tier table (Game::initResearchTrees); the bridge mirrors it
// so a line is entered at the first node that is not already done. A scenario
// with different starting research would need its own table.
static std::unordered_set<std::string> g_startResearched;
static std::vector<std::string> odStartNodes(const std::string& iso) {
    static const char* tier1[] = {"USA","CHN","GBR","FRA","DEU","JPN"};
    static const char* tier2[] = {"ITA","BRA","RUS","CAN","MEX","IDN","ESP","TUR","THA","CHE","POL","NLD",
        "SAU","AUS","KOR","SWE","NOR","DNK","BEL","AUT","CZE","FIN","PRT","GRC","IRL"};
    for (auto t : tier1) if (iso == t)
        return {"fort1","fort2","fort3","ind1","ind2","ind3","ind4","ind5","port1","port2","port3",
                "basic_training","navy1","navy2","arty1"};
    for (auto t : tier2) if (iso == t)
        return {"fort1","fort2","ind1","ind2","ind3","port1","port2","basic_training","navy1","arty1"};
    return {"ind1", "basic_training"};
}
static void seedStartResearch(const std::string& iso) {
    g_startResearched.clear();
    for (auto& n : odStartNodes(iso)) g_startResearched.insert(n);
}
// The state an OD client is told at the start (Game::loadStateJson): the research every
// country begins with, which a joiner would otherwise not have.
// The OD nodes a GD5 seat's research stands for: along each line, every node up to the
// last step whose GD5 techs (and all the steps before it) the seat has reached.
static std::vector<std::string> seatOdNodes() {
    std::vector<std::string> out;
    static const std::vector<const char*> kLines = {"industry", "resources", "recruit", "artillery", "navy", "army"};
    for (auto l : kLines) {
        int done = 0;
        for (int k = 1; k <= (int)odResearchLine(l).size(); k++) {
            bool ok = true;
            for (auto& r : g_resSteps)
                if (r.line == l && r.k <= k && (g_seatResearch.count(r.tech) ? g_seatResearch[r.tech] : 0) < r.level) ok = false;
            if (!ok) break;
            done = k;
        }
        for (int i = 0; i < done; i++) out.push_back(odResearchLine(l)[i]);
    }
    return out;
}
static std::string odStartStateJson(int seatCid = 0, const std::vector<std::string>& seatNodes = {}) {
    loadOdSideTables();
    std::string rs;
    auto add = [&](int cid, const std::string& n) {
        rs += (rs.empty() ? "" : ",") + std::string("{\"countryId\":") + std::to_string(cid) + ",\"nodeId\":\"" + n + "\"}";
    };
    for (auto& [iso, cid] : g_isoToCid) {
        for (auto& n : odStartNodes(iso)) add(cid, n);
        if (cid == seatCid) for (auto& n : seatNodes) add(cid, n);
    }
    return "{\"researched\":[" + rs + "]}";
}

// Translate GD5 order JSON to OD order JSON (mpApplyOrders format).
static std::string gd5OrdersToOdJson(const std::string& gd5Orders,
                                      const fahr::IdMap& idMap) {
    std::string odJson = "{";
    bool firstKey = true;
    auto appendKey = [&](const std::string& key) {
        if (!firstKey) odJson += ",";
        firstKey = false;
        odJson += "\"" + key + "\":[";
    };

    std::string moves, recruits, upgrades, diplos, artys;
    std::string shipBuilds, shipMoves, shipEngages, shipBombards, disembarks, embarks, scraps;
    std::string specs, disbands, withdraws, researchOut, claimAdd, claimDrop;
    int researchGroups = 0;
    g_orderNote.clear();
    g_queueCur.clear();
    bool mFirst = true, rFirst = true, uFirst = true, dFirst = true, aFirst = true;
    bool sbFirst = true, smFirst = true, seFirst = true, sbmFirst = true,
         deFirst = true, emFirst = true, scFirst = true;
    bool specFirst = true, disbFirst = true, wdFirst = true;

    for (auto& obj : splitJsonObjects(gd5Orders)) {
        std::string type = jsonStr(obj, "type");

        if (type == "unit_order" && jsonStr(obj, "unit_id").rfind("od-ship-", 0) == 0) {
            const int ship = std::atoi(jsonStr(obj, "unit_id").c_str() + 8);
            const std::string orderJ = jsonObj(obj, "order");
            const std::string ot = jsonStr(orderJ, "type");
            if (ship < 0 || (size_t)ship >= g_ships.size()) continue;
            if (ot == "MOVE") {
                auto path = jsonIntArray(orderJ, "path");
                if (path.empty()) continue;
                const int dest = path.back();
                // Sailing onto a province held by another country's ship is an attack.
                int target = -1;
                for (size_t i = 0; i < g_ships.size(); i++)
                    if ((int)i != ship && g_ships[i].cid != g_ships[ship].cid &&
                        geoProvinceAt(g_ships[i].lat, g_ships[i].lon) == dest) { target = (int)i; break; }
                if (target >= 0) {
                    if (!seFirst) shipEngages += ",";
                    seFirst = false;
                    shipEngages += "{\"shipIndex\":" + std::to_string(ship) +
                                   ",\"targetIndex\":" + std::to_string(target) + "}";
                    std::printf("[GDMCL]   ship %d engages ship %d\n", ship, target);
                    continue;
                }
                auto c = g_geoCenter.find(dest);
                if (c == g_geoCenter.end()) continue;
                char buf[160];
                std::snprintf(buf, sizeof buf, "{\"shipIndex\":%d,\"destLon\":%.4f,\"destLat\":%.4f}",
                              ship, c->second.first, c->second.second);
                if (!smFirst) shipMoves += ",";
                smFirst = false;
                shipMoves += buf;
                std::printf("[GDMCL]   ship %d MOVE -> prov %d (%.2f, %.2f)\n", ship, dest,
                            c->second.first, c->second.second);
            } else if (ot == "BOMBARD") {
                int64_t oTgt = fahr::lookup_gd5_to_od(idMap, jsonInt(orderJ, "target_id"));
                if (oTgt <= 0) continue;
                if (!sbmFirst) shipBombards += ",";
                sbmFirst = false;
                shipBombards += "{\"shipIndex\":" + std::to_string(ship) +
                                ",\"targetProvince\":" + std::to_string(oTgt) + ",\"ammoType\":0}";
            } else if (ot == "DISBAND") {
                if (!scFirst) scraps += ",";
                scFirst = false;
                scraps += "{\"shipIndex\":" + std::to_string(ship) + "}";
            }
            continue;
        }
        if (type == "unit_order") {
            int64_t pid = jsonInt(obj, "province_id");
            // Extract nested "order" object by brace matching.
            std::string orderJson;
            {
                auto orderStart = obj.find("\"order\"");
                if (orderStart != std::string::npos) {
                    auto braceStart = obj.find('{', orderStart + 7);
                    if (braceStart != std::string::npos) {
                        int depth = 0;
                        size_t braceEnd = braceStart;
                        for (size_t i = braceStart; i < obj.size(); i++) {
                            if (obj[i] == '{') depth++;
                            else if (obj[i] == '}') { depth--; if (depth == 0) { braceEnd = i; break; } }
                        }
                        orderJson = obj.substr(braceStart, braceEnd - braceStart + 1);
                    }
                }
            }
            std::string orderType = jsonStr(orderJson, "type");
            int64_t oPid = fahr::lookup_gd5_to_od(idMap, pid);

            if (oPid <= 0) continue;
            if (orderType == "MOVE") {
                // GD5's native MOVE carries a path; the flattened form a
                // destination. A move with neither is not an order, and OD
                // rejects the whole batch for a province id of 0.
                int64_t dst = jsonInt(orderJson, "destination");
                if (dst <= 0) {
                    // OD moves one step: the first province on the path that is
                    // not the one the army already stands in.
                    for (int step : jsonIntArray(orderJson, "path")) {
                        if (step != pid) { dst = step; break; }
                    }
                }
                if (dst <= 0) continue;
                int64_t oDst = fahr::lookup_gd5_to_od(idMap, dst);
                if (oDst <= 0) continue;
                if (!mFirst) moves += ",";
                mFirst = false;
                moves += "{\"fromProvince\":" + std::to_string(oPid) +
                         ",\"toProvince\":" + std::to_string(oDst) +
                         ",\"pct\":100,\"countryId\":0,\"troopType\":-1}";
            } else if (orderType == "BOMBARD") {
                int64_t tgt = jsonInt(orderJson, "target");
                if (tgt <= 0) tgt = jsonInt(orderJson, "target_id");
                int64_t ammo = jsonInt(orderJson, "ammo_type");
                int64_t oTgt = fahr::lookup_gd5_to_od(idMap, tgt);
                if (oTgt <= 0) continue;   // province 0 fails OD's whole batch
                if (!aFirst) artys += ",";
                aFirst = false;
                artys += "{\"fromProvince\":" + std::to_string(oPid) +
                         ",\"targetProvince\":" + std::to_string(oTgt) +
                         ",\"ammoType\":" + std::to_string(ammo) + "}";
            }
        } else if (type == "province_queue" && obj.find("\"items\"") == std::string::npos) {
            // Flattened form. GD5's native queue has "items" and is handled
            // by the later province_queue branch; matching it here emitted a
            // zero recruit or a level-1 upgrade for every empty queue.
            int64_t pid = jsonInt(obj, "province_id");
            std::string queue = jsonStr(obj, "queue");
            int64_t count = jsonInt(obj, "count");
            int64_t oPid = fahr::lookup_gd5_to_od(idMap, pid);
            if (oPid < 0) continue;
            if (queue == "unit_queue") {
                if (!rFirst) recruits += ",";
                rFirst = false;
                recruits += "{\"provinceId\":" + std::to_string(oPid) +
                            ",\"count\":" + std::to_string(count * 1000) +
                            ",\"turnsRemaining\":1,\"troopType\":0}";
            } else if (queue == "building_queue") {
                if (!uFirst) upgrades += ",";
                uFirst = false;
                upgrades += "{\"provinceId\":" + std::to_string(oPid) +
                            ",\"type\":\"industry\",\"targetLevel\":1,\"turnsRemaining\":1}";
            }
        } else if (type == "country_diplomacy") {
            // GD5: "pending": {"<nation>": {"action": "WAR_DECLARATION", "turns": 0, ...}}.
            // Entries with turns > 0 are already in flight; only new ones are orders.
            static const std::pair<const char*, const char*> kAct[] = {
                {"WAR_DECLARATION", "declare_war"}, {"CEASEFIRE", "request_ceasefire"},
                {"PEACE_TREATY", "request_ceasefire"}, {"CALL_TO_ARMS", "call_to_arms"},
                {"FACTION_INVITE", "request_alliance"}, {"JOIN_FACTION_REQ", "request_alliance"},
                {"LEAVE_FACTION", "break_alliance"}, {"DISBAND_FACTION", "break_alliance"},
                {"TRADE", "propose_trade"}};
            std::string pend = jsonObj(obj, "pending");
            size_t i = 0;
            while ((i = pend.find('"', i)) != std::string::npos) {
                size_t e = pend.find('"', i + 1);
                if (e == std::string::npos) break;
                std::string name = pend.substr(i + 1, e - i - 1);
                size_t b = pend.find('{', e);
                if (b == std::string::npos) break;
                int depth = 0; size_t k = b;
                for (; k < pend.size(); k++) {
                    if (pend[k] == '{') depth++;
                    else if (pend[k] == '}' && --depth == 0) break;
                }
                std::string info = pend.substr(b, k - b + 1);
                i = k + 1;
                if (jsonInt(info, "turns") > 0) continue;
                std::string gact = jsonStr(info, "action");
                const char* oact = nullptr;
                for (auto& m : kAct) if (gact == m.first) oact = m.second;
                auto iso = g_nameToIso.find(name);
                if (!oact || iso == g_nameToIso.end()) continue;
                if (!dFirst) diplos += ",";
                dFirst = false;
                diplos += std::string("{\"action\":\"") + oact + "\",\"target\":\"" + iso->second + "\"}";
                std::printf("[GDMCL]   diplomacy %s -> %s %s\n", gact.c_str(), oact, iso->second.c_str());
            }
        } else if (type == "claim_draft") {
            // GD5: province_ids = the claim queue, revoke_ids = claims to drop.
            for (int pid : jsonIntArray(obj, "province_ids")) {
                int64_t o = fahr::lookup_gd5_to_od(idMap, pid);
                if (o <= 0) continue;
                if (!claimAdd.empty()) claimAdd += ",";
                claimAdd += std::to_string(o);
            }
            for (int pid : jsonIntArray(obj, "revoke_ids")) {
                int64_t o = fahr::lookup_gd5_to_od(idMap, pid);
                if (o <= 0) continue;
                if (!claimDrop.empty()) claimDrop += ",";
                claimDrop += std::to_string(o);
            }
        } else if (type == "research_queue") {
            // One OD research group per queued tech, up to OD's three.
            std::string names = jsonArray(obj, "tech_names");
            size_t i = 0;
            while (researchGroups < 3 && (i = names.find('"', i)) != std::string::npos) {
                size_t e = names.find('"', i + 1);
                if (e == std::string::npos) break;
                std::string tech = names.substr(i + 1, e - i - 1);
                i = e + 1;
                std::string cat = odResearchCategory(tech);
                const auto& line = odResearchLine(cat);
                size_t cur = 0;
                while (cur + 1 < line.size() && g_startResearched.count(line[cur])) cur++;
                if (researchGroups) researchOut += ",";
                researchOut += "{\"node\":\"" + line[cur] + "\",\"share\":50,\"auto\":true}";
                std::printf("[GDMCL]   research %s -> %s/%s\n", tech.c_str(), cat.c_str(), line[cur].c_str());
                researchGroups++;
            }
            // An empty queue pauses nothing on the OD side: leave OD's choice be.
        } else if (type == "move") {
            int64_t from = jsonInt(obj, "from");
            int64_t to = jsonInt(obj, "to");
            int64_t pct = jsonInt(obj, "pct");
            if (pct < 0) pct = 50;
            int64_t oFrom = fahr::lookup_gd5_to_od(idMap, from);
            int64_t oTo = fahr::lookup_gd5_to_od(idMap, to);
            if (oFrom < 0 || oTo < 0) continue;
            if (!mFirst) moves += ",";
            mFirst = false;
            moves += "{\"fromProvince\":" + std::to_string(oFrom) +
                     ",\"toProvince\":" + std::to_string(oTo) +
                     ",\"pct\":" + std::to_string(pct) +
                     ",\"countryId\":0,\"troopType\":-1}";
        } else if (type == "recruit") {
            int64_t pid = jsonInt(obj, "province");
            int64_t count = jsonInt(obj, "count");
            int64_t oPid = fahr::lookup_gd5_to_od(idMap, pid);
            if (oPid < 0) continue;
            if (!rFirst) recruits += ",";
            rFirst = false;
            recruits += "{\"provinceId\":" + std::to_string(oPid) +
                        ",\"count\":" + std::to_string(count) +
                        ",\"turnsRemaining\":1,\"troopType\":0}";
        } else if (type == "upgrade") {
            int64_t pid = jsonInt(obj, "province");
            std::string utype = jsonStr(obj, "upgrade_type");
            int64_t level = jsonInt(obj, "level");
            int64_t oPid = fahr::lookup_gd5_to_od(idMap, pid);
            if (oPid < 0) continue;
            int64_t oLevel = level;
            if (utype == "industry") oLevel = fahr::scale_industry_gd5_to_od(level);
            else if (utype == "fortification") oLevel = fahr::scale_fort_gd5_to_od(level);
            if (!uFirst) upgrades += ",";
            uFirst = false;
            upgrades += "{\"provinceId\":" + std::to_string(oPid) +
                        ",\"type\":\"" + utype +
                        "\",\"targetLevel\":" + std::to_string(oLevel) +
                        ",\"turnsRemaining\":1}";
        } else if (type == "diplomacy") {
            std::string src = jsonStr(obj, "source");
            std::string tgt = jsonStr(obj, "target");
            std::string act = jsonStr(obj, "action");
            if (tgt.empty() || act.empty()) continue;
            if (!dFirst) diplos += ",";
            dFirst = false;
            (void)src;
            diplos += "{\"action\":\"" + act + "\",\"target\":\"" + tgt + "\"}";
        } else if (type == "bombard") {
            int64_t from = jsonInt(obj, "from");
            int64_t to = jsonInt(obj, "target");
            if (to <= 0) to = jsonInt(obj, "target_id");
            int64_t ammo = jsonInt(obj, "ammo");
            int64_t oFrom = fahr::lookup_gd5_to_od(idMap, from);
            int64_t oTo = fahr::lookup_gd5_to_od(idMap, to);
            if (oFrom <= 0 || oTo <= 0) continue;
            if (!aFirst) artys += ",";
            aFirst = false;
            artys += "{\"fromProvince\":" + std::to_string(oFrom) +
                     ",\"targetProvince\":" + std::to_string(oTo) +
                     ",\"ammoType\":" + std::to_string(ammo) + "}";
        } else if (type == "ship_build") {
            int64_t pid = jsonInt(obj, "province");
            int64_t stype = jsonInt(obj, "ship_type");
            int64_t oPid = fahr::lookup_gd5_to_od(idMap, pid);
            if (oPid < 0) continue;
            if (!sbFirst) shipBuilds += ",";
            sbFirst = false;
            shipBuilds += "{\"provinceId\":" + std::to_string(oPid) +
                          ",\"type\":" + std::to_string(stype) +
                          ",\"turnsRemaining\":1}";
        } else if (type == "ship_move") {
            int64_t idx = jsonInt(obj, "ship");
            auto lon = jsonStr(obj, "lon");
            auto lat = jsonStr(obj, "lat");
            // An empty coordinate made the whole orders object invalid JSON.
            if (lon.empty() || lat.empty()) continue;
            if (!smFirst) shipMoves += ",";
            smFirst = false;
            shipMoves += "{\"shipIndex\":" + std::to_string(idx) +
                         ",\"destLon\":" + lon + ",\"destLat\":" + lat + "}";
        } else if (type == "ship_engage") {
            int64_t idx = jsonInt(obj, "ship");
            int64_t tgt = jsonInt(obj, "target_ship");
            if (!seFirst) shipEngages += ",";
            seFirst = false;
            shipEngages += "{\"shipIndex\":" + std::to_string(idx) +
                           ",\"targetIndex\":" + std::to_string(tgt) + "}";
        } else if (type == "ship_bombard") {
            int64_t idx = jsonInt(obj, "ship");
            int64_t tgt = jsonInt(obj, "target");
            int64_t ammo = jsonInt(obj, "ammo");
            int64_t oTgt = fahr::lookup_gd5_to_od(idMap, tgt);
            if (oTgt < 0) continue;
            if (!sbmFirst) shipBombards += ",";
            sbmFirst = false;
            shipBombards += "{\"shipIndex\":" + std::to_string(idx) +
                            ",\"targetProvince\":" + std::to_string(oTgt) +
                            ",\"ammoType\":" + std::to_string(ammo) + "}";
        } else if (type == "disembark") {
            int64_t idx = jsonInt(obj, "ship");
            int64_t tgt = jsonInt(obj, "target");
            int64_t oTgt = fahr::lookup_gd5_to_od(idMap, tgt);
            if (oTgt < 0) continue;
            if (!deFirst) disembarks += ",";
            deFirst = false;
            disembarks += "{\"shipIndex\":" + std::to_string(idx) +
                          ",\"targetProvince\":" + std::to_string(oTgt) + "}";
        } else if (type == "embark") {
            int64_t pid = jsonInt(obj, "province");
            int64_t count = jsonInt(obj, "count");
            int64_t oPid = fahr::lookup_gd5_to_od(idMap, pid);
            if (oPid < 0) continue;
            if (!emFirst) embarks += ",";
            emFirst = false;
            embarks += "{\"provinceId\":" + std::to_string(oPid) +
                       ",\"count\":" + std::to_string(count) +
                       ",\"turnsRemaining\":1}";
        } else if (type == "scrap_ship") {
            int64_t idx = jsonInt(obj, "ship");
            if (!scFirst) scraps += ",";
            scFirst = false;
            scraps += "{\"shipIndex\":" + std::to_string(idx) + "}";
        } else if (type == "specialize") {
            int64_t pid = jsonInt(obj, "province");
            std::string spec = jsonStr(obj, "specialization");
            int64_t oPid = fahr::lookup_gd5_to_od(idMap, pid);
            if (oPid < 0) continue;
            if (!specFirst) specs += ",";
            specFirst = false;
            specs += "{\"provinceId\":" + std::to_string(oPid) +
                     ",\"specialization\":\"" + spec + "\"}";
        } else if (type == "disband") {
            int64_t pid = jsonInt(obj, "province");
            int64_t count = jsonInt(obj, "count");
            int64_t oPid = fahr::lookup_gd5_to_od(idMap, pid);
            if (oPid < 0) continue;
            if (!disbFirst) disbands += ",";
            disbFirst = false;
            disbands += "{\"provinceId\":" + std::to_string(oPid) +
                        ",\"count\":" + std::to_string(count) + "}";
        } else if (type == "withdraw") {
            int64_t pid = jsonInt(obj, "province");
            int64_t oPid = fahr::lookup_gd5_to_od(idMap, pid);
            if (oPid < 0) continue;
            if (!wdFirst) withdraws += ",";
            wdFirst = false;
            withdraws += "{\"provinceId\":" + std::to_string(oPid) + "}";

        // ── GD5 native format: unit_order ──
        } else if (type == "unit_order") {
            std::string order = jsonObj(obj, "order");
            if (order.empty()) continue;
            std::string orderType = jsonStr(order, "type");
            int64_t fromPid = jsonInt(obj, "province_id");

            if (orderType == "MOVE") {
                auto path = jsonIntArray(order, "path");
                if (path.empty()) continue;
                int64_t oFrom = fahr::lookup_gd5_to_od(idMap, fromPid);
                int64_t oTo = fahr::lookup_gd5_to_od(idMap, path[0]);
                if (oFrom < 0 || oTo < 0) continue;
                if (!mFirst) moves += ",";
                mFirst = false;
                moves += "{\"fromProvince\":" + std::to_string(oFrom) +
                         ",\"toProvince\":" + std::to_string(oTo) +
                         ",\"pct\":100,\"countryId\":0,\"troopType\":-1}";
                std::printf("[GDMCL]   unit_order MOVE: gd5 %lld->%lld = od %lld->%lld\n",
                            (long long)fromPid, (long long)path[0],
                            (long long)oFrom, (long long)oTo);
            } else if (orderType == "BOMBARD") {
                int64_t targetId = jsonInt(order, "target_id");
                int64_t oFrom = fahr::lookup_gd5_to_od(idMap, fromPid);
                int64_t oTo = fahr::lookup_gd5_to_od(idMap, targetId);
                if (oFrom < 0 || oTo < 0) continue;
                if (!aFirst) artys += ",";
                aFirst = false;
                artys += "{\"fromProvince\":" + std::to_string(oFrom) +
                         ",\"targetProvince\":" + std::to_string(oTo) +
                         ",\"ammoType\":0}";
            }

        // ── GD5 native format: province_queue ──
        } else if (type == "province_queue") {
            // GD5's own queue: items are {"unit_type": ...} or
            // {"order_type":"BUILDING","item_name": ...}, and the list is the
            // WHOLE queue, so only the growth since the last submitted turn counts.
            int64_t pid = jsonInt(obj, "province_id");
            int64_t oPid = fahr::lookup_gd5_to_od(idMap, pid);
            if (oPid <= 0) continue;
            std::string queue = jsonStr(obj, "queue");
            std::string items = jsonArray(obj, "items");
            if (items.empty()) continue;
            std::unordered_map<std::string, int> seen;
            for (auto& item : splitJsonObjects(items)) {
                std::string name = (queue == "unit_queue") ? jsonStr(item, "unit_type") : jsonStr(item, "item_name");
                if (name.empty()) continue;
                if (queue == "building_queue" && jsonStr(item, "order_type") != "BUILDING" &&
                    !jsonStr(item, "order_type").empty()) continue;   // CORE and the like have no OD form
                std::string key = std::to_string(pid) + "|" + queue + "|" + name;
                int n = ++seen[key];
                g_queueCur[key] = n;
                auto bi = g_queueBase.find(key);
                if (n <= (bi == g_queueBase.end() ? 0 : bi->second)) continue;   // already ordered
                if (queue == "unit_queue") {
                    if (gd5UnitIsNaval(name)) {
                        if (!sbFirst) shipBuilds += ",";
                        sbFirst = false;
                        shipBuilds += "{\"provinceId\":" + std::to_string(oPid) +
                                      ",\"type\":\"" + odShipHull(name) + "\"}";
                        std::printf("[GDMCL]   build %s -> OD %s at %lld\n", name.c_str(), odShipHull(name), (long long)oPid);
                    } else {
                        // One GD5 division is 1000 troops (cost_manpower), the same
                        // factor the army sync uses the other way.
                        if (!rFirst) recruits += ",";
                        rFirst = false;
                        recruits += "{\"provinceId\":" + std::to_string(oPid) +
                                    ",\"count\":1000,\"turnsRemaining\":1,\"troopType\":0}";
                    }
                } else if (queue == "building_queue") {
                    // OD raises a level per order and ignores any target level,
                    // so each queued level is one order of the right kind.
                    const char* odType = nullptr;
                    if (name.rfind("Factory Lvl", 0) == 0 || name == "Basic Factory") odType = "industry";
                    else if (name.rfind("Fort Lvl", 0) == 0) odType = "fortification";
                    if (!odType) continue;   // recruitment centres: OD has none
                    if (!uFirst) upgrades += ",";
                    uFirst = false;
                    upgrades += "{\"provinceId\":" + std::to_string(oPid) + ",\"type\":\"" + odType + "\"}";
                }
            }
        } else if (type == "puppet_draft") {
            // A draft of puppets GD5 already holds. OD has no player-controlled
            // puppets (only campaign scripts make them), so an empty draft is
            // nothing to do and a non-empty one says so.
            if (!jsonArray(obj, "puppet_order").empty() || !jsonArray(obj, "release_subjects").empty())
                g_orderNote = "OD has no equivalent of puppet orders: they were not sent to the OD game.";
        } else if (type == "volunteer_draft") {
            g_orderNote = "OD has no equivalent of volunteer divisions: this offer was not sent to the OD game.";
        }
    }

    if (!moves.empty()) { appendKey("pendingMoveOrders"); odJson += moves + "]"; }
    if (!recruits.empty()) { appendKey("pendingRecruitments"); odJson += recruits + "]"; }
    if (!upgrades.empty()) { appendKey("pendingUpgrades"); odJson += upgrades + "]"; }
    if (!diplos.empty()) { appendKey("diplomacy"); odJson += diplos + "]"; }
    if (!researchOut.empty()) { appendKey("research"); odJson += researchOut + "]"; }
    if (!claimAdd.empty() || !claimDrop.empty()) {
        if (!firstKey) odJson += ",";
        firstKey = false;
        odJson += "\"claims\":{\"add\":[" + claimAdd + "],\"drop\":[" + claimDrop + "]}";
    }
    if (!artys.empty()) { appendKey("pendingArtilleryOrders"); odJson += artys + "]"; }
    if (!shipBuilds.empty()) { appendKey("pendingShipBuilds"); odJson += shipBuilds + "]"; }
    if (!shipMoves.empty()) { appendKey("pendingShipMoveOrders"); odJson += shipMoves + "]"; }
    if (!shipEngages.empty()) { appendKey("pendingShipEngageOrders"); odJson += shipEngages + "]"; }
    if (!shipBombards.empty()) { appendKey("pendingShipBombardOrders"); odJson += shipBombards + "]"; }
    if (!disembarks.empty()) { appendKey("pendingShipDisembarks"); odJson += disembarks + "]"; }
    if (!embarks.empty()) { appendKey("pendingEmbarkations"); odJson += embarks + "]"; }
    if (!scraps.empty()) { appendKey("pendingScrapShips"); odJson += scraps + "]"; }
    if (!specs.empty()) { appendKey("pendingSpecializations"); odJson += specs + "]"; }
    if (!disbands.empty()) { appendKey("pendingDisbandOrders"); odJson += disbands + "]"; }
    if (!withdraws.empty()) { appendKey("pendingWithdraws"); odJson += withdraws + "]"; }

    odJson += "}";
    return odJson;
}

// ── Province translation: OD binary deltas <-> GD5 JSON provinces ──

static std::string odDeltasToGd5Json(const std::vector<ProvinceDelta>& deltas,
                                      const fahr::IdMap& idMap) {
    std::string json = "[";
    bool first = true;
    for (const auto& d : deltas) {
        int64_t gd5Id = fahr::lookup_od_to_gd5(idMap, d.id);
        if (gd5Id < 0) continue;

        if (!first) json += ",";
        first = false;

        json += "{\"id\":";
        json += std::to_string(gd5Id);

        if (d.owner) {
            json += ",\"owner\":";
            json += std::to_string(*d.owner);
        }
        if (d.population) {
            json += ",\"population\":";
            json += std::to_string(*d.population);
        }
        if (d.industry) {
            int64_t scaled = fahr::scale_industry_od_to_gd5(*d.industry);
            json += ",\"development\":";
            json += std::to_string(scaled);
        }
        if (d.fort) {
            int64_t scaled = fahr::scale_fort_od_to_gd5(*d.fort);
            json += ",\"fortification\":";
            json += std::to_string(scaled);
        }
        if (d.income) {
            json += ",\"economy\":";
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%.2f", *d.income);
            json += buf;
        }
        if (d.resourceIncome) {
            json += ",\"resource_income\":";
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%.2f", *d.resourceIncome);
            json += buf;
        }
        if (d.popIncome) {
            json += ",\"pop_income\":";
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%.2f", *d.popIncome);
            json += buf;
        }
        if (d.popModifier) {
            json += ",\"pop_modifier\":";
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%.2f", *d.popModifier);
            json += buf;
        }
        if (d.output) {
            json += ",\"output\":";
            json += std::to_string(*d.output);
        }
        json += "}";
    }
    json += "]";
    return json;
}

static int64_t gd5TypeStringToInt(const std::string& t) {
    if (t == "join")           return 1;
    if (t == "sync_draft")     return 2;
    if (t == "submit")         return 3;
    if (t == "set_ready")      return 4;
    if (t == "chat")           return 5;
    if (t == "select_country") return 6;
    if (t == "unsubmit")       return 7;
    if (t == "kick")           return 8;
    if (t == "state_update")   return 9;
    if (t == "map_bundle")     return 10;
    if (t == "error")          return 11;
    return 0;
}

static std::vector<ProvinceDelta> gd5ProvsToOdDeltas(
        const std::vector<Gd5Province>& provs,
        const fahr::IdMap& idMap) {
    std::vector<ProvinceDelta> deltas;
    for (const auto& p : provs) {
        int64_t odId = fahr::lookup_gd5_to_od(idMap, p.id);
        if (odId < 0) continue;

        ProvinceDelta d;
        d.id = static_cast<uint16_t>(odId);
        d.owner = static_cast<uint16_t>(0); // TODO: ISO -> CID lookup
        d.population = p.population;
        d.industry = static_cast<uint8_t>(fahr::scale_industry_gd5_to_od(p.development));
        d.fort = static_cast<uint8_t>(fahr::scale_fort_gd5_to_od(p.fortification));
        d.income = p.economy;
        deltas.push_back(d);
    }
    return deltas;
}

#if MYGRANT_HAS_DRAGOMAN
// Convert a GD5 map_bundle JSON payload to an OD .odmap file via Dragoman.
// Writes GD5 files to a temp dir, calls dg_convert, writes the .odmap beside
// the OD data directory. Returns the .odmap path on success, empty on failure.
static std::string convertGd5BundleToOdmap(const std::string& bundleJson,
                                            const std::string& odDataDir) {
    namespace fs = std::filesystem;

    // Parse the bundle to extract raw_map_data, snapshot (meta.json), images.
    // The bundle JSON has: {"map_bundle": {"raw_map_data": ..., "snapshot": ..., "images": {...}}}
    // We need to write map_data.json, meta.json, id_map.png, terrain.png to a temp dir.

    auto tmpBase = fs::temp_directory_path() / "mygrant_gd5_map";
    fs::create_directories(tmpBase);

    // The bundleJson is the full GD5 frame payload. We need to extract sub-objects.
    // For simplicity, write the whole thing and let Dragoman parse it.
    // But Dragoman expects a directory with map_data.json + meta.json + id_map.png + terrain.png.

    // Extract "raw_map_data" -> map_data.json
    // Extract "snapshot" -> meta.json
    // Extract "images" -> decode base64 PNGs
    // This is easier done by writing the payload.map_bundle keys to files.

    // Find the sub-objects in the JSON. Quick extraction using string search.
    auto findObj = [&](const std::string& key) -> std::string {
        std::string needle = "\"" + key + "\":";
        auto pos = bundleJson.find(needle);
        if (pos == std::string::npos) return {};
        pos += needle.size();
        while (pos < bundleJson.size() && bundleJson[pos] == ' ') pos++;
        if (pos >= bundleJson.size()) return {};

        if (bundleJson[pos] == '{') {
            int depth = 0;
            auto start = pos;
            for (; pos < bundleJson.size(); pos++) {
                if (bundleJson[pos] == '{') depth++;
                else if (bundleJson[pos] == '}') { depth--; if (depth == 0) { pos++; break; } }
            }
            return bundleJson.substr(start, pos - start);
        }
        return {};
    };

    std::string mapDataJson = findObj("raw_map_data");
    std::string metaJson = findObj("snapshot");

    if (mapDataJson.empty() || metaJson.empty()) {
        std::fprintf(stderr, "[DRAGOMAN] map_bundle missing raw_map_data or snapshot\n");
        return {};
    }

    // Write to temp files.
    {
        std::ofstream f((tmpBase / "map_data.json").string());
        f << mapDataJson;
    }
    {
        std::ofstream f((tmpBase / "meta.json").string());
        f << metaJson;
    }

    // Extract and decode base64 images.
    auto decodeB64 = [](const std::string& b64) -> std::vector<uint8_t> {
        static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::vector<uint8_t> out;
        int val = 0, bits = 0;
        for (char c : b64) {
            if (c == '=' || c == '\n' || c == '\r' || c == ' ') continue;
            const char* p = std::strchr(T, c);
            if (!p) continue;
            val = (val << 6) | int(p - T);
            bits += 6;
            if (bits >= 8) { bits -= 8; out.push_back(uint8_t((val >> bits) & 0xFF)); }
        }
        return out;
    };

    auto findStr = [&](const std::string& json, const std::string& key) -> std::string {
        std::string needle = "\"" + key + "\":";
        auto pos = json.find(needle);
        if (pos == std::string::npos) return {};
        pos += needle.size();
        while (pos < json.size() && json[pos] == ' ') pos++;
        if (pos >= json.size() || json[pos] != '"') return {};
        pos++; // skip opening quote
        auto end = json.find('"', pos);
        if (end == std::string::npos) return {};
        return json.substr(pos, end - pos);
    };

    std::string imagesJson = findObj("images");
    std::printf("[DRAGOMAN] imagesJson length: %zu\n", imagesJson.size());
    if (!imagesJson.empty()) {
        for (const char* name : {"id_map.png", "terrain.png"}) {
            std::string b64 = findStr(imagesJson, name);
            std::printf("[DRAGOMAN] %s b64 length: %zu\n", name, b64.size());
            if (!b64.empty()) {
                auto bytes = decodeB64(b64);
                std::ofstream f((tmpBase / name).string(), std::ios::binary);
                f.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
                std::printf("[DRAGOMAN] Wrote %s (%zu bytes)\n", name, bytes.size());
            }
        }
    } else {
        std::printf("[DRAGOMAN] No images object found in bundle\n");
    }

    // Call Dragoman to convert.
    std::string odmapPath = odDataDir + "/STDmaps/mygrant_bridge.odmap";
    dg_options opts;
    dg_options_defaults(&opts);
    dg_report* report = nullptr;

    int rc = dg_convert(tmpBase.c_str(), odmapPath.c_str(),
                        DG_FORMAT_ODMAP, &opts, &report);

    if (report) {
        int n = dg_report_count(report);
        for (int i = 0; i < n && i < 5; i++) {
            std::printf("[DRAGOMAN] %s: %s\n",
                        dg_report_code(report, i),
                        dg_report_message(report, i));
        }
        dg_report_free(report);
    }

    if (rc != 0) {
        std::fprintf(stderr, "[DRAGOMAN] Conversion failed: %s\n", dg_last_error());
        return {};
    }

    std::printf("[DRAGOMAN] Converted GD5 map -> %s\n", odmapPath.c_str());

    // Clean up temp dir.
    fs::remove_all(tmpBase);

    return odmapPath;
}
#endif // MYGRANT_HAS_DRAGOMAN

Bridge::Bridge(BridgeConfig config) : m_config(std::move(config)) {}
Bridge::~Bridge() = default;

// ODMCL mode: OD client connects to us (WS server), we connect upstream to GD5 (TLS TCP).
// Offline check of the OD -> GD5 order translation: MYGRANT_TRANSLATE_OD names a
// file of OD orders JSON, MYGRANT_MIRROR optionally a GD5 state frame to read units from.
static bool translateOnly() {
    const char* f = std::getenv("MYGRANT_TRANSLATE_OD");
    if (!f) return false;
    std::ifstream in(f);
    std::string od((std::istreambuf_iterator<char>(in)), {});
    loadOdSideTables();
    if (const char* m = std::getenv("MYGRANT_MIRROR")) {
        std::ifstream mi(m);
        mirrorGd5State(std::string((std::istreambuf_iterator<char>(mi)), {}));
    }
    fahr::IdMap idMap;
    fahr::id_map_clear(idMap);
    for (int64_t i = 0; i < 4000; i++) fahr::id_map_insert(idMap, i, i);
    std::string notes;
    std::printf("%s\nNOTES: %s\n", odOrdersToGd5Json(od, idMap, &notes).c_str(), notes.c_str());
    return true;
}

// What a GD5 host accepts: every frame carries the host's game version and a
// request id, or it is answered with an error. The version is learned from
// the host's own reply when ours is stale (see the join below).
static std::string odmclEsc(const std::string& in) {
    std::string o;
    for (char c : in) {
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if (c == '\n') o += "\\n";
        else if ((unsigned char)c >= 0x20) o += c;
    }
    return o;
}
static std::string g_odmclGd5Version = "v50";
static std::string odmclFrame(const std::string& type, const std::string& session,
                              const std::string& payload, const std::string& reqId) {
    return "{\"version\":1,\"game_version\":\"" + g_odmclGd5Version + "\",\"type\":\"" + type +
           "\",\"session_id\":\"" + session + "\",\"request_id\":\"" + reqId +
           "\",\"payload\":" + payload + "}";
}
static std::string g_odmclPhase = "LOBBY";   // the GD5 host's own word for where the game is
static std::mutex g_odmclSendMtx;
static void odmclSend(Gd5TlsClient& c, const std::string& f) {
    std::lock_guard<std::mutex> g(g_odmclSendMtx);
    c.sendFrame(f);
}
static std::mutex g_odmclAnsMtx;
static std::condition_variable g_odmclAnsCv;
static std::map<std::string, std::pair<std::string, std::string>> g_odmclAnswers;   // request id -> (type, message)
// Wait for the host's answer to one request; the receive thread files them.
static bool odmclAwait(const std::string& rid, std::string& type, std::string& msg, int ms = 20000) {
    std::unique_lock<std::mutex> lk(g_odmclAnsMtx);
    if (!g_odmclAnsCv.wait_for(lk, std::chrono::milliseconds(ms), [&] { return g_odmclAnswers.count(rid) > 0; }))
        return false;
    type = g_odmclAnswers[rid].first; msg = g_odmclAnswers[rid].second;
    g_odmclAnswers.erase(rid);
    return true;
}
// An OD Chat frame (type 4) from the bridge itself: u16 peer id 0 + str text.
static std::vector<uint8_t> odChatFrame(const std::string& text) {
    std::vector<uint8_t> pay(2 + 4 + text.size());
    const uint32_t tl = (uint32_t)text.size();
    pay[2] = uint8_t(tl); pay[3] = uint8_t(tl >> 8); pay[4] = uint8_t(tl >> 16); pay[5] = uint8_t(tl >> 24);
    std::memcpy(pay.data() + 6, text.data(), text.size());
    OdFrame f; f.type = 4; f.payload = std::move(pay);
    return encode_od_frame(f);
}
static int g_odmclReq = 0;
static std::string odmclReq() { return "mg-" + std::to_string(++g_odmclReq); }

// ── GD5 host -> OD client: what the host's game_state says, as an OD turn delta ──
//
// A GD5 host sends its whole state each time (provinces keyed by colour, units
// per province). OD wants only what changed, so each part is compared with what
// this client was last told. Land units become OD armies by country; units named
// od-ship-N are OD's own ships and move by lat/lon; industry and forts are
// counted from the buildings.
struct Gd5Told {
    std::unordered_map<int, int> owner, industry, fort;
    std::unordered_map<int, std::string> armySig;
    std::unordered_map<int, std::string> shipSig;
};
static double jsonNum(const std::string& obj, const std::string& key, double dflt = 0) {
    auto p = obj.find("\"" + key + "\"");
    if (p == std::string::npos) return dflt;
    p = obj.find(':', p);
    return p == std::string::npos ? dflt : std::strtod(obj.c_str() + p + 1, nullptr);
}
static std::vector<uint8_t> buildOdDeltaFromGd5(const std::string& state, uint32_t odTurn, Gd5Told& told,
                                                size_t* nProv, size_t* nShip, size_t* nArmy) {
    loadOdSideTables();
    std::unordered_map<std::string, int> nameCid;
    for (auto& [cid, name] : g_cidToGd5Name) nameCid[name] = cid;
    struct P { int id; int owner; int ind, fort; std::vector<std::pair<int, uint32_t>> armies; };
    std::vector<P> provs;
    struct S { int idx; float lat, lon; uint8_t hp; int cid; };
    std::vector<S> ships;

    const std::string pj = jsonObj(state, "provinces");
    size_t pos = 1;
    while (pos < pj.size()) {
        auto k1 = pj.find('"', pos); if (k1 == std::string::npos) break;
        auto k2 = pj.find('"', k1 + 1); if (k2 == std::string::npos) break;
        auto ob = pj.find('{', k2); if (ob == std::string::npos) break;
        int depth = 1; size_t e = ob + 1;
        bool inStr = false;
        while (e < pj.size() && depth > 0) {
            char c = pj[e];
            if (c == '"' && pj[e - 1] != '\\') inStr = !inStr;
            else if (!inStr) { if (c == '{') depth++; else if (c == '}') depth--; }
            e++;
        }
        const std::string body = pj.substr(ob, e - ob);
        pos = e;
        auto kit = g_keyToId.find(pj.substr(k1 + 1, k2 - k1 - 1));
        if (kit == g_keyToId.end()) continue;
        P p{kit->second, 0, 0, 0, {}};
        auto oc = nameCid.find(jsonStr(body, "owner"));
        p.owner = oc == nameCid.end() ? 0 : oc->second;
        { const BuildLevels lv = buildLevelsOf(body); p.ind = lv.industry; p.fort = lv.fort; }
        std::map<int, uint32_t> byCountry;
        for (auto& u : splitJsonObjects(jsonArray(body, "units"))) {
            auto uc = nameCid.find(jsonStr(u, "owner"));
            if (uc == nameCid.end()) continue;
            const std::string id = jsonStr(u, "unit_id");
            if (id.rfind("od-ship-", 0) == 0) {
                const int idx = std::atoi(id.c_str() + 8);
                auto cen = g_geoCenter.find(p.id);
                if (cen == g_geoCenter.end()) continue;
                const double mx = jsonNum(u, "max_health", 100), hp = jsonNum(u, "health", mx);
                ships.push_back({idx, (float)cen->second.second, (float)cen->second.first,
                                 (uint8_t)std::max(1.0, std::min(100.0, 100.0 * hp / std::max(1.0, mx))), uc->second});
                continue;
            }
            if (jsonStr(u, "naval_unit") == "true" || u.find("\"naval_unit\": true") != std::string::npos ||
                u.find("\"naval_unit\":true") != std::string::npos) continue;   // GD5's own ships: OD has no hull for them
            const std::string type = jsonStr(u, "type");
            // Aircraft stand outside OD's armies.
            if (gd5UnitIsAir(type)) continue;
            // A unit the other direction made (od-army-...) carries its men as
            // health / 1000; any other GD5 ground unit is a thousand men at full
            // strength, which is what a recruit order of one unit raises.
            const double hp = jsonNum(u, "health", 1), mx = std::max(1.0, jsonNum(u, "max_health", hp));
            byCountry[uc->second] += id.rfind("od-army-", 0) == 0
                ? (uint32_t)std::max(1.0, hp) * 1000u : (uint32_t)std::max(1.0, 1000.0 * hp / mx);
        }
        for (auto& [cid, n] : byCountry) p.armies.push_back({cid, n});
        provs.push_back(std::move(p));
    }

    // What differs from what this client was last told.
    std::vector<uint8_t> prov, ship, army;
    uint16_t cProv = 0, cShip = 0, cArmy = 0;
    auto u16 = [](std::vector<uint8_t>& v, uint16_t x) { v.push_back(uint8_t(x)); v.push_back(uint8_t(x >> 8)); };
    auto u32 = [](std::vector<uint8_t>& v, uint32_t x) { for (int i = 0; i < 4; i++) v.push_back(uint8_t(x >> (i * 8))); };
    auto f32 = [&](std::vector<uint8_t>& v, float f) { uint32_t b; std::memcpy(&b, &f, 4); u32(v, b); };
    for (auto& p : provs) {
        uint16_t mask = 0;
        auto o = told.owner.find(p.id);
        if (p.owner > 0 && (o == told.owner.end() || o->second != p.owner)) mask |= 1;
        auto in = told.industry.find(p.id);
        if (in == told.industry.end() ? p.ind > 0 : in->second != p.ind) mask |= 4;
        auto fo = told.fort.find(p.id);
        if (fo == told.fort.end() ? p.fort > 0 : fo->second != p.fort) mask |= 8;
        if (mask) {
            u16(prov, (uint16_t)p.id); u16(prov, mask);
            if (mask & 1) { u16(prov, (uint16_t)p.owner); told.owner[p.id] = p.owner; }
            if (mask & 4) { prov.push_back((uint8_t)std::min(p.ind, 255)); told.industry[p.id] = p.ind; }
            if (mask & 8) { prov.push_back((uint8_t)std::min(p.fort, 255)); told.fort[p.id] = p.fort; }
            cProv++;
        }
        std::string sig;
        for (auto& [cid, n] : p.armies) sig += std::to_string(cid) + ":" + std::to_string(n) + ";";
        auto as = told.armySig.find(p.id);
        if (as == told.armySig.end() ? !sig.empty() : as->second != sig) {
            told.armySig[p.id] = sig;
            u16(army, (uint16_t)p.id);
            army.push_back((uint8_t)std::min<size_t>(p.armies.size(), 255));
            for (auto& [cid, n] : p.armies) { u16(army, (uint16_t)cid); u32(army, n); }
            cArmy++;
        }
    }
    for (auto& sh : ships) {
        char buf[96];
        std::snprintf(buf, sizeof buf, "%.3f,%.3f,%u,%d", sh.lat, sh.lon, sh.hp, sh.cid);
        auto ss = told.shipSig.find(sh.idx);
        if (ss != told.shipSig.end() && ss->second == buf) continue;
        told.shipSig[sh.idx] = buf;
        u16(ship, (uint16_t)sh.idx);
        ship.push_back((1 << 0) | (1 << 1) | (1 << 2) | (1 << 4));
        f32(ship, sh.lat); f32(ship, sh.lon); ship.push_back(sh.hp); u16(ship, (uint16_t)sh.cid);
        cShip++;
    }
    std::vector<uint8_t> delta;
    u16(delta, (uint16_t)odTurn); u16(delta, cProv); u16(delta, cShip); u16(delta, cArmy);
    delta.insert(delta.end(), prov.begin(), prov.end());
    delta.insert(delta.end(), ship.begin(), ship.end());
    delta.insert(delta.end(), army.begin(), army.end());
    if (nProv) *nProv = cProv;
    if (nShip) *nShip = cShip;
    if (nArmy) *nArmy = cArmy;
    std::vector<uint8_t> world;
    u32(world, odTurn); u32(world, (uint32_t)delta.size());
    world.insert(world.end(), delta.begin(), delta.end());
    std::vector<uint8_t> frame;
    u16(frame, 67); u32(frame, (uint32_t)world.size());
    frame.insert(frame.end(), world.begin(), world.end());
    return frame;
}
static std::vector<uint8_t> buildOdTurnBegin(uint32_t odTurn) {
    std::vector<uint8_t> f{69, 0, 8, 0, 0, 0};
    for (int i = 0; i < 4; i++) f.push_back(uint8_t(odTurn >> (i * 8)));
    for (int i = 0; i < 4; i++) f.push_back(0);   // no deadline
    return f;
}

static int runOdmcl(const BridgeConfig& cfg) {
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    std::printf("[ODMCL] Starting bridge: OD client -> GD5 server\n");

    // 1. Parse the GD5 invite to get host, port, session, fingerprint.
    //    Format: gd5rt: + base64url(JSON{v,host,port,session,fingerprint})
    std::string invite = cfg.gd5_invite;
    std::string gd5Host;
    uint16_t gd5Port = 38475;
    std::string gd5Session;
    std::string gd5Fingerprint;

    if (invite.size() > 6) {
        std::printf("[ODMCL] Invite: %s\n", invite.c_str());
        // Strip "gd5rt:" prefix, decode base64 -> JSON, extract fields.
        std::string b64 = invite.substr(6);
        // Pad base64 if needed.
        while (b64.size() % 4 != 0) b64 += '=';
        // base64url -> base64
        for (auto& c : b64) {
            if (c == '-') c = '+';
            else if (c == '_') c = '/';
        }
        // Decode base64.
        static const char* T = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string decoded;
        int val = 0, bits = 0;
        for (char c : b64) {
            if (c == '=') break;
            const char* p = std::strchr(T, c);
            if (!p) continue;
            val = (val << 6) | static_cast<int>(p - T);
            bits += 6;
            if (bits >= 8) {
                bits -= 8;
                decoded += static_cast<char>((val >> bits) & 0xFF);
            }
        }
        // Hand-parse JSON for host, port, session, fingerprint.
        auto jval = [&](const std::string& key) -> std::string {
            std::string needle = "\"" + key + "\"";
            auto pos = decoded.find(needle);
            if (pos == std::string::npos) return {};
            pos = decoded.find(':', pos + needle.size());
            if (pos == std::string::npos) return {};
            pos++;
            while (pos < decoded.size() && (decoded[pos] == ' ' || decoded[pos] == '"'))
                pos++;
            // Check if it's a number (no opening quote before the digits).
            auto vstart = pos;
            if (pos > 0 && decoded[pos - 1] != '"') {
                // Numeric value.
                auto vend = decoded.find_first_of(",} \n", vstart);
                return decoded.substr(vstart, vend - vstart);
            }
            auto vend = decoded.find('"', vstart);
            if (vend == std::string::npos) return {};
            return decoded.substr(vstart, vend - vstart);
        };
        std::string h = jval("host");
        std::string p = jval("port");
        std::string s = jval("session");
        std::string f = jval("fingerprint");
        if (!h.empty()) gd5Host = h;
        if (!p.empty()) gd5Port = static_cast<uint16_t>(std::atoi(p.c_str()));
        if (!s.empty()) gd5Session = s;
        if (!f.empty()) gd5Fingerprint = f;
    }

    // Fall back to CLI --upstream or defaults.
    if (gd5Host.empty()) {
        gd5Host = cfg.upstream_host.empty() ? "127.0.0.1" : cfg.upstream_host;
        gd5Port = cfg.upstream_port ? cfg.upstream_port : 38475;
    }

    // 2. Start WS server for the OD client.
    WsServer wsServer;
    uint16_t listenPort = cfg.listen_port ? cfg.listen_port : 27015;
    if (!wsServer.listen(cfg.listen_host, listenPort)) {
        std::fprintf(stderr, "[ODMCL] Failed to listen on %s:%u\n",
                     cfg.listen_host.c_str(), listenPort);
        return 1;
    }
    std::printf("[ODMCL] Listening for OD client on ws://%s:%u\n",
                cfg.listen_host.c_str(), wsServer.port());

    // 3. Connect upstream to GD5 server.
    Gd5TlsClient gd5;
    std::printf("[ODMCL] Connecting to GD5 server at %s:%u\n",
                gd5Host.c_str(), gd5Port);
    if (!gd5.connect(gd5Host, gd5Port, gd5Fingerprint)) {
        std::fprintf(stderr, "[ODMCL] Failed to connect to GD5: %s\n",
                     gd5.error().c_str());
        return 1;
    }
    std::printf("[ODMCL] Connected to GD5 server\n");

    // 4. Wait for OD client to connect.
    std::printf("[ODMCL] Waiting for OD client...\n");
    if (!wsServer.accept()) {
        std::fprintf(stderr, "[ODMCL] Failed to accept OD client\n");
        return 1;
    }
    std::printf("[ODMCL] OD client connected\n");

    // 4b. OD server handshake: send challenge, accept ticket, send Welcome.
    //     The bridge acts as a minimal OD server. The challenge nonce is
    //     arbitrary; we accept any ticket without verifying it.
    wsServer.sendText("{\"nonce\":\"odmcl-bridge\",\"session\":\"ODMCL\","
                      "\"issuer\":\"mygrant\"}");
    std::printf("[ODMCL] Sent challenge to OD client\n");

    // Wait for the OD client's Hello (a text frame with the ticket).
    // NetSession sends this after answering the challenge with the account
    // service. We accept it unconditionally.
    {
        std::string helloText;
        std::vector<uint8_t> helloBin;
        int tries = 0;
        bool gotHello = false;
        while (tries < 100) {
            // poll() reads from the socket: binary frames are returned,
            // text frames are queued internally for pollText().
            if (wsServer.poll(helloBin)) {
                std::printf("[ODMCL] Received binary Hello (%zu bytes)\n", helloBin.size());
                gotHello = true;
                break;
            }
            if (wsServer.pollText(helloText)) {
                std::printf("[ODMCL] Received Hello ticket (%zu bytes): %s\n",
                            helloText.size(), helloText.c_str());
                gotHello = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            tries++;
        }
        if (!gotHello) {
            std::fprintf(stderr, "[ODMCL] OD client did not send Hello\n");
            return 1;
        }
    }

    // 4c. Join GD5 FIRST to learn our country assignment.
    uint16_t playerCid = 0;
    std::string playerName = "[OD] " + cfg.player_name;
    uint32_t gd5Turn = 0;
    std::string gd5StateJson, gd5Player;
    {
        auto joinFrame = [&]() {
            return odmclFrame("join", gd5Session,
                              "{\"name\":\"" + playerName + "\",\"password\":\"\"}", odmclReq());
        };
        odmclSend(gd5, joinFrame());
        std::printf("[ODMCL] Sent GD5 join\n");

        // The host answers a join with its lobby state first and the `ok` (which
        // carries the map) after; read until the answer to THIS request.
        auto answerTo = [&](const std::string& reqId) {
            for (int i = 0; i < 50; i++) {
                std::string f = gd5.recvFrame();
                if (f.empty()) return f;
                const std::string t = jsonStr(f, "type");
                if ((t == "ok" || t == "error") && jsonStr(f, "request_id") == reqId) return f;
                if (t == "state") gd5StateJson = f;
            }
            return std::string();
        };
        std::string resp = answerTo("mg-1");
        // A host on another game version says which in its refusal; speak that.
        if (jsonStr(resp, "type") == "error") {
            const std::string theirs = jsonStr(resp, "game_version");
            if (!theirs.empty() && theirs != g_odmclGd5Version) {
                std::printf("[ODMCL] GD5 host runs %s, not %s: retrying join\n",
                            theirs.c_str(), g_odmclGd5Version.c_str());
                g_odmclGd5Version = theirs;
                const std::string rid = odmclReq();
                odmclSend(gd5, odmclFrame("join", gd5Session,
                              "{\"name\":\"" + playerName + "\",\"password\":\"\"}", rid));
                resp = answerTo(rid);
            }
        }
        if (!resp.empty()) {
            std::printf("[ODMCL] GD5 join response: %.160s\n", resp.c_str());
            if (jsonStr(resp, "type") == "error")
                std::printf("[ODMCL] GD5 refused the join: %s\n", jsonStr(resp, "message").c_str());
            const std::string dispName = jsonStr(resp, "display_name");
            if (!dispName.empty()) playerName = dispName;
            gd5Player = jsonStr(resp, "player_id");
            gd5Turn = (uint32_t)jsonInt(resp, "turn");
            if (const std::string st = jsonObj(resp, "state"); !st.empty()) gd5StateJson = st;
        }

        // Taking a country: the OD client would do this in its lobby; a join
        // that names one (MYGRANT_COUNTRY, an ISO code) claims it for the seat.
        loadOdSideTables();
        const char* want = std::getenv("MYGRANT_COUNTRY");
        if (want && !gd5Player.empty()) {
            auto nm = g_isoToName.find(want);
            if (nm == g_isoToName.end()) {
                std::printf("[ODMCL] MYGRANT_COUNTRY '%s' is not a known country\n", want);
            } else {
                const std::string rid = odmclReq();
                odmclSend(gd5, odmclFrame("select_country", gd5Session,
                              "{\"country_id\":\"" + odmclEsc(nm->second) + "\"}", rid));
                std::string ans = answerTo(rid);
                std::printf("[ODMCL] select_country '%s' -> %s\n", nm->second.c_str(),
                            jsonStr(ans, "type").c_str());
                // Whichever country the host now lists against this player.
                std::string st = gd5StateJson;
                std::string arr = jsonArray(st, "players");
                for (auto& pj : splitJsonObjects(arr))
                    if (jsonStr(pj, "player_id") == gd5Player) {
                        const std::string cn = jsonStr(pj, "country_id");
                        for (auto& [cid, name] : g_cidToGd5Name)
                            if (name == cn) playerCid = (uint16_t)cid;
                    }
                if (playerCid == 0)   // the state that confirms it may still be on its way
                    for (auto& [cid, name] : g_cidToGd5Name)
                        if (name == nm->second) playerCid = (uint16_t)cid;
            }
        }
        std::printf("[ODMCL] Player %s country: OD_CID=%u\n", gd5Player.c_str(), playerCid);
        { auto nm = g_cidToGd5Name.find(playerCid); if (nm != g_cidToGd5Name.end()) g_seatNation = nm->second; }
    }

    // 4d. Send Welcome with the player in the roster.
    auto welcome = buildOdWelcomeFrame(playerCid, playerName);
    wsServer.send(welcome);
    std::printf("[ODMCL] Sent Welcome (country=%u) to OD client\n", playerCid);
    // GD5's world is converted from OD's standard map, with the same province
    // ids, so the OD client starts from that map and GD5's state arrives as
    // deltas on top. (The converted bundle is not needed to read it.)
    {
        const char* mapId = std::getenv("MYGRANT_OD_MAP");
        wsServer.send(buildOdSnapshotFrame(mapId ? mapId : "map", 0, odStartStateJson()));
        std::printf("[ODMCL] Sent Snapshot (map %s) to OD client\n", mapId ? mapId : "map");
    }
    // A seat that named its country is ready to start; the host starts when all are.
    if (playerCid != 0 && std::getenv("MYGRANT_COUNTRY")) {
        odmclSend(gd5, odmclFrame("ready", gd5Session, "{\"ready\":true}", odmclReq()));
        std::printf("[ODMCL] Ready sent for the seat\n");
    }

    // 4e. Snapshot is deferred until the GD5 map_bundle arrives and
    //     Dragoman converts it to mygrant_bridge.odmap. Without the file
    //     on disk mpResolveMap fails and the client shows "you don't have
    //     this map". The map_bundle handler below sends the Snapshot.

    // 5. Province ID map (loaded from config or built at handshake).
    fahr::IdMap idMap;
    fahr::id_map_clear(idMap);
    // TODO: load id_map from cfg.id_map_path JSON file.
    // For now, identity mapping for first 2000 provinces.
    for (int64_t i = 0; i < 2000; i++)
        fahr::id_map_insert(idMap, i, i);

    struct { uint32_t turn = 0; Gd5Told t; } told;
    uint32_t submittedTurn = 0;

    // 6. Main bridge loop: shuttle messages between OD and GD5.
    std::atomic<bool> running{true};

    // GD5 receive thread: reads GD5 frames, translates, forwards to OD.
    MessageQueue gd5ToOd;
    auto odmclTell = [&](const std::string& text) { gd5ToOd.push(RawMessage{odChatFrame(text)}); };
    std::thread gd5Thread([&]() {
        while (running.load()) {
            std::string json = gd5.recvFrame();
            if (json.empty()) {
                std::printf("[ODMCL] GD5 connection closed\n");
                running.store(false);
                break;
            }
            std::printf("[ODMCL] GD5 -> OD: %zu bytes\n", json.size());
            if (const char* dump = std::getenv("MYGRANT_DUMP_GD5")) {
                std::ofstream df(dump, std::ios::app);
                df << json << "\n";
            }
            {
                // The host's own phase and turn, wherever they appear.
                const std::string ph = jsonStr(json, "phase");
                if (!ph.empty()) g_odmclPhase = ph;
            }

            // Build a fake wire frame to decode the GD5 JSON.
            uint32_t jlen = static_cast<uint32_t>(json.size());
            std::vector<uint8_t> wireBuf(4 + json.size());
            wireBuf[0] = uint8_t(jlen >> 24);
            wireBuf[1] = uint8_t(jlen >> 16);
            wireBuf[2] = uint8_t(jlen >> 8);
            wireBuf[3] = uint8_t(jlen);
            std::memcpy(wireBuf.data() + 4, json.data(), json.size());

            auto gd5Msg = decode_gd5_frame(wireBuf.data(), wireBuf.size());
            if (gd5Msg) {
                std::printf("[ODMCL]   GD5 type='%s'\n", gd5Msg->type.c_str());

                if (gd5Msg->type == "ok" || gd5Msg->type == "error") {
                    std::lock_guard<std::mutex> lk(g_odmclAnsMtx);
                    g_odmclAnswers[jsonStr(json, "request_id")] = {gd5Msg->type, jsonStr(json, "message")};
                    g_odmclAnsCv.notify_all();
                }
                if (gd5Msg->type == "ping") {
                    odmclSend(gd5, odmclFrame("pong", gd5Session,
                              "{\"nonce\":\"" + odmclEsc(jsonStr(json, "nonce")) + "\"}", odmclReq()));
                }
                if (gd5Msg->type == "state_update" || gd5Msg->type == "state") {
                    loadOdSideTables();
                    mirrorGd5State(json);
                    mirrorSeatResearch(json);
                    // GD5 research that has moved on is handed to the OD client as the
                    // nodes it stands for (additive: the client never loses one).
                    static std::string sentSig;
                    const auto nodes = seatOdNodes();
                    std::string sig;
                    for (auto& n : nodes) sig += n + ",";
                    if (!nodes.empty() && sig != sentSig && playerCid != 0) {
                        sentSig = sig;
                        gd5ToOd.push(RawMessage{buildOdSnapshotFrame("map", gd5Turn ? gd5Turn - 1 : 0,
                                                                     odStartStateJson(playerCid, nodes))});
                        std::printf("[ODMCL]   -> OD research mirror: %zu nodes\n", nodes.size());
                    }
                }
                if (gd5Msg->type == "state" && g_odmclPhase == "TURN" && json.find("\"game_state\"") != std::string::npos) {
                    // The host's turn counter moving is what an OD turn is: send
                    // what changed, then open the turn.
                    const uint32_t turn = (uint32_t)jsonInt(json, "turn");
                    if (turn > 0 && turn != told.turn) {
                        told.turn = turn;
                        gd5Turn = turn;
                        size_t np = 0, ns = 0, na = 0;
                        auto df = buildOdDeltaFromGd5(json, turn - 1, told.t, &np, &ns, &na);
                        gd5ToOd.push(RawMessage{std::move(df)});
                        gd5ToOd.push(RawMessage{buildOdTurnBegin(turn - 1)});
                        std::printf("[ODMCL]   GD5 turn %u -> OD Delta (%zu provinces, %zu ships, %zu armies) + TurnBegin %u\n",
                                    turn, np, ns, na, turn - 1);
                    }
                }
                if (gd5Msg->type == "state_update") {
                    // GD5 state_update → OD Delta (67) + TurnBegin (69).
                    auto provs = parseGd5StateUpdate(json);
                    if (!provs.empty()) {
                        gd5Turn++;
                        // GD5 turns start at 1, OD at 0: subtract 1 for OD.
                        uint32_t odTurn = (gd5Turn > 0) ? gd5Turn - 1 : 0;
                        auto deltaFrame = buildOdDeltaFrame(odTurn, provs);
                        gd5ToOd.push(RawMessage{std::move(deltaFrame)});

                        // Then TurnBegin for the next turn.
                        {
                            std::vector<uint8_t> tbPayload(8, 0);
                            uint32_t nextTurn = odTurn;
                            std::memcpy(tbPayload.data(), &nextTurn, 4);
                            // deadlineMs = 0 (no deadline)

                            std::vector<uint8_t> tbWorld;
                            // NetWorld wrapper: not needed for TurnBegin, just frame it.
                            std::vector<uint8_t> tbFrame;
                            uint16_t tbType = 69;
                            uint32_t tbLen = (uint32_t)tbPayload.size();
                            tbFrame.push_back(uint8_t(tbType));
                            tbFrame.push_back(uint8_t(tbType >> 8));
                            tbFrame.push_back(uint8_t(tbLen));
                            tbFrame.push_back(uint8_t(tbLen >> 8));
                            tbFrame.push_back(uint8_t(tbLen >> 16));
                            tbFrame.push_back(uint8_t(tbLen >> 24));
                            tbFrame.insert(tbFrame.end(),
                                           tbPayload.begin(), tbPayload.end());
                            gd5ToOd.push(RawMessage{std::move(tbFrame)});
                        }
                        std::printf("[ODMCL]   -> OD Delta+TurnBegin turn=%u (%zu provs)\n",
                                    gd5Turn, provs.size());
                    }
                } else if (gd5Msg->type == "ok") {
                    // Acknowledge from submit — GD5 may follow with state_update.
                    std::printf("[ODMCL]   GD5 ok (submit ack)\n");
                } else if (gd5Msg->type == "state") {
                    // Parse players from GD5 state and send OD Roster.
                    std::string playersArr = jsonArray(json, "players");
                    if (!playersArr.empty()) {
                        auto playerObjs = splitJsonObjects(playersArr);
                        std::vector<RosterEntry> roster;
                        uint16_t nextPeer = 2;   // peer 1 is the OD client itself (see the Welcome)
                        loadOdSideTables();
                        for (auto& pj : playerObjs) {
                            std::string pname = jsonStr(pj, "name");
                            if (pname.empty()) pname = jsonStr(pj, "display_name");
                            std::string pid = jsonStr(pj, "player_id");
                            // Tag: our OD player keeps [OD], GD5 players get [GD5]
                            bool isOurs = (pname.find("[OD]") == 0);
                            if (!isOurs && pname.find("[GD5]") != 0)
                                pname = "[GD5] " + pname;
                            // GD5 names a seat's country by the nation's name, OD by id.
                            int cid = 0;
                            const std::string cname = jsonStr(pj, "country_id");
                            for (auto& [id, nm] : g_cidToGd5Name) if (nm == cname) cid = id;
                            roster.push_back({isOurs ? uint16_t(1) : nextPeer++, pname,
                                              uint16_t(cid > 0 ? cid : 0),
                                              true, cid == 0});
                        }
                        if (!roster.empty()) {
                            auto rosterFrame = buildOdRosterFrame(roster);
                            gd5ToOd.push(RawMessage{std::move(rosterFrame)});
                            std::printf("[ODMCL]   -> OD Roster (%zu players)\n",
                                        roster.size());
                        }
                    } else {
                        std::printf("[ODMCL]   GD5 state (no players found)\n");
                    }
                } else if (gd5Msg->type == "map_bundle") {
#if MYGRANT_HAS_DRAGOMAN
                    std::printf("[ODMCL]   GD5 map_bundle received (%zu bytes)\n",
                                json.size());
                    std::string odData = "data"; // relative to CWD
                    std::string odmapPath = convertGd5BundleToOdmap(json, odData);
                    if (!odmapPath.empty()) {
                        // Re-send Snapshot with the converted map name so OD
                        // client loads it on the next screen transition.
                        auto snap = buildOdSnapshotFrame("mygrant_bridge",
                                                          gd5Turn, "{}");
                        gd5ToOd.push(RawMessage{std::move(snap)});
                        std::printf("[ODMCL]   -> OD Snapshot (mygrant_bridge)\n");
                    }
#else
                    std::printf("[ODMCL]   map_bundle received but Dragoman not linked\n");
#endif
                } else {
                    std::printf("[ODMCL]   GD5 '%s' (unhandled)\n",
                                gd5Msg->type.c_str());
                }
            }
        }
    });

    // Main thread: read from OD client, translate, forward to GD5.
    while (running.load() && wsServer.isOpen()) {
        std::vector<uint8_t> odData;
        if (wsServer.poll(odData)) {
            std::printf("[ODMCL] OD -> GD5: %zu bytes\n", odData.size());

            // Decode OD frame.
            auto frame = decode_od_frame(odData.data(), odData.size());
            if (frame) {
                std::printf("[ODMCL]   OD msg type=%u len=%u\n",
                            frame->type, frame->length);
                if (frame->type == 1) {
                    // Hello already handled at handshake (GD5 join sent).
                    std::printf("[ODMCL]   Hello (already joined GD5)\n");
                } else if (frame->type == 6 && frame->payload.size() >= 2) {
                    // OD ClaimCountry -> GD5 select_country, by the name GD5 keys nations on.
                    loadOdSideTables();
                    const int cid = frame->payload[0] | (frame->payload[1] << 8);
                    auto nm = g_cidToGd5Name.find(cid);
                    if (nm == g_cidToGd5Name.end()) {
                        std::printf("[ODMCL]   ClaimCountry %d: no GD5 country for it\n", cid);
                    } else {
                        odmclSend(gd5, odmclFrame("select_country", gd5Session,
                                      "{\"country_id\":\"" + odmclEsc(nm->second) + "\"}", odmclReq()));
                        std::printf("[ODMCL]   ClaimCountry %d -> select_country '%s'\n", cid, nm->second.c_str());
                    }
                } else if (frame->type == 3) {
                    // OD Ready. In the lobby that is GD5's ready; in a turn it is
                    // GD5's submit, which an Orders frame has already sent -- so
                    // only an empty submit is made here, for a turn with no orders.
                    if (g_odmclPhase == "LOBBY") {
                        odmclSend(gd5, odmclFrame("ready", gd5Session, "{\"ready\":true}", odmclReq()));
                        std::printf("[ODMCL]   Ready -> GD5 ready (lobby)\n");
                    } else {
                        std::printf("[ODMCL]   Ready in turn %u: orders already submitted\n", gd5Turn);
                    }
                } else if (frame->type == 5) {
                    // OD Ping (type 5) -> GD5 ping.
                    // (GD5 pings the client itself; there is nothing to forward.)
                    // Answer OD with a Pong (type 71).
                    OdFrame pong;
                    pong.type = 71;
                    auto pongWire = encode_od_frame(pong);
                    wsServer.send(pongWire);
                    std::printf("[ODMCL]   Ping -> pong + GD5 ping\n");
                } else if (frame->type == 4) {
                    // OD Chat (type 4) -> GD5 chat.
                    std::string text = "(forwarded from OD)";
                    if (!frame->payload.empty()) {
                        text = std::string(frame->payload.begin(), frame->payload.end());
                    }
                    odmclSend(gd5, odmclFrame("chat", gd5Session,
                                  "{\"text\":\"" + odmclEsc(text) + "\"}", odmclReq()));
                    std::printf("[ODMCL]   Chat -> chat\n");
                } else if (frame->type == 2 && !frame->payload.empty() && submittedTurn == gd5Turn && gd5Turn != 0) {
                    // OD sends its orders again with Ready; the turn is already in.
                    std::printf("[ODMCL]   Orders again for turn %u: already submitted\n", gd5Turn);
                } else if (frame->type == 2 && !frame->payload.empty()) {
                    // OD Orders (type 2) -> GD5 submit: translate JSON orders.
                    // OD payload is JSON from mpSerializeOrders.
                    // A real OD client sends u32 turn + u32 length + the JSON (NetOrdersMsg);
                    // a bare JSON object is accepted too.
                    auto pb = frame->payload.begin();
                    if (frame->payload.size() >= 8 && frame->payload[0] != '{') {
                        uint32_t blen = 0;
                        for (int i = 0; i < 4; i++) blen |= uint32_t(frame->payload[4 + i]) << (8 * i);
                        pb += 8;
                        if (blen < frame->payload.size() - 8) frame->payload.resize(8 + blen);
                    }
                    std::string odOrderJson(pb, frame->payload.end());
                    std::string notes;
                    if (std::getenv("MYGRANT_DUMP_OD")) std::printf("[ODMCL]   OD orders: %s\n", odOrderJson.c_str());
                    std::string gd5Orders = odOrdersToGd5Json(odOrderJson, idMap, &notes);
                    // GD5 takes the commands in a draft and the submit only names the turn.
                    // The OD turn that was just played is one behind GD5's.
                    const uint32_t orderTurn = gd5Turn;
                    submittedTurn = orderTurn;
                    // GD5 takes a draft whole or not at all, so one refused command
                    // would lose the rest. Try it whole; if it is refused, add the
                    // commands one at a time and keep what the host accepts.
                    auto tryDraft = [&](const std::vector<std::string>& cmds, std::string& why) {
                        std::string arr;
                        for (auto& c : cmds) { if (!arr.empty()) arr += ','; arr += c; }
                        const std::string rid = odmclReq();
                        odmclSend(gd5, odmclFrame("sync_draft", gd5Session,
                                  "{\"turn\":" + std::to_string(orderTurn) + ",\"commands\":[" + arr + "]}", rid));
                        std::string type;
                        if (!odmclAwait(rid, type, why)) { why = "no answer from the GD5 host"; return false; }
                        return type == "ok";
                    };
                    std::vector<std::string> cmds, accepted;
                    if (gd5Orders.size() > 2) cmds = splitJsonObjects(gd5Orders.substr(1, gd5Orders.size() - 2));
                    std::string why;
                    if (!tryDraft(cmds, why)) {
                        std::printf("[ODMCL]   GD5 refused the draft (%s): trying the commands one by one\n", why.c_str());
                        for (auto& c : cmds) {
                            auto next = accepted; next.push_back(c);
                            std::string w;
                            if (tryDraft(next, w)) accepted = next;
                            else {
                                std::printf("[ODMCL]   GD5 refused: %s  <- %.100s\n", w.c_str(), c.c_str());
                                // Tell the OD player which order it was, in OD's words.
                                const std::string kind = jsonStr(c, "type"), q = jsonStr(c, "queue");
                                const std::string what = kind == "province_queue" ? (q == "unit_queue" ? "A unit order" : "A building order")
                                    + std::string(" for province ") + std::to_string(jsonInt(c, "province_id"))
                                    : kind == "claim_draft" ? "A claim" : kind == "research_queue" ? "A research order"
                                    : kind == "unit_order" ? "A move order" : "An order";
                                odmclTell(what + " was refused by GD5: " + w);
                            }
                        }
                        tryDraft(accepted, why);
                    }
                    odmclSend(gd5, odmclFrame("submit", gd5Session,
                                  "{\"turn\":" + std::to_string(orderTurn) + "}", odmclReq()));
                    std::printf("[ODMCL]   GD5 commands: %.600s\n", gd5Orders.c_str());
                    if (!notes.empty()) {
                        std::printf("[ODMCL]   not sent to GD5: %s\n", notes.c_str());
                        odmclTell("Not sent to GD5: " + notes);
                    }
                    std::printf("[ODMCL]   Orders -> submit (%zu bytes)\n",
                                odOrderJson.size());
                } else if (frame->type == 67 && frame->payload.size() >= 16) {
                    // OD Delta (type 67) -> self-describing Mygrant envelope.
                    const uint8_t* dp = frame->payload.data();
                    size_t dplen = frame->payload.size();
                    uint32_t blobLen2 = uint32_t(dp[4]) | (uint32_t(dp[5]) << 8) |
                                        (uint32_t(dp[6]) << 16) | (uint32_t(dp[7]) << 24);
                    const uint8_t* blob2 = dp + 8;
                    size_t blobAvail2 = dplen - 8;
                    if (blobLen2 > blobAvail2) blobLen2 = (uint32_t)blobAvail2;
                    auto td = decode_full_turn(blob2, blobLen2);
                    if (td) {
                        // The OD host's own state is not something a GD5 host reads.
                        std::printf("[ODMCL]   Delta not forwarded (%u provs, %u ships, %u armies)\n",
                                    td->header.provinceCount, td->header.shipCount,
                                    td->header.armyCount);
                    }
                } else if (frame->type == 73) {
                    auto ls = decode_lobby_state(frame->payload.data(),
                                                 frame->payload.size());
                    if (ls) std::printf("[ODMCL]   LobbyState (%zu peers) not forwarded\n", ls->peers.size());
                } else {
                    // Forward as opaque Mygrant envelope.
                    std::printf("[ODMCL]   OD type %u has no GD5 form: dropped\n", frame->type);
                }
            }
        }

        // Forward GD5->OD messages (already encoded as OD binary frames).
        RawMessage msg;
        while (gd5ToOd.pop(msg)) {
            wsServer.send(msg.data);
            std::printf("[ODMCL] GD5->OD forwarded %zu bytes\n", msg.data.size());
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    running.store(false);
    if (gd5Thread.joinable()) gd5Thread.join();
    gd5.close();
    wsServer.close();
    std::printf("[ODMCL] Bridge stopped\n");
    return 0;
}

// GDMCL mode: GD5 client connects to us (TLS TCP), we connect upstream to OD (WS).
static int runGdmcl(const BridgeConfig& cfg) {
    std::printf("[GDMCL] Starting bridge: GD5 client -> OD server\n");

    // 1. Connect upstream to OD server, with retries.
    std::string odUrl = cfg.od_server_url;
    if (odUrl.empty()) odUrl = "ws://127.0.0.1:27015";

    auto wsClientPtr = std::make_unique<WsClient>();
    bool handshakeOk = false;
    for (int attempt = 0; attempt < 10 && !handshakeOk; attempt++) {
        if (attempt > 0) {
            wsClientPtr = std::make_unique<WsClient>();
            std::printf("[GDMCL] Retry %d...\n", attempt);
            std::this_thread::sleep_for(std::chrono::seconds(2));
        }
        std::printf("[GDMCL] Connecting to OD server at %s\n", odUrl.c_str());
        if (!wsClientPtr->connect(odUrl)) {
            std::fprintf(stderr, "[GDMCL] Connect failed: %s\n", wsClientPtr->error().c_str());
            continue;
        }
        std::printf("[GDMCL] Connected to OD server\n");

        std::string challengeText;
        for (int w = 0; w < 100; w++) {
            std::vector<uint8_t> bin;
            wsClientPtr->poll(bin);
            if (wsClientPtr->pollText(challengeText)) break;
            if (!wsClientPtr->isOpen()) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        if (challengeText.empty()) {
            std::fprintf(stderr, "[GDMCL] No challenge from OD server\n");
            continue;
        }
        std::printf("[GDMCL] Got OD challenge: %s\n", challengeText.c_str());
        std::string playerName = cfg.player_name.empty() ? "[GD5] Bridge" : cfg.player_name;
        std::string ticket =
            "{\"ticket\":\"bridge-local\","
            "\"name\":\"" + playerName + "\","
            "\"protocol\":" + std::to_string(2) + "}";
        wsClientPtr->sendText(ticket);
        std::printf("[GDMCL] Sent ticket: %s\n", ticket.c_str());
        handshakeOk = true;
    }
    if (!handshakeOk) {
        std::fprintf(stderr, "[GDMCL] Failed to handshake with OD server after retries\n");
        return 1;
    }
    WsClient& wsClient = *wsClientPtr;

    // 2. Start GD5 TLS server for the GD5 client.
    Gd5TlsServer gd5Server;
    uint16_t listenPort = cfg.listen_port ? cfg.listen_port : 38475;
    if (!gd5Server.listen(cfg.listen_host, listenPort)) {
        std::fprintf(stderr, "[GDMCL] Failed to listen on %s:%u\n",
                     cfg.listen_host.c_str(), listenPort);
        return 1;
    }
    std::printf("[GDMCL] Listening for GD5 client on %s:%u\n",
                cfg.listen_host.c_str(), gd5Server.port());
    std::printf("[GDMCL] Certificate fingerprint: %s\n",
                gd5Server.fingerprint().c_str());

    // 3. Province ID map — loaded from /tmp/mygrant_idmap.json if available.
    fahr::IdMap idMap;
    fahr::id_map_clear(idMap);
    {
        FILE* mapFile = std::fopen("/tmp/mygrant_idmap.json", "r");
        if (mapFile) {
            std::fseek(mapFile, 0, SEEK_END);
            long sz = std::ftell(mapFile);
            std::fseek(mapFile, 0, SEEK_SET);
            std::string mapJson(sz, '\0');
            std::fread(&mapJson[0], 1, sz, mapFile);
            std::fclose(mapFile);
            int loaded = 0;
            auto pos = mapJson.find("\"gd5_to_od\"");
            if (pos != std::string::npos)
                pos = mapJson.find('{', pos);
            if (pos != std::string::npos) {
                pos++;
                while (pos < mapJson.size() && mapJson[pos] != '}') {
                    if (mapJson[pos] == '"') {
                        auto end = mapJson.find('"', pos + 1);
                        if (end == std::string::npos) break;
                        int64_t gd5Id = std::atoll(mapJson.c_str() + pos + 1);
                        auto colon = mapJson.find(':', end);
                        if (colon == std::string::npos) break;
                        int64_t odId = std::atoll(mapJson.c_str() + colon + 1);
                        fahr::id_map_insert(idMap, odId, gd5Id);
                        loaded++;
                        pos = colon + 1;
                        while (pos < mapJson.size() && mapJson[pos] != ',' && mapJson[pos] != '}') pos++;
                        if (pos < mapJson.size() && mapJson[pos] == ',') pos++;
                    } else {
                        pos++;
                    }
                }
            }
            std::printf("[GDMCL] Loaded %d province mappings from /tmp/mygrant_idmap.json\n", loaded);
        } else {
            std::printf("[GDMCL] Warning: /tmp/mygrant_idmap.json not found, using identity map\n");
            for (int64_t i = 0; i < 2000; i++)
                fahr::id_map_insert(idMap, i, i);
        }
    }

    // Load GD5 ISO → OD CID nation mapping.
    std::unordered_map<std::string, uint16_t> nationMap;
    {
        std::ifstream nf("/tmp/mygrant_nation_map.json");
        if (nf) {
            std::string raw((std::istreambuf_iterator<char>(nf)), {});
            // Minimal parse: {"AFG":69,"AGO":208,...}
            size_t p = 0;
            while (p < raw.size()) {
                auto q1 = raw.find('"', p);
                if (q1 == std::string::npos) break;
                auto q2 = raw.find('"', q1 + 1);
                if (q2 == std::string::npos) break;
                std::string iso = raw.substr(q1 + 1, q2 - q1 - 1);
                auto colon = raw.find(':', q2);
                if (colon == std::string::npos) break;
                int cid = std::atoi(raw.c_str() + colon + 1);
                nationMap[iso] = (uint16_t)cid;
                p = raw.find_first_of(",}", colon);
                if (p == std::string::npos) break;
                p++;
            }
            std::printf("[GDMCL] Loaded %zu nation mappings\n", nationMap.size());
        }
    }
    // Reverse map: CID → ISO.
    std::unordered_map<uint16_t, std::string> cidToIso;
    for (auto& [iso, cid] : nationMap) cidToIso[cid] = iso;

    // Load OD CID → country name. GD5 keys nation_data on the country name,
    // so this is the country_id a GD5 client must be given.
    // Generated by mygrant/tools/make_nation_map.py from the .odmap.
    std::unordered_map<uint16_t, std::string> cidToName;
    {
        std::ifstream cf("/tmp/mygrant_cid_to_name.json");
        if (cf) {
            std::string raw((std::istreambuf_iterator<char>(cf)), {});
            // Minimal parse: {"1":"Greenland","5":"United States of America",...}
            size_t p = 0;
            while (p < raw.size()) {
                auto k1 = raw.find('"', p);
                if (k1 == std::string::npos) break;
                auto k2 = raw.find('"', k1 + 1);
                if (k2 == std::string::npos) break;
                int cid = std::atoi(raw.c_str() + k1 + 1);
                auto colon = raw.find(':', k2);
                if (colon == std::string::npos) break;
                auto v1 = raw.find('"', colon);
                if (v1 == std::string::npos) break;
                auto v2 = raw.find('"', v1 + 1);
                if (v2 == std::string::npos) break;
                cidToName[(uint16_t)cid] = raw.substr(v1 + 1, v2 - v1 - 1);
                p = v2 + 1;
            }
            std::printf("[GDMCL] Loaded %zu country names\n", cidToName.size());
        } else {
            std::printf("[GDMCL] Warning: /tmp/mygrant_cid_to_name.json not found; "
                        "run mygrant/tools/make_nation_map.py\n");
        }
    }

    // Province id -> GD5 json_key ("(R, G, B)"), the key GD5 snapshots use.
    // OD and GD5 share province ids. Generated by make_nation_map.py.
    std::unordered_map<uint16_t, std::string> idToKey;
    {
        std::ifstream kf("/tmp/mygrant_id_to_key.json");
        if (kf) {
            std::string raw((std::istreambuf_iterator<char>(kf)), {});
            // Minimal parse: {"1":"(1, 0, 0)","2":"(2, 0, 0)",...}
            size_t p = 0;
            while (p < raw.size()) {
                auto k1 = raw.find('"', p);
                if (k1 == std::string::npos) break;
                auto k2 = raw.find('"', k1 + 1);
                if (k2 == std::string::npos) break;
                int pid = std::atoi(raw.c_str() + k1 + 1);
                auto v1 = raw.find('"', k2 + 1);
                if (v1 == std::string::npos) break;
                auto v2 = raw.find('"', v1 + 1);
                if (v2 == std::string::npos) break;
                idToKey[(uint16_t)pid] = raw.substr(v1 + 1, v2 - v1 - 1);
                p = v2 + 1;
            }
            std::printf("[GDMCL] Loaded %zu province keys\n", idToKey.size());
        } else {
            std::printf("[GDMCL] Warning: /tmp/mygrant_id_to_key.json not found; "
                        "run mygrant/tools/make_nation_map.py\n");
        }
    }
    auto jsonEscape = [](const std::string& s) {
        std::string out;
        for (char c : s) {
            if (c == '"' || c == '\\') out += '\\';
            out += c;
        }
        return out;
    };

    // Claim a country for the bridge player on OD. GD5 has no country-select
    // step of its own here, so the seat is chosen by MYGRANT_COUNTRY (ISO-A3)
    // and resolved through the nation map.
    uint16_t claimCid = 0;
    std::string bridgeCountryName;
    {
        std::string iso = "USA";
        if (const char* env = std::getenv("MYGRANT_COUNTRY")) iso = env;
        auto it = nationMap.find(iso);
        if (it == nationMap.end()) {
            std::fprintf(stderr, "[GDMCL] Unknown MYGRANT_COUNTRY '%s'\n", iso.c_str());
            return 1;
        }
        claimCid = it->second;
        seedStartResearch(iso);
        loadGeo();
    for (auto& [cid, name] : cidToName) {
        auto iit = cidToIso.find(cid);
        if (iit != cidToIso.end()) g_nameToIso[name] = iit->second;
    }
    auto nit = cidToName.find(claimCid);
        if (nit == cidToName.end()) {
            std::fprintf(stderr, "[GDMCL] No country name for CID %u\n", claimCid);
            return 1;
        }
        bridgeCountryName = nit->second;
        std::printf("[GDMCL] Will claim %s (CID=%u) once OD admits us\n",
                    iso.c_str(), claimCid);
    }
    // OD ClaimCountry: type=6, payload=u16(countryId), all little-endian.
    // Sent when OD's Welcome arrives: before that the host has not seated us
    // and refuses the claim.
    std::vector<uint8_t> claimFrame(8);
    claimFrame[0] = 6; claimFrame[1] = 0;
    claimFrame[2] = 2; claimFrame[3] = 0; claimFrame[4] = 0; claimFrame[5] = 0;
    claimFrame[6] = uint8_t(claimCid); claimFrame[7] = uint8_t(claimCid >> 8);

    // 4. Bridge threads.
    std::atomic<bool> running{true};

    // OD receive thread — started BEFORE waiting for GD5 client so pings
    // are answered and the OD connection does not time out.
    MessageQueue odToGd5;
    std::thread odThread([&]() {
        while (running.load()) {
            std::vector<uint8_t> data;
            if (wsClient.poll(data)) {
                if (data.size() >= 6) {
                    uint16_t mtype = uint16_t(data[1]) << 8 | data[0];
                    if (mtype == 5 || mtype == 71) {
                        OdFrame reply;
                        reply.type = (mtype == 5) ? 71 : 5;
                        auto pw = encode_od_frame(reply);
                        wsClient.send(pw);
                        continue;
                    }
                }
                {
                    uint16_t t = data.size() >= 2
                        ? uint16_t(uint16_t(data[1]) << 8 | data[0]) : 0;
                    if (t == 64) {
                        wsClient.send(claimFrame);
                        std::printf("[GDMCL] Welcome seen; sent ClaimCountry CID=%u\n",
                                    claimCid);
                    }
                    std::printf("[GDMCL] OD -> GD5: %zu bytes (od type %u)\n",
                                data.size(), t);
                }
                odToGd5.push(RawMessage{std::move(data)});
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            if (!wsClient.isOpen()) {
                std::printf("[GDMCL] OD connection closed\n");
                running.store(false);
            }
        }
    });

    // 5. Wait for GD5 client.
    std::printf("[GDMCL] Waiting for GD5 client...\n");
    if (!gd5Server.accept()) {
        std::fprintf(stderr, "[GDMCL] Failed to accept GD5 client\n");
        running.store(false);
        odThread.join();
        return 1;
    }
    std::printf("[GDMCL] GD5 client connected\n");

    // GD5 protocol constants.
    const char* GD5_SESSION_ID = "mygrant-bridge";
    const char* GD5_GAME_VERSION = "v50";
    int gd5ReqCounter = 0;
    bool gameStarted = false;
    uint32_t lastTurn = 0;
    uint16_t bridgePeerId = 0;

    // GD5 rebuilds every map layer on each state frame (seconds each), and OD
    // can run turns far faster than that. Send state at most this often; the
    // delta is taken against what GD5 was last sent, so skipped frames lose
    // nothing.
    const auto kStateInterval = std::chrono::seconds(10);
    auto lastStateSent = std::chrono::steady_clock::time_point{};
    auto stateDue = [&]() {
        return std::chrono::steady_clock::now() - lastStateSent >= kStateInterval;
    };
    std::unordered_map<uint16_t, uint16_t> sentOwner;
    bool stateDirty = false;   // a send was skipped; flush when next due
    // GD5 sends its orders in sync_draft; the later submit carries only the
    // turn number. Keep the draft so submit locks in what the player drafted.
    std::string lastDraftOd;
    uint32_t lastDraftOdTurn = 0xFFFFFFFFu;
    uint32_t lastDeadMs = 0;

    // Helper: build a GD5 protocol frame.
    // {"version":1,"game_version":"v50","type":"...","session_id":"...","request_id":"...","payload":{...}}
    auto gd5Frame = [&](const char* type, const std::string& payload,
                        const std::string& requestId = "") -> std::string {
        std::string rid = requestId;
        if (rid.empty()) rid = "r" + std::to_string(++gd5ReqCounter);
        return std::string("{\"version\":1,\"game_version\":\"") + GD5_GAME_VERSION +
            "\",\"type\":\"" + type +
            "\",\"session_id\":\"" + GD5_SESSION_ID +
            "\",\"request_id\":\"" + rid +
            "\",\"payload\":" + payload + "}";
    };

    // Wait for the GD5 client's first message (should be "join").
    // Retry on disconnect so a client that drops during handshake doesn't
    // kill the bridge.
    std::string firstMsg;
    while (running.load()) {
        firstMsg = gd5Server.recvFrame();
        if (!firstMsg.empty()) break;
        std::fprintf(stderr, "[GDMCL] GD5 client disconnected before join, re-accepting...\n");
        gd5Server.reaccept();
    }
    if (firstMsg.empty()) {
        running.store(false);
        odThread.join();
        return 1;
    }
    std::printf("[GDMCL] GD5 first message: %.200s\n", firstMsg.c_str());

    // Parse the join message: extract request_id and player name.
    std::string joinReqId;
    std::string gd5PlayerName = "GD5 Player";
    {
        uint32_t jlen = static_cast<uint32_t>(firstMsg.size());
        std::vector<uint8_t> wireBuf(4 + firstMsg.size());
        wireBuf[0] = uint8_t(jlen >> 24); wireBuf[1] = uint8_t(jlen >> 16);
        wireBuf[2] = uint8_t(jlen >> 8);  wireBuf[3] = uint8_t(jlen);
        std::memcpy(wireBuf.data() + 4, firstMsg.data(), firstMsg.size());
        auto jmsg = decode_gd5_frame(wireBuf.data(), wireBuf.size());
        if (jmsg) {
            joinReqId = jsonStr(firstMsg, "request_id");
            std::string nm = jsonStr(jmsg->payload_json, "name");
            if (!nm.empty()) gd5PlayerName = nm;
        }
    }
    std::printf("[GDMCL] GD5 player: %s (req=%s)\n",
                gd5PlayerName.c_str(), joinReqId.c_str());

    // Respond with "ok" containing player_id, display_name, state, and map_bundle.
    std::string joinOkPayload =
        "{\"player_id\":\"mygrant-p1\","
        "\"reconnect_token\":\"mygrant-reconn\","
        "\"display_name\":\"" + gd5PlayerName + "\","
        "\"state\":{"
            "\"session_id\":\"" + std::string(GD5_SESSION_ID) + "\","
            "\"host_id\":\"mygrant-host\","
            "\"phase\":\"LOBBY\","
            "\"turn\":0,\"max_turns\":0,"
            "\"turn_minutes\":0,"
            "\"submitted_count\":0,\"active_count\":1,"
            "\"players\":[{\"player_id\":\"mygrant-p1\",\"name\":\"" + gd5PlayerName + "\","
                "\"country_id\":\"" + bridgeCountryName + "\",\"ready\":false,\"connected\":true,"
                "\"submitted\":false,\"eliminated\":false,\"ping_ms\":0}],"
            "\"config\":{\"scenario_id\":\"modern_day\",\"scenario_settings\":{},\"max_players\":16},"
            "\"countries\":[]"
        "}}";
    gd5Server.sendFrame(gd5Frame("ok", joinOkPayload, joinReqId));
    std::printf("[GDMCL] Sent join OK to GD5 client\n");

    // Send the pre-converted GD5 map bundle immediately.
    {
        namespace fs = std::filesystem;
        std::string mapDir = "/tmp/mygrant_gd5_map";
        if (const char* e = std::getenv("MYGRANT_GD5_MAP_DIR")) mapDir = e;

        auto readFile = [](const std::string& p) -> std::string {
            std::ifstream f(p);
            if (!f) return {};
            return {std::istreambuf_iterator<char>(f), {}};
        };
        auto readBin = [](const std::string& p) -> std::vector<uint8_t> {
            std::ifstream f(p, std::ios::binary);
            if (!f) return {};
            return {std::istreambuf_iterator<char>(f), {}};
        };
        auto encodeB64 = [](const std::vector<uint8_t>& data) -> std::string {
            static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            std::string out;
            int val = 0, bits = 0;
            for (uint8_t b : data) {
                val = (val << 8) | b;
                bits += 8;
                while (bits >= 6) { bits -= 6; out += T[(val >> bits) & 0x3F]; }
            }
            if (bits > 0) out += T[(val << (6 - bits)) & 0x3F];
            while (out.size() % 4) out += '=';
            return out;
        };

        std::string mapData = readFile(mapDir + "/map_data.json");
        std::string meta = readFile(mapDir + "/meta.json");
        if (!mapData.empty() && !meta.empty()) {
            std::string idMapB64 = encodeB64(readBin(mapDir + "/id_map.png"));
            std::string terrainB64 = encodeB64(readBin(mapDir + "/terrain.png"));
            std::string politicalB64 = encodeB64(readBin(mapDir + "/political.png"));
            std::string coresB64 = encodeB64(readBin(mapDir + "/cores.png"));

            std::string bundlePayload =
                "{\"map_bundle\":{"
                "\"raw_map_data\":" + mapData +
                ",\"snapshot\":" + meta +
                ",\"images\":{\"id_map.png\":\"" + idMapB64 +
                "\",\"terrain.png\":\"" + terrainB64 +
                "\",\"political.png\":\"" + politicalB64 +
                "\",\"cores.png\":\"" + coresB64 +
                "\"}}}";
            gd5Server.sendFrame(gd5Frame("map_bundle", bundlePayload));
            std::printf("[GDMCL] Sent initial map_bundle (%zu bytes)\n",
                        bundlePayload.size());
        } else {
            std::fprintf(stderr, "[GDMCL] WARNING: No map at %s — GD5 will fail to load\n",
                         mapDir.c_str());
        }
    }

    // GD5 receive thread: read from GD5 client, translate, forward to OD.
    std::thread gd5Thread([&]() {
        while (running.load()) {
            if (!gd5Server.isOpen()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                continue;
            }
            std::string json = gd5Server.recvFrame();
            if (json.empty()) {
                std::printf("[GDMCL] GD5 client disconnected, re-accepting...\n");
                gd5Server.reaccept();
                if (gd5Server.isOpen()) {
                    std::printf("[GDMCL] GD5 client reconnected, waiting for join...\n");
                    std::string rejoin = gd5Server.recvFrame();
                    if (!rejoin.empty()) {
                        std::string rrid = jsonStr(rejoin, "request_id");
                        std::string rnm = jsonStr(rejoin, "name");
                        if (rnm.empty()) rnm = gd5PlayerName;
                        std::string rejoinOk =
                            "{\"player_id\":\"mygrant-p1\","
                            "\"reconnect_token\":\"mygrant-reconn\","
                            "\"display_name\":\"" + rnm + "\","
                            "\"state\":{"
                                "\"session_id\":\"" + std::string(GD5_SESSION_ID) + "\","
                                "\"host_id\":\"mygrant-host\","
                                "\"phase\":\"LOBBY\","
                                "\"turn\":0,\"max_turns\":0,"
                                "\"turn_minutes\":0,"
                                "\"submitted_count\":0,\"active_count\":1,"
                                "\"players\":[{\"player_id\":\"mygrant-p1\",\"name\":\"" + rnm + "\","
                                    "\"country_id\":\"\",\"ready\":false,\"connected\":true,"
                                    "\"submitted\":false,\"eliminated\":false,\"ping_ms\":0}],"
                                "\"config\":{\"scenario_id\":\"modern_day\",\"scenario_settings\":{},\"max_players\":16},"
                                "\"countries\":[]"
                            "}}";
                        gd5Server.sendFrame(gd5Frame("ok", rejoinOk, rrid));
                        std::printf("[GDMCL] Sent re-join OK\n");
                    }
                } else {
                    std::this_thread::sleep_for(std::chrono::milliseconds(500));
                }
                continue;
            }

            std::printf("[GDMCL] GD5 -> OD: %zu bytes\n", json.size());

            uint32_t jlen = static_cast<uint32_t>(json.size());
            std::vector<uint8_t> wireBuf(4 + json.size());
            wireBuf[0] = uint8_t(jlen >> 24);
            wireBuf[1] = uint8_t(jlen >> 16);
            wireBuf[2] = uint8_t(jlen >> 8);
            wireBuf[3] = uint8_t(jlen);
            std::memcpy(wireBuf.data() + 4, json.data(), json.size());

            auto gd5Msg = decode_gd5_frame(wireBuf.data(), wireBuf.size());
            if (gd5Msg) {
                int64_t gd5Int = gd5TypeStringToInt(gd5Msg->type);
                int64_t odType = fahr::translate_gd5_to_od(gd5Int);
                std::printf("[GDMCL]   GD5 '%s' -> OD type %lld\n",
                            gd5Msg->type.c_str(), (long long)odType);

                // Extract request_id for ok responses.
                std::string reqId = jsonStr(json, "request_id");

                if (gd5Msg->type == "select_country") {
                    std::string iso = jsonStr(gd5Msg->payload_json, "country_id");
                    uint16_t cid = 0;
                    auto nit = nationMap.find(iso);
                    if (nit != nationMap.end()) {
                        cid = nit->second;
                    } else if (!iso.empty()) {
                        cid = (uint16_t)std::atoi(iso.c_str());
                    }
                    OdFrame odFrame;
                    odFrame.type = 6;  // ClaimCountry
                    odFrame.payload = {uint8_t(cid & 0xFF), uint8_t(cid >> 8)};
                    wsClient.send(encode_od_frame(odFrame));
                    gd5Server.sendFrame(gd5Frame("ok",
                        "{\"state\":{\"session_id\":\"" + std::string(GD5_SESSION_ID) + "\"}}", reqId));
                    std::printf("[GDMCL]   select_country '%s' -> OD ClaimCountry cid=%u\n", iso.c_str(), cid);
                } else if (gd5Msg->type == "sync_draft" && !gd5Msg->payload_json.empty()) {
                    // GD5 sync_draft → OD Orders (type 2) without Ready.
                    std::string cmdArr = jsonArray(gd5Msg->payload_json, "commands");
                    if (cmdArr.empty()) cmdArr = jsonArray(gd5Msg->payload_json, "orders");
                    std::printf("[GDMCL]   sync_draft payload head: %.120s\n",
                                gd5Msg->payload_json.c_str());
                    std::string odOrderJson = gd5OrdersToOdJson(cmdArr, idMap);
                    // GD5 turns start at 1, OD at 0: subtract 1.
                    uint32_t gd5T = 0;
                    // Numbers, not quoted strings: jsonStr would return the next
                    // string value in the payload and the turn would read as 0.
                    int turnNo = jsonInt(gd5Msg->payload_json, "turn_number");
                    if (turnNo <= 0) turnNo = jsonInt(gd5Msg->payload_json, "turn");
                    if (turnNo > 0) gd5T = (uint32_t)turnNo;
                    uint32_t odT = (gd5T > 0) ? gd5T - 1 : 0;
                    lastDraftOd = odOrderJson;
                    lastDraftOdTurn = odT;
                    std::printf("[GDMCL]   draft -> OD json head: %.300s\n",
                                odOrderJson.c_str());
                    std::vector<uint8_t> payload;
                    payload.resize(4 + 4 + odOrderJson.size());
                    payload[0] = uint8_t(odT); payload[1] = uint8_t(odT >> 8);
                    payload[2] = uint8_t(odT >> 16); payload[3] = uint8_t(odT >> 24);
                    uint32_t blen = (uint32_t)odOrderJson.size();
                    payload[4] = uint8_t(blen); payload[5] = uint8_t(blen >> 8);
                    payload[6] = uint8_t(blen >> 16); payload[7] = uint8_t(blen >> 24);
                    std::memcpy(payload.data() + 8, odOrderJson.data(), odOrderJson.size());
                    OdFrame odFrame;
                    odFrame.type = 2;  // Orders
                    odFrame.payload = std::move(payload);
                    if (odOrderJson != "{}") wsClient.send(encode_od_frame(odFrame));   // see submit
                    if (!g_orderNote.empty()) {
                        gd5Server.sendFrame(gd5Frame("error", "{\"message\":\"" + jsonEscape(g_orderNote) + "\"}", reqId));
                        std::printf("[GDMCL]   draft note to GD5: %s\n", g_orderNote.c_str());
                    } else
                    gd5Server.sendFrame(gd5Frame("ok",
                        "{\"state\":{\"session_id\":\"" + std::string(GD5_SESSION_ID) + "\"}}", reqId));
                    std::printf("[GDMCL]   sync_draft gd5Turn=%u -> OD Orders odTurn=%u (%zu bytes)\n",
                                gd5T, odT, odOrderJson.size());
                } else if (gd5Msg->type == "submit" && !gd5Msg->payload_json.empty()) {
                    // GD5 submit → OD Orders+Ready.
                    std::string ordersArr = jsonArray(gd5Msg->payload_json, "commands");
                    if (ordersArr.empty()) ordersArr = jsonArray(gd5Msg->payload_json, "orders");
                    std::printf("[GDMCL]   submit payload: %.200s\n", gd5Msg->payload_json.c_str());
                    std::printf("[GDMCL]   commands array: %.200s\n", ordersArr.c_str());
                    std::string odOrderJson = gd5OrdersToOdJson(ordersArr, idMap);
                    std::printf("[GDMCL]   translated OD orders: %.200s\n", odOrderJson.c_str());
                    if (!g_orderNote.empty()) {
                        // A submit GD5 cannot be given in full is refused whole, as a
                        // GD5 host would: nothing reaches OD, the player is told why.
                        gd5Server.sendFrame(gd5Frame("error", "{\"message\":\"" + jsonEscape(g_orderNote) + "\"}", reqId));
                        std::printf("[GDMCL]   submit refused: %s\n", g_orderNote.c_str());
                    } else {
                    uint32_t gd5T = 0;
                    int turnNo = jsonInt(gd5Msg->payload_json, "turn");
                    if (turnNo <= 0) turnNo = jsonInt(gd5Msg->payload_json, "turn_number");
                    if (turnNo > 0) gd5T = (uint32_t)turnNo;
                    uint32_t odT = (gd5T > 0) ? gd5T - 1 : 0;
                    if (ordersArr.empty() && lastDraftOdTurn == odT) {
                        odOrderJson = lastDraftOd;
                        std::printf("[GDMCL]   submit carries no orders; using the draft (%zu bytes)\n",
                                    odOrderJson.size());
                    }
                    std::vector<uint8_t> payload;
                    payload.resize(4 + 4 + odOrderJson.size());
                    payload[0] = uint8_t(odT); payload[1] = uint8_t(odT >> 8);
                    payload[2] = uint8_t(odT >> 16); payload[3] = uint8_t(odT >> 24);
                    uint32_t blen = (uint32_t)odOrderJson.size();
                    payload[4] = uint8_t(blen); payload[5] = uint8_t(blen >> 8);
                    payload[6] = uint8_t(blen >> 16); payload[7] = uint8_t(blen >> 24);
                    std::memcpy(payload.data() + 8, odOrderJson.data(), odOrderJson.size());
                    OdFrame odFrame;
                    odFrame.type = 2;  // Orders
                    odFrame.payload = std::move(payload);
                    // OD drops all of a seat's pending builds whenever Orders arrive
                    // (a resubmission replaces them), including builds already under
                    // way. A turn with no new commands therefore sends Ready alone.
                    if (odOrderJson != "{}") wsClient.send(encode_od_frame(odFrame));
                    // Also send OD Ready (type 3) so the turn advances.
                    OdFrame readyFrame;
                    readyFrame.type = 3;  // Ready
                    wsClient.send(encode_od_frame(readyFrame));
                    // These queue items are now ordered; the next sync only adds to them.
                    // Held until OD starts a later turn: orders for a turn OD has
                    // already left are dropped, and must be sendable again.
                    g_queuePend = g_queueCur; g_queuePendTurn = (int)odT;
                    gd5Server.sendFrame(gd5Frame("ok",
                        "{\"state\":{\"session_id\":\"" + std::string(GD5_SESSION_ID) + "\"}}", reqId));
                    std::printf("[GDMCL]   submit gd5Turn=%u -> OD Orders+Ready odTurn=%u (%zu bytes)\n",
                                gd5T, odT, odOrderJson.size());
                    }
                } else if (gd5Msg->type == "set_ready") {
                    OdFrame odFrame;
                    odFrame.type = 3;
                    wsClient.send(encode_od_frame(odFrame));
                    gd5Server.sendFrame(gd5Frame("ok",
                        "{\"state\":{\"session_id\":\"" + std::string(GD5_SESSION_ID) + "\"}}", reqId));
                    std::printf("[GDMCL]   set_ready -> OD Ready\n");
                } else if (gd5Msg->type == "unsubmit") {
                    OdFrame odFrame;
                    odFrame.type = 9;
                    wsClient.send(encode_od_frame(odFrame));
                    gd5Server.sendFrame(gd5Frame("ok",
                        "{\"state\":{\"session_id\":\"" + std::string(GD5_SESSION_ID) + "\"}}", reqId));
                    std::printf("[GDMCL]   unsubmit -> OD Withdraw\n");
                } else if (gd5Msg->type == "chat") {
                    // GD5 chat → OD Chat (type 4): u16 fromPeerId + str text.
                    std::string text = jsonStr(gd5Msg->payload_json, "text");
                    // Build binary: u16(0) + u32(len) + bytes.
                    std::vector<uint8_t> pay(2 + 4 + text.size());
                    pay[0] = 0; pay[1] = 0;  // fromPeerId=0, server sets it
                    uint32_t tl = (uint32_t)text.size();
                    pay[2] = uint8_t(tl); pay[3] = uint8_t(tl >> 8);
                    pay[4] = uint8_t(tl >> 16); pay[5] = uint8_t(tl >> 24);
                    std::memcpy(pay.data() + 6, text.data(), text.size());
                    OdFrame odFrame;
                    odFrame.type = 4;  // Chat
                    odFrame.payload = std::move(pay);
                    wsClient.send(encode_od_frame(odFrame));
                    std::printf("[GDMCL]   chat -> OD Chat\n");
                } else if (gd5Msg->type == "join" || gd5Msg->type == "reconnect") {
                    // Late join/reconnect — reply with ok + current state.
                    std::string rid = jsonStr(json, "request_id");
                    std::string okPay =
                        "{\"player_id\":\"mygrant-p1\","
                        "\"display_name\":\"" + gd5PlayerName + "\","
                        "\"state\":{\"session_id\":\"" + std::string(GD5_SESSION_ID) + "\","
                            "\"phase\":\"LOBBY\",\"turn\":0}}";
                    gd5Server.sendFrame(gd5Frame("ok", okPay, rid));
                    std::printf("[GDMCL]   join/reconnect -> ok\n");
                } else if (gd5Msg->type == "hello") {
                    std::printf("[GDMCL]   hello (handled locally)\n");
                } else if (gd5Msg->type == "pong") {
                    std::printf("[GDMCL]   pong (handled locally)\n");
                } else if (gd5Msg->type == "ready") {
                    // GD5 ready → OD Ready (type 3).
                    OdFrame odFrame;
                    odFrame.type = 3;
                    wsClient.send(encode_od_frame(odFrame));
                    std::string rid = jsonStr(json, "request_id");
                    gd5Server.sendFrame(gd5Frame("ok",
                        "{\"state\":{\"session_id\":\"" + std::string(GD5_SESSION_ID) + "\"}}", rid));
                    std::printf("[GDMCL]   ready -> OD Ready + ok\n");
                } else {
                    std::printf("[GDMCL]   GD5 '%s' unhandled (no OD equivalent)\n",
                                gd5Msg->type.c_str());
                }
            }
        }
    });

    std::unordered_map<uint16_t, uint16_t> ownerCache = []() {
                            std::unordered_map<uint16_t, uint16_t> m;
                            std::ifstream fs("/tmp/mygrant_full_state.json");
                            if (!fs) return m;
                            std::string raw((std::istreambuf_iterator<char>(fs)), {});
                            // Minimal JSON parse: {"pid": cid, ...}
                            size_t pos = 0;
                            while (pos < raw.size()) {
                                auto q1 = raw.find('"', pos);
                                if (q1 == std::string::npos) break;
                                auto q2 = raw.find('"', q1 + 1);
                                if (q2 == std::string::npos) break;
                                auto colon = raw.find(':', q2);
                                if (colon == std::string::npos) break;
                                uint16_t pid = (uint16_t)std::atoi(raw.substr(q1+1, q2-q1-1).c_str());
                                size_t numStart = colon + 1;
                                while (numStart < raw.size() && (raw[numStart] == ' ' || raw[numStart] == '\t')) numStart++;
                                uint16_t cid = (uint16_t)std::atoi(raw.c_str() + numStart);
                                if (pid > 0) m[pid] = cid;
                                pos = numStart + 1;
                                auto next = raw.find_first_of(",}", pos);
                                pos = (next == std::string::npos) ? raw.size() : next + 1;
                            }
                            std::printf("[GDMCL] Pre-seeded ownerCache: %zu provinces from full_state.json\n", m.size());
                            return m;
                        }();
    // Armies as GD5 draws them: one "Infantry Type 2000" per (province, country)
    // entry, health = troops / 1000. That is how the GD5 map bundle was made
    // from OD's armies.json, and recruit orders use the same factor.
    std::map<uint16_t, std::vector<std::pair<uint16_t, uint32_t>>> armyCache;
    std::unordered_map<uint16_t, std::string> sentArmySig;
    bool deltaPending = false;
    uint32_t deltaTurn = 0;
    auto flushDelta = [&](uint32_t gd5TurnNum) {
        std::map<uint16_t, std::string> bodies;
        for (auto& [pid, oid] : ownerCache) {
            auto nit = cidToName.find(oid);
            if (!idToKey.count(pid) || nit == cidToName.end()) continue;
            auto sit = sentOwner.find(pid);
            if (sit != sentOwner.end() && sit->second == oid) continue;
            sentOwner[pid] = oid;
            bodies[pid] = "\"owner\":\"" + jsonEscape(nit->second) + "\"";
        }
        // Everything standing in a province, land armies then OD ships, as GD5 units.
        std::map<uint16_t, std::string> desired;
        auto addUnit = [&](uint16_t pid, const std::string& unit) {
            auto& u = desired[pid];
            if (!u.empty()) u += ',';
            u += unit;
        };
        for (auto& [pid, list] : armyCache) {
            desired[pid];   // an emptied province must still be cleared
            for (auto& [cid, count] : list) {
                auto nit = cidToName.find(cid);
                if (nit == cidToName.end()) continue;
                uint32_t hp = std::max<uint32_t>(1, count / 1000);
                addUnit(pid, "{\"type\":\"Infantry Type 2000\",\"owner\":\"" + jsonEscape(nit->second) +
                         "\",\"health\":" + std::to_string(hp) + ".0,\"max_health\":" + std::to_string(hp) +
                         ",\"speed\":1,\"attack\":100,\"defense\":0,\"level\":0,"
                         "\"order\":{\"type\":\"MOVE\",\"path\":[]},\"custom_name\":\"\",\"naval_unit\":false}");
            }
        }
        for (size_t i = 0; i < g_ships.size(); i++) {
            const ShipRec& sh = g_ships[i];
            auto nit = cidToName.find((uint16_t)sh.cid);
            int gp = geoProvinceAt(sh.lat, sh.lon);
            if (nit == cidToName.end() || gp <= 0) continue;
            // GD5 hit points for the hull, scaled by OD's health percentage.
            int maxhp = sh.type == "carrier" ? 6000 : 2400;
            int hp = std::max(1, maxhp * sh.health / 100);
            addUnit((uint16_t)gp, std::string("{\"type\":\"") + gd5ShipName(sh.type) + "\",\"owner\":\"" +
                     jsonEscape(nit->second) + "\",\"health\":" + std::to_string(hp) + ".0,\"max_health\":" +
                     std::to_string(maxhp) + ",\"speed\":1,\"attack\":1200,\"defense\":200,\"level\":0,"
                     "\"order\":{\"type\":\"MOVE\",\"path\":[]},\"unit_id\":\"od-ship-" + std::to_string(i) +
                     "\",\"custom_name\":\"OD ship " + std::to_string(i) + "\",\"naval_unit\":true}");
        }
        for (auto& [pid, sig] : sentArmySig) desired[pid];   // where something used to be
        for (auto& [pid, units] : desired) {
            if (!idToKey.count(pid)) continue;
            auto sit = sentArmySig.find(pid);
            if (sit == sentArmySig.end() ? units.empty() : sit->second == units) continue;
            sentArmySig[pid] = units;
            auto& bd = bodies[pid];
            if (!bd.empty()) bd += ',';
            bd += "\"units\":[" + units + "]";
        }
        std::string provs;
        for (auto& [pid, body] : bodies) {
            if (!provs.empty()) provs += ',';
            provs += '"' + jsonEscape(idToKey[pid]) + "\":{" + body + "}";
        }
        std::string envelope = "{\"mygrant\":1,\"source\":\"od\",\"turn\":" + std::to_string(gd5TurnNum) +
                               ",\"provinces\":{" + provs + "},\"ships\":[],\"armies\":[]}";
        std::string statePayload =
            "{\"state\":{\"session_id\":\"" + std::string(GD5_SESSION_ID) + "\","
            "\"phase\":\"TURN\",\"turn\":" + std::to_string(gd5TurnNum) + ","
            "\"game_state\":" + envelope + "}}";
        gd5Server.sendFrame(gd5Frame("ok", statePayload));
        size_t withUnits = 0;
        for (auto& [pid, body] : bodies) if (body.find("\"units\"") != std::string::npos) withUnits++;
        std::printf("[GDMCL]   state -> GD5: %zu provinces changed, %zu with units\n", bodies.size(), withUnits);
        lastStateSent = std::chrono::steady_clock::now();
        deltaPending = false;
    };

    // The state GD5 needs to leave its lobby and show the turn it is on.
    auto sendTurnState = [&](uint32_t odTurn) {
        std::string statePayload =
            "{\"state\":{\"session_id\":\"" + std::string(GD5_SESSION_ID) + "\","
            "\"phase\":\"TURN\","
            "\"turn\":" + std::to_string(odTurn + 1) + ","
            "\"turn_minutes\":" + std::to_string(lastDeadMs / 60000) + ","
            "\"players\":[{\"player_id\":\"mygrant-p1\",\"name\":\"" + gd5PlayerName + "\","
                "\"country_id\":\"" + bridgeCountryName + "\",\"ready\":false,\"submitted\":false,\"connected\":true,\"eliminated\":false,\"ping_ms\":0}],"
            "\"config\":{\"scenario_id\":\"modern_day\",\"scenario_settings\":{},\"max_players\":16},"
            "\"countries\":[]}}";
        gd5Server.sendFrame(gd5Frame("ok", statePayload));
        lastStateSent = std::chrono::steady_clock::now();
        stateDirty = false;
    };

    // Main thread: forward OD->GD5 messages.
    while (running.load()) {
        // OD goes quiet once it is waiting on players, so a send skipped by
        // the throttle must be flushed by the clock, not by the next frame.
        if (gameStarted && stateDirty && stateDue()) sendTurnState(lastTurn);
        if (gameStarted && deltaPending && stateDue()) flushDelta(deltaTurn);
        RawMessage msg;
        if (!odToGd5.pop(msg)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }
        // Process this message and drain the rest.
        do {
            auto frame = decode_od_frame(msg.data.data(), msg.data.size());
            if (frame) {
                int64_t gd5Type = fahr::translate_od_to_gd5(frame->type);
                std::printf("[GDMCL]   OD type=%u -> GD5 type %lld\n",
                            frame->type, (long long)gd5Type);

                if (frame->type == 64 && frame->payload.size() >= 2) {
                    // OD Welcome: first u16 is our peerId.
                    bridgePeerId = uint16_t(frame->payload[0]) |
                                   (uint16_t(frame->payload[1]) << 8);
                    std::printf("[GDMCL]   Welcome: bridgePeerId=%u\n", bridgePeerId);
                } else if (frame->type == 66) {
                    // OD Snapshot (type 66) -> GD5 map_bundle via Dragoman.
#if MYGRANT_HAS_DRAGOMAN
                    // Extract map name from snapshot payload.
                    // Snapshot payload: u16 nameLen + name + ...
                    if (frame->payload.size() >= 2) {
                        uint16_t nameLen = frame->payload[0] |
                                           (uint16_t(frame->payload[1]) << 8);
                        if (nameLen > 0 && 2 + nameLen <= frame->payload.size()) {
                            std::string mapName(
                                frame->payload.begin() + 2,
                                frame->payload.begin() + 2 + nameLen);
                            std::printf("[GDMCL]   OD Snapshot map='%s'\n",
                                        mapName.c_str());

                            // Find the .odmap file.
                            namespace fs = std::filesystem;
                            std::string odmapPath;
                            for (auto& cand : {
                                "data/STDmaps/" + mapName + ".odmap",
                                "data/STDmaps/" + mapName + "/map.odmap"
                            }) {
                                if (fs::exists(cand)) { odmapPath = cand; break; }
                            }

                            if (!odmapPath.empty()) {
                                // Convert to GD5 via Dragoman.
                                auto tmpOut = fs::temp_directory_path() / "mygrant_od_to_gd5";
                                fs::create_directories(tmpOut);

                                dg_options opts;
                                dg_options_defaults(&opts);
                                dg_report* report = nullptr;
                                int rc = dg_convert(odmapPath.c_str(),
                                                    tmpOut.c_str(),
                                                    DG_FORMAT_GD5, &opts, &report);
                                if (report) {
                                    for (int i = 0; i < dg_report_count(report) && i < 5; i++)
                                        std::printf("[DRAGOMAN] %s: %s\n",
                                                    dg_report_code(report, i),
                                                    dg_report_message(report, i));
                                    dg_report_free(report);
                                }

                                if (rc == 0) {
                                    // Read map_data.json and meta.json, encode images as base64,
                                    // and build a GD5 map_bundle frame.
                                    auto readFile = [](const std::string& p) -> std::string {
                                        std::ifstream f(p);
                                        if (!f) return {};
                                        return {std::istreambuf_iterator<char>(f), {}};
                                    };
                                    auto encodeB64 = [](const std::vector<uint8_t>& data) -> std::string {
                                        static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
                                        std::string out;
                                        int val = 0, bits = 0;
                                        for (uint8_t b : data) {
                                            val = (val << 8) | b;
                                            bits += 8;
                                            while (bits >= 6) { bits -= 6; out += T[(val >> bits) & 0x3F]; }
                                        }
                                        if (bits > 0) out += T[(val << (6 - bits)) & 0x3F];
                                        while (out.size() % 4) out += '=';
                                        return out;
                                    };
                                    auto readBin = [](const std::string& p) -> std::vector<uint8_t> {
                                        std::ifstream f(p, std::ios::binary);
                                        if (!f) return {};
                                        return {std::istreambuf_iterator<char>(f), {}};
                                    };

                                    std::string mapData = readFile((tmpOut / "map_data.json").string());
                                    std::string meta = readFile((tmpOut / "meta.json").string());
                                    std::string idMapB64 = encodeB64(readBin((tmpOut / "id_map.png").string()));
                                    std::string terrainB64 = encodeB64(readBin((tmpOut / "terrain.png").string()));
                                    std::string politicalB64 = encodeB64(readBin((tmpOut / "political.png").string()));
                                    std::string coresB64 = encodeB64(readBin((tmpOut / "cores.png").string()));

                                    std::string bundlePayload =
                                        "{\"map_bundle\":{"
                                        "\"raw_map_data\":" + mapData +
                                        ",\"snapshot\":" + meta +
                                        ",\"images\":{\"id_map.png\":\"" + idMapB64 +
                                        "\",\"terrain.png\":\"" + terrainB64 +
                                        "\",\"political.png\":\"" + politicalB64 +
                                        "\",\"cores.png\":\"" + coresB64 +
                                        "\"}}}";
                                    gd5Server.sendFrame(gd5Frame("map_bundle", bundlePayload));
                                    std::printf("[GDMCL]   -> GD5 map_bundle (%zu bytes)\n",
                                                bundlePayload.size());
                                }
                                fs::remove_all(tmpOut);
                            }
                        }
                    }
#else
                    std::printf("[GDMCL]   OD Snapshot but Dragoman not linked\n");
#endif
                } else if (frame->type == 67 && frame->payload.size() >= 16) {
                    // OD Delta -> self-describing Mygrant envelope.
                    // Payload: u32 turnNumber (NetWorld) + u32 blobLen + packTurn
                    const uint8_t* p = frame->payload.data();
                    size_t plen = frame->payload.size();
                    uint32_t blobLen = uint32_t(p[4]) | (uint32_t(p[5]) << 8) |
                                       (uint32_t(p[6]) << 16) | (uint32_t(p[7]) << 24);
                    const uint8_t* blob = p + 8;
                    size_t blobAvail = plen - 8;
                    if (blobLen > blobAvail) blobLen = (uint32_t)blobAvail;
                    auto td = decode_full_turn(blob, blobLen);
                    if (td && !stateDue()) stateDirty = true;
                    // Ownership and the watch log run for EVERY delta; only the send
                    // to GD5 is throttled. Gating the cache dropped conquests that
                    // landed inside the throttle window.
                    if (td) {
                        const bool sendNow = stateDue();
                        // Accumulate province owners into a persistent cache.
                        // Pre-seeded from /tmp/mygrant_full_state.json (turn-0 ownership).

                        for (auto& prov : td->provinces) {
                            if (prov.owner) ownerCache[prov.id] = *prov.owner;
                        }
                        std::printf("[GDMCL]   Delta turn=%u provs=%u ships=%u armies=%u ownerCache=%zu\n",
                                    td->header.turnNumber, td->header.provinceCount,
                                    td->header.shipCount, td->header.armyCount,
                                    ownerCache.size());

                        if (const char* w = std::getenv("MYGRANT_WATCH")) {
                            std::string wp = std::string(",") + w + ",";
                            for (auto& pv : td->provinces)
                                if (wp.find("," + std::to_string(pv.id) + ",") != std::string::npos)
                                    std::printf("[GDMCL]   WATCH province %u turn=%u: owner=%d industry=%d fort=%d pop=%lld\n",
                                        pv.id, td->header.turnNumber, pv.owner ? (int)*pv.owner : -1,
                                        pv.industry ? (int)*pv.industry : -1, pv.fort ? (int)*pv.fort : -1,
                                        pv.population ? (long long)*pv.population : -1LL);
                            // Debug: print OD's army units in the watched provinces.
                            std::string ws = std::string(",") + w + ",";
                            { size_t n = 0; std::printf("[GDMCL]   WATCH armies in delta:");
                              for (auto& a : td->armies) { if (n++ < 6) { std::printf(" [p%u:", a.provinceId);
                                for (auto& u : a.units) std::printf(" c%u/%u", u.countryId, u.count); std::printf("]"); } }
                              std::printf(" total=%zu\n", n); }
                            for (auto& a : td->armies) {
                                bool hit = ws.find("," + std::to_string(a.provinceId) + ",") != std::string::npos;
                                // "cidN" watches every province holding units of country N.
                                for (auto& u : a.units)
                                    if (ws.find(",cid" + std::to_string(u.countryId) + ",") != std::string::npos) hit = true;
                                if (!hit) continue;
                                std::printf("[GDMCL]   WATCH prov %u:", a.provinceId);
                                for (auto& u : a.units)
                                    std::printf(" (cid=%u n=%u)", u.countryId, u.count);
                                std::printf("\n");
                            }
                        }
                        // Armies: OD sends the full list each turn. Keep the latest per
                        // province; the flush sends only what GD5 has not seen.
                        for (auto& sd : td->ships) {
                            if (sd.shipIndex >= g_ships.size()) g_ships.resize(sd.shipIndex + 1);
                            ShipRec& r = g_ships[sd.shipIndex];
                            if (sd.lat) r.lat = *sd.lat;
                            if (sd.lon) r.lon = *sd.lon;
                            if (sd.health) r.health = *sd.health;
                            if (sd.countryId) r.cid = *sd.countryId;
                        }
                        for (auto& a : td->armies) {
                            auto& v = armyCache[a.provinceId];
                            v.clear();
                            for (auto& u : a.units) v.emplace_back(u.countryId, u.count);
                        }
                        deltaPending = true;
                        deltaTurn = td->header.turnNumber + 2;  // the delta is the turn that resolved (OD from 0): GD5 is now on the next one, from 1
                        if (sendNow) flushDelta(deltaTurn);
                    }
                } else if (frame->type == 73) {
                    // OD LobbyState → GD5 "ok" with state payload.
                    auto ls = decode_lobby_state(frame->payload.data(),
                                                 frame->payload.size());
                    if (ls && gameStarted && !stateDue()) stateDirty = true;
                    if (ls && (!gameStarted || stateDue())) {
                        // Build GD5-format players array.
                        std::string players = "[";
                        for (size_t i = 0; i < ls->peers.size(); i++) {
                            if (i > 0) players += ",";
                            auto& peer = ls->peers[i];
                            std::string pid = (peer.peerId == bridgePeerId)
                                ? "mygrant-p1"
                                : "p" + std::to_string(peer.peerId);
                            // GD5 keys nation_data on the country name.
                            // OD reports countryId 0 for a seat it has not
                            // confirmed, so fall back to what we claimed.
                            uint16_t pcid = peer.countryId;
                            if (pcid == 0 && peer.peerId == bridgePeerId)
                                pcid = claimCid;
                            auto cit = cidToName.find(pcid);
                            std::string countryTag =
                                cit != cidToName.end() ? cit->second : std::string();
                            players += "{\"player_id\":\"" + pid + "\","
                                "\"name\":\"" + peer.name + "\","
                                "\"country_id\":\"" + countryTag + "\","
                                "\"ready\":false,\"connected\":true,"
                                "\"submitted\":" + (peer.submitted ? "true" : "false") + ","
                                "\"eliminated\":false,\"ping_ms\":0}";
                        }
                        players += "]";
                        std::string phase = gameStarted ? "TURN" : "LOBBY";
                        // OD turns start at 0, GD5 at 1: add 1.
                        uint32_t turn = gameStarted ? (lastTurn + 1) : 0;
                        std::string statePayload =
                            "{\"state\":{\"session_id\":\"" + std::string(GD5_SESSION_ID) + "\","
                            "\"phase\":\"" + phase + "\","
                            "\"turn\":" + std::to_string(turn) + ","
                            "\"players\":" + players + ","
                            "\"config\":{\"scenario_id\":\"modern_day\",\"scenario_settings\":{},\"max_players\":16},"
                            "\"countries\":[]}}";
                        gd5Server.sendFrame(gd5Frame("ok", statePayload));
                        std::printf("[GDMCL]   LobbyState -> %zu peers (phase=%s)\n",
                                    ls->peers.size(), phase.c_str());
                    }
                } else if (frame->type == 72) {
                    // OD ChatFrom → GD5 chat broadcast.
                    gd5Server.sendFrame(gd5Frame("ok",
                        "{\"state\":{\"session_id\":\"" + std::string(GD5_SESSION_ID) + "\"}}"));
                } else if (frame->type == 69 && frame->payload.size() >= 4) {
                    // TurnBegin → GD5 "ok" with state phase=TURN.
                    const uint8_t* tb = frame->payload.data();
                    uint32_t turnNum = uint32_t(tb[0]) | (uint32_t(tb[1])<<8)
                                     | (uint32_t(tb[2])<<16) | (uint32_t(tb[3])<<24);
                    uint32_t deadMs = 0;
                    if (frame->payload.size() >= 8) {
                        deadMs = uint32_t(tb[4]) | (uint32_t(tb[5])<<8)
                               | (uint32_t(tb[6])<<16) | (uint32_t(tb[7])<<24);
                    }
                    // OD turns start at 0, GD5 at 1: add 1.
                    uint32_t gd5TurnNum = turnNum + 1;
                    lastDeadMs = deadMs;
                    if (!gameStarted || stateDue()) {
                        sendTurnState(turnNum);
                    } else {
                        stateDirty = true;
                    }
                    if (g_queuePendTurn >= 0 && (int)turnNum > g_queuePendTurn) {
                        for (auto& [k, n] : g_queuePend) g_queueBase[k] = n;
                        g_queuePend.clear(); g_queuePendTurn = -1;
                    }
                    if (!gameStarted) { deltaPending = true; deltaTurn = turnNum + 1; }   // the fleet, from turn one
                    gameStarted = true;
                    lastTurn = turnNum;  // keep OD-relative
                    std::printf("[GDMCL]   TurnBegin odTurn=%u -> gd5Turn=%u deadline=%u ms\n",
                                turnNum, gd5TurnNum, deadMs);
                } else {
                    // All other OD types: forward as GD5 "ok" with mygrant info.
                    std::string opaque = "{\"mygrant\":1,\"source\":\"od\""
                        ",\"od_type\":" + std::to_string(frame->type) +
                        ",\"size\":" + std::to_string(frame->payload.size()) +
                        "}";
                    gd5Server.sendFrame(gd5Frame("ok", opaque));
                }
            }
        } while (odToGd5.pop(msg));
    }

    running.store(false);
    if (gd5Thread.joinable()) gd5Thread.join();
    if (odThread.joinable()) odThread.join();
    wsClient.close();
    gd5Server.close();
    std::printf("[GDMCL] Bridge stopped\n");
    return 0;
}

int Bridge::run() {
    std::printf("Mygrant bridge v%s starting in %s mode\n",
        "0.1.0", m_config.mode == BridgeMode::ODMCL ? "ODMCL" : "GDMCL");

    if (translateOnly()) return 0;
    if (m_config.mode == BridgeMode::ODMCL)
        return runOdmcl(m_config);
    else
        return runGdmcl(m_config);
}

void Bridge::shutdown() {
    // TODO: signal the message loops to exit
}

void Bridge::handle_od_to_gd5(const OdFrame& frame) {
    int64_t gd5Type = fahr::translate_od_to_gd5(frame.type);
    if (gd5Type == 0) return;

    int64_t err = fahr::validate_od_frame(static_cast<int64_t>(frame.length));
    if (err != fahr::ERR_NONE) {
        std::fprintf(stderr, "[bridge] OD frame validation failed: %lld\n",
                     (long long)err);
        return;
    }
}

void Bridge::handle_gd5_to_od(const Gd5Message& msg) {
    int64_t gd5Int = gd5TypeStringToInt(msg.type);
    int64_t odType = fahr::translate_gd5_server_to_od(gd5Int);
    if (odType == 0) return;
}

} // namespace mygrant
