// Monuments: the game's half. The rules are in src/Monuments.h, which has no
// world in it and is tested on its own.
//
// What lives here is everything that needs a map: which province a monument
// stands in, whether it may be built there, what its effect reaches, and what
// the slots cost this country this turn.
//
// ── ONE PLACE ANSWERS, AND FOUR THINGS ASK ──
//
// The panel, a map script, a mod through the ABI and the AI all ask the same
// questions, and the answers must be the same for all of them. So the
// accessors below are the whole interface -- monumentKindAt, monumentLevelAt,
// monumentActiveAt, monumentEffect, monumentEffectAt -- and nothing outside
// this file works an effect out from the catalogue for itself. See the note in
// Monuments.h about what a second copy of a rule costs.
//
// ── THE EFFECT CACHE, AND WHY IT IS NOT COMPUTED ON DEMAND ──
//
// monumentEffectAt is asked per province while drawing, which is thousands of
// calls a frame, and the honest answer needs a walk of the province graph out
// to the monument's radius. So it is built the other way round and once: each
// active monument walks outward to its own radius and adds itself to a map,
// rebuilt when something changes and at the start of a turn. A country with
// eleven monuments and a radius of three walks a few hundred provinces; a
// frame that asked the question directly would walk that per province.

#include "Game.h"

#include "GameInternals.h"
#include "i18n/Locale.h"
#include "json.hpp"
#include "i18n/Text.h"

#include <algorithm>
#include <cmath>
#include <queue>
#include <unordered_set>

// ── What is where ───────────────────────────────────────────────────────────

/**
 * Who owns a province, for this file's purposes.
 *
 * m_provinceCountryLookup is the fast path the loader builds and every turn
 * keeps current; the map is the fallback for a province outside it, which is
 * what a save from a bigger map looks like while it is being loaded.
 */
namespace {
// Why a monument cannot be put somewhere. Returned in English, for mods and the
// AI as much as for the panels, which translate it as they draw it.
enum Refusal { R_KIND, R_PROVINCE, R_NOT_YOURS, R_TAKEN, R_RESEARCH, R_COAST, R_MONEY, R_FIXED, R_HERE, R_COMING, R_GONE };
const char* kMonumentRefusals[] = {
    "No such monument.", "No such province.", "That province is not yours.", "This province already has a monument.",
    "You have not researched it yet.", "It has to stand on the coast.", "You cannot afford it.", "This one cannot be moved.",
    "It already stands there.", "Another monument is on its way there.", "There is no monument of yours there.",
};
}  // namespace

int Game::monumentOwnerOf(int pid) const {
    if (pid > 0 && (size_t)pid < m_provinceCountryLookup.size())
        return m_provinceCountryLookup[pid];
    const Province* p = m_provinces.getProvinceById(pid);
    return p ? p->countryId : 0;
}

int Game::monumentKindAt(int pid) const {
    auto it = m_monuments.find(pid);
    return it == m_monuments.end() ? -1 : (int)it->second.kind;
}

int Game::monumentLevelAt(int pid) const {
    auto it = m_monuments.find(pid);
    return it == m_monuments.end() ? 0 : it->second.level;
}

bool Game::monumentActiveAt(int pid) const {
    auto it = m_monuments.find(pid);
    return it != m_monuments.end() && it->second.active;
}

std::vector<odmon::Holding> Game::monumentsOf(int countryId) const {
    std::vector<odmon::Holding> out;
    for (const auto& [pid, h] : m_monuments) {
        if (monumentOwnerOf(pid) != countryId) continue;
        out.push_back(h);
    }
    // Sorted by province id, so the panel lists them the same way twice and a
    // replay on another machine agrees. chargeOrder sorts it again for money.
    std::sort(out.begin(), out.end(),
              [](const odmon::Holding& a, const odmon::Holding& b) {
                  return a.provinceId < b.provinceId;
              });
    return out;
}

int Game::monumentSlotsUsed(int countryId) const {
    return odmon::activeCount(monumentsOf(countryId));
}

float Game::monumentUpkeep(int countryId) const {
    return odmon::upkeep(monumentsOf(countryId));
}

float Game::monumentSwitchOnCost(int countryId, odmon::Kind kind, int level) const {
    return odmon::runCost(kind, level) + odmon::slotSurcharge(monumentSlotsUsed(countryId) + 1);
}

float Game::monumentNextSlotCost(int countryId) const {
    return odmon::slotCost(monumentSlotsUsed(countryId) + 1);
}

// ── Whether one may be built ────────────────────────────────────────────────

bool Game::canBuildMonument(int countryId, int pid, int kindIndex,
                            std::string& whyNot) const {
    whyNot.clear();
    if (kindIndex < 0 || kindIndex >= odmon::kKindCount) {
        whyNot = kMonumentRefusals[R_KIND];
        return false;
    }
    const odmon::Kind kind = (odmon::Kind)kindIndex;
    const Province* p = m_provinces.getProvinceById(pid);
    if (!p) { whyNot = kMonumentRefusals[R_PROVINCE]; return false; }
    if (p->countryId != countryId) {
        whyNot = kMonumentRefusals[R_NOT_YOURS];
        return false;
    }
    // ONE PER PROVINCE. A monument is the thing a province is known for, and a
    // province with three of them is a province with none.
    if (m_monuments.count(pid)) {
        whyNot = kMonumentRefusals[R_TAKEN];
        return false;
    }
    if (!hasResearched(odmon::unlockNode(kind), countryId)) {
        whyNot = kMonumentRefusals[R_RESEARCH];
        return false;
    }
    if (odmon::spec(kind).needsPort && !isProvinceCoastal(pid)) {
        whyNot = kMonumentRefusals[R_COAST];
        return false;
    }
    const Country* c = m_countries.getCountry(countryId);
    if (c && c->treasury < odmon::levelCost(kind, 0)) {
        whyNot = kMonumentRefusals[R_MONEY];
        return false;
    }
    return true;
}

bool Game::buildMonument(int countryId, int pid, int kindIndex) {
    std::string why;
    if (!canBuildMonument(countryId, pid, kindIndex, why)) return false;
    const odmon::Kind kind = (odmon::Kind)kindIndex;

    auto& all = m_countries.getAll();
    auto cit = all.find(countryId);
    if (cit == all.end()) return false;
    cit->second.treasury -= odmon::levelCost(kind, 0);

    odmon::Holding h;
    h.provinceId = pid;
    h.kind = kind;
    h.level = 1;
    // ACTIVE ON ARRIVAL. A monument that had to be switched on after it was
    // built would be switched on by everybody every time, which is a click
    // rather than a decision -- and the slot it takes is charged from the next
    // turn, where the player will see it on the economy screen.
    h.active = true;
    m_monuments[pid] = h;
    rebuildMonumentEffects();
    return true;
}

bool Game::upgradeMonument(int countryId, int pid) {
    auto it = m_monuments.find(pid);
    if (it == m_monuments.end() || monumentOwnerOf(pid) != countryId) return false;
    const odmon::Spec& s = odmon::spec(it->second.kind);
    if (it->second.level >= s.maxLevel) return false;
    const float cost = odmon::levelCost(it->second.kind, it->second.level);

    auto& all = m_countries.getAll();
    auto cit = all.find(countryId);
    if (cit == all.end() || cit->second.treasury < cost) return false;
    cit->second.treasury -= cost;
    it->second.level++;
    rebuildMonumentEffects();
    return true;
}

bool Game::dismantleMonument(int countryId, int pid) {
    auto it = m_monuments.find(pid);
    if (it == m_monuments.end() || monumentOwnerOf(pid) != countryId) return false;
    auto& all = m_countries.getAll();
    auto cit = all.find(countryId);
    if (cit == all.end() || cit->second.treasury < odmon::kDismantleCost) return false;
    cancelMonumentMove(countryId, pid);
    cit->second.treasury -= odmon::kDismantleCost;
    m_monuments.erase(it);
    rebuildMonumentEffects();
    return true;
}

bool Game::setMonumentActive(int countryId, int pid, bool active) {
    auto it = m_monuments.find(pid);
    if (it == m_monuments.end() || monumentOwnerOf(pid) != countryId) return false;
    if (it->second.active == active) return true;
    it->second.active = active;
    rebuildMonumentEffects();
    return true;
}

bool Game::moveMonument(int countryId, int fromPid, int toPid) {
    auto it = m_monuments.find(fromPid);
    if (it == m_monuments.end() || monumentOwnerOf(fromPid) != countryId) return false;
    if (!odmon::spec(it->second.kind).movable) return false;
    if (m_monuments.count(toPid)) return false;
    const Province* dst = m_provinces.getProvinceById(toPid);
    // ANY LAND YOU HOLD. "Moving defence corporation could be anywhere where
    // the land is available" -- so the rule is ownership, not adjacency: this
    // is a thing that gets packed up and driven, and the map has no notion of
    // how long that takes.
    if (!dst || dst->countryId != countryId) return false;
    if (odmon::spec(it->second.kind).needsPort && !isProvinceCoastal(toPid)) return false;

    const float cost = odmon::moveCost(it->second.kind, it->second.level);
    auto& all = m_countries.getAll();
    auto cit = all.find(countryId);
    if (cit == all.end() || cit->second.treasury < cost) return false;
    cit->second.treasury -= cost;

    odmon::Holding moved = it->second;
    moved.provinceId = toPid;
    m_monuments.erase(it);
    m_monuments[toPid] = moved;
    rebuildMonumentEffects();
    return true;
}

// ── A move, as an order ─────────────────────────────────────────────────────

const Game::MonumentMove* Game::monumentMoveFrom(int fromPid) const {
    for (const MonumentMove& m : m_pendingMonumentMoves) if (m.from == fromPid) return &m;
    return nullptr;
}

std::string Game::monumentMoveProblem(int countryId, int fromPid, int toPid, bool money) const {
    const auto it = m_monuments.find(fromPid);
    if (it == m_monuments.end() || monumentOwnerOf(fromPid) != countryId) return kMonumentRefusals[R_GONE];
    const odmon::Holding& h = it->second;
    if (!odmon::spec(h.kind).movable) return kMonumentRefusals[R_FIXED];
    if (fromPid == toPid) return kMonumentRefusals[R_HERE];
    const Province* dst = m_provinces.getProvinceById(toPid);
    if (!dst) return kMonumentRefusals[R_PROVINCE];
    if (dst->countryId != countryId) return kMonumentRefusals[R_NOT_YOURS];
    if (m_monuments.count(toPid)) return kMonumentRefusals[R_TAKEN];
    for (const MonumentMove& m : m_pendingMonumentMoves)
        if (m.to == toPid && m.from != fromPid) return kMonumentRefusals[R_COMING];
    if (odmon::spec(h.kind).needsPort && !isProvinceCoastal(toPid)) return kMonumentRefusals[R_COAST];
    if (money) {
        const Country* c = m_countries.getCountry(countryId);
        const MonumentMove* was = monumentMoveFrom(fromPid);   // given back first
        if (!c || c->treasury + (was ? was->paid : 0) < odmon::moveCost(h.kind, h.level)) return kMonumentRefusals[R_MONEY];
    }
    return {};
}

bool Game::orderMonumentMove(int countryId, int fromPid, int toPid) {
    if (!monumentMoveProblem(countryId, fromPid, toPid).empty()) return false;
    cancelMonumentMove(countryId, fromPid);
    const odmon::Holding& h = m_monuments.at(fromPid);
    const float cost = odmon::moveCost(h.kind, h.level);
    m_countries.getAll()[countryId].treasury -= cost;
    m_pendingMonumentMoves.push_back({countryId, fromPid, toPid, cost});
    return true;
}

bool Game::cancelMonumentMove(int countryId, int fromPid) {
    for (auto it = m_pendingMonumentMoves.begin(); it != m_pendingMonumentMoves.end(); ++it) {
        if (it->from != fromPid || it->countryId != countryId) continue;
        if (auto c = m_countries.getAll().find(countryId); c != m_countries.getAll().end()) c->second.treasury += it->paid;
        m_pendingMonumentMoves.erase(it);
        return true;
    }
    return false;
}

void Game::resolveMonumentMoves(int countryId) {
    std::vector<MonumentMove> mine;
    for (const MonumentMove& m : m_pendingMonumentMoves) if (m.countryId == countryId) mine.push_back(m);
    if (mine.empty()) return;
    m_pendingMonumentMoves.erase(std::remove_if(m_pendingMonumentMoves.begin(), m_pendingMonumentMoves.end(),
                                                [&](const MonumentMove& m) { return m.countryId == countryId; }),
                                 m_pendingMonumentMoves.end());
    const bool tell = countryId == m_playerCountryId && !m_headless;
    for (const MonumentMove& m : mine) {
        // Asked again: either end may have been lost, or built on, since.
        const std::string why = monumentMoveProblem(countryId, m.from, m.to, false);
        const auto it = m_monuments.find(m.from);
        const bool ours = it != m_monuments.end() && monumentOwnerOf(m.from) == countryId;
        const std::string name = ours && tell ? std::string(T(odmon::kindName(it->second.kind))) : std::string();
        if (why.empty()) {
            odmon::Holding h = it->second;
            h.provinceId = m.to;
            m_monuments.erase(it);
            m_monuments[m.to] = h;
            rebuildMonumentEffects();
            if (countryId == m_playerCountryId) achNote("monuments_moved");
            const Province* p = m_provinces.getProvinceById(m.to);
            if (tell) addNotification(p && !p->name.empty()
                                          ? std::string(TextFormat(T("%s has moved to %s."), name.c_str(), od::i18n::properName(p->name).c_str()))
                                          : std::string(TextFormat(T("%s has moved."), name.c_str())),
                                      Color{150, 200, 230, 255});
        } else if (ours) {
            // It never left, so it is not charged for. One lost with its
            // province took the money with it.
            m_countries.getAll()[countryId].treasury += m.paid;
            if (tell) addNotification(TextFormat(T("%s could not be moved"), name.c_str()), Color{220, 170, 90, 255});
        }
    }
}

bool Game::placeMonument(int pid, int kindIndex, int level, std::string& whyNot) {
    whyNot.clear();
    if (kindIndex < 0 || kindIndex >= odmon::kKindCount) { whyNot = "no such monument"; return false; }
    const odmon::Kind kind = (odmon::Kind)kindIndex;
    const Province* p = m_provinces.getProvinceById(pid);
    if (!p) { whyNot = "no such province"; return false; }
    if (p->countryId <= 0 || p->countryId >= REBEL_CID_MIN) {
        whyNot = "nobody holds that province";
        return false;
    }
    // The placement half of canBuildMonument and nothing of its purse: one per
    // province is guaranteed by replacing, and the coast is a fact about the
    // ground that no scenario can wish away.
    if (odmon::spec(kind).needsPort && !isProvinceCoastal(pid)) {
        whyNot = "it has to stand on the coast";
        return false;
    }
    odmon::Holding h;
    h.provinceId = pid;
    h.kind = kind;
    h.level = std::clamp(level, 1, odmon::spec(kind).maxLevel);
    h.active = true;
    m_monuments[pid] = h;
    rebuildMonumentEffects();
    return true;
}

bool Game::clearMonument(int pid) {
    if (!m_monuments.erase(pid)) return false;
    rebuildMonumentEffects();
    return true;
}

bool Game::destroyMonumentByOrdnance(int pid) {
    auto it = m_monuments.find(pid);
    if (it == m_monuments.end()) return false;
    // Only the fragile ones, which are exactly the movable ones: the trade
    // they make is that they go where they are needed and do not survive being
    // found. Everything else is rubble that still works.
    if (!odmon::spec(it->second.kind).fragile) return false;
    m_monuments.erase(it);
    rebuildMonumentEffects();
    return true;
}

// No save held a monument from the day they were added until this was written:
// the half that writes them stood in the loader. So a world is asked.
void Game::auditMonumentMoves() {
    auto keepMon = m_monuments;
    auto keepMoves = m_pendingMonumentMoves;
    bool ok = false;
    std::string what = "no country with three provinces";
    for (auto& [cid, c] : m_countries.getAll()) {
        const std::vector<int> land = provincesOf(cid);
        if (cid <= 0 || cid >= REBEL_CID_MIN || cid == UNC_CID || cid == BLC_CID || land.size() < 3) continue;
        const double cash = c.treasury;
        m_monuments.clear();
        m_pendingMonumentMoves.clear();
        c.treasury = 10000;
        const int a = land[0], b = land[1];
        m_monuments[a] = {a, odmon::Kind::DefenceCorporation, 2, true};
        m_monuments[land[2]] = {land[2], odmon::Kind::University, 1, false};
        const float cost = odmon::moveCost(odmon::Kind::DefenceCorporation, 2);
        auto step = [&](bool good, const char* name) { if (ok && !good) { ok = false; what = name; } };
        ok = true;
        what = "ok";
        step(!orderMonumentMove(cid, land[2], b), "a university was moved");
        step(orderMonumentMove(cid, a, b) && std::fabs(c.treasury - (10000 - cost)) < 0.01, "the order was refused or not charged");
        step(cancelMonumentMove(cid, a) && std::fabs(c.treasury - 10000) < 0.01, "cancelling did not give the money back");
        step(orderMonumentMove(cid, a, b), "it could not be ordered again");
        const nlohmann::json saved = nlohmann::json::parse(saveStateJson(), nullptr, false);
        m_monuments.clear();
        m_pendingMonumentMoves.clear();
        if (saved.is_object()) loadMonumentsJson(saved);
        step(m_monuments.size() == 2 && m_monuments.count(a) && m_monuments[a].level == 2 && !m_monuments[land[2]].active, "the save lost the monuments");
        step(m_pendingMonumentMoves.size() == 1, "the save lost the order");
        resolveMonumentMoves(cid);
        step(m_monuments.count(b) && !m_monuments.count(a) && m_pendingMonumentMoves.empty(), "the turn did not carry it out");
        c.treasury = cash;
        break;
    }
    m_monuments = std::move(keepMon);
    m_pendingMonumentMoves = std::move(keepMoves);
    rebuildMonumentEffects();
    printf("[MONAUDIT] %s\n", what.c_str());
}

// ── What the map feels ──────────────────────────────────────────────────────

void Game::rebuildMonumentEffects() {
    m_monumentEffects.clear();
    if (m_monuments.empty()) return;

    // Grouped by country and kind, because the harmonic decay is per country
    // per kind: a country's second university is worth half, and somebody
    // else's university is not its business.
    std::unordered_map<int, std::array<std::vector<odmon::Holding>, odmon::kKindCount>> byKind;
    for (const auto& [pid, h] : m_monuments) {
        if (!h.active) continue;
        const int cid = monumentOwnerOf(pid);
        if (cid <= 0) continue;
        byKind[cid][(int)h.kind].push_back(h);
    }

    for (auto& [cid, kinds] : byKind) {
        // The country's population, once, for the share every effect scales on.
        long long countryPop = 0;
        for (int pid : provincesOf(cid)) {
            if (pid > 0 && (size_t)pid < m_provincePopArray.size())
                countryPop += m_provincePopArray[pid];
        }
        MonumentEffects& out = m_monumentEffects[cid];

        for (int k = 0; k < odmon::kKindCount; ++k) {
            std::vector<odmon::Holding>& list = kinds[k];
            if (list.empty()) continue;
            const odmon::Kind kind = (odmon::Kind)k;

            // RANKED BY WHAT EACH IS WORTH, largest first, so the decay takes
            // the small ones down rather than whichever the map listed first.
            auto worth = [&](const odmon::Holding& h) {
                long long pop = 0;
                if (h.provinceId > 0 && (size_t)h.provinceId < m_provincePopArray.size())
                    pop = m_provincePopArray[h.provinceId];
                const float share = countryPop > 0 ? (float)((double)pop / (double)countryPop) : 0.0f;
                return odmon::scaledEffect(kind, share, h.level);
            };
            std::sort(list.begin(), list.end(),
                      [&](const odmon::Holding& a, const odmon::Holding& b) {
                          const float wa = worth(a), wb = worth(b);
                          if (wa != wb) return wa > wb;
                          return a.provinceId < b.provinceId;   // total, so replays agree
                      });

            for (size_t i = 0; i < list.size(); ++i) {
                const odmon::Holding& h = list[i];
                const int rank = (int)i + 1;
                const float e = worth(h) / (float)rank;
                out.national[k] += e;

                // And where it is felt. A radius of 0 means the province it
                // stands in; the effect still lands there for the kinds whose
                // reach is national, which costs one map entry and saves every
                // caller a special case.
                const int r = odmon::radius(kind, h.level);
                for (int pid : provincesWithin(h.provinceId, r)) out.byProvince[k][pid] += e;
            }
        }
    }
}

std::vector<int> Game::provincesWithin(int pid, int steps) const {
    std::vector<int> out{pid};
    if (steps <= 0) return out;
    // Breadth first over the adjacency the loader already built. Bounded by
    // `steps`, which is at most a handful, so this is a few hundred provinces
    // in the worst case and not a walk of the map.
    std::unordered_map<int, int> seen{{pid, 0}};
    std::queue<int> q;
    q.push(pid);
    while (!q.empty()) {
        const int cur = q.front();
        q.pop();
        const int d = seen[cur];
        if (d >= steps) continue;
        auto nit = m_provinceNeighbors.find(cur);
        if (nit == m_provinceNeighbors.end()) continue;
        for (int nb : nit->second) {
            if (seen.count(nb)) continue;
            seen[nb] = d + 1;
            out.push_back(nb);
            q.push(nb);
        }
    }
    return out;
}

// ── The silo, which is the one measured in kilometres ───────────────────────

float Game::provinceDistanceKm(int a, int b) const {
    auto ca = m_provinceCenters.find(a), cb = m_provinceCenters.find(b);
    if (ca == m_provinceCenters.end() || cb == m_provinceCenters.end()) return 1e9f;
    float lon1 = 0, lat1 = 0, lon2 = 0, lat2 = 0;
    m_landSea.pixelToLonLat((int)ca->second.x, (int)ca->second.y, lon1, lat1);
    m_landSea.pixelToLonLat((int)cb->second.x, (int)cb->second.y, lon2, lat2);
    // Haversine. OVER THE SPHERE, not across the picture: the map is a
    // rectangle and two provinces either side of the date line are next to
    // each other on the planet and a world apart on the image. "it should
    // account for it being a round planet" is the requirement, and this is it.
    constexpr float kR = 6371.0f;                 // mean Earth radius, km
    constexpr float kDeg = 3.14159265358979f / 180.0f;
    const float dLat = (lat2 - lat1) * kDeg;
    const float dLon = (lon2 - lon1) * kDeg;
    const float s1 = std::sin(dLat * 0.5f), s2 = std::sin(dLon * 0.5f);
    const float h = s1 * s1 + std::cos(lat1 * kDeg) * std::cos(lat2 * kDeg) * s2 * s2;
    return 2.0f * kR * std::asin(std::min(1.0f, std::sqrt(std::max(0.0f, h))));
}

bool Game::artilleryCanReach(int fromPid, int toPid) const {
    if (fromPid <= 0 || toPid <= 0 || fromPid == toPid) return false;
    // The ordinary rule: a gun shoots over the border it is standing on.
    auto nIt = m_provinceNeighbors.find(fromPid);
    if (nIt != m_provinceNeighbors.end() &&
        std::find(nIt->second.begin(), nIt->second.end(), toPid) != nIt->second.end())
        return true;
    // ── AND THE SILO ──
    //
    // A silo in THIS province, switched on, fires anything its owner has
    // researched as far as its level allows. Level 3's range is longer than
    // half the planet's circumference, so at the top it reaches anywhere -- and
    // the distance is a great circle, so the date line is not a wall.
    if (monumentKindAt(fromPid) != (int)odmon::Kind::MissileSilo) return false;
    if (!monumentActiveAt(fromPid)) return false;
    return provinceDistanceKm(fromPid, toPid) <= odmon::siloRangeKm(monumentLevelAt(fromPid));
}

// ── What the monuments do at the start of a country's turn ──────────────────
//
// The effects that are a CHANGE rather than a multiplier live here: a
// multiplier is applied wherever the number is read, and a change has to
// happen once, in a known order, on a known turn.
void Game::processMonumentTurn(int countryId) {
    resolveMonumentMoves(countryId);
    if (countryId <= 0 || m_monuments.empty()) return;

    // ── ADMIRALTY YARD ──
    //
    // Repairs what is in range, every turn. The range is province steps from
    // the yard, and a ship is "in range" if the province nearest it is -- which
    // is the same question the port code already answers, so the ships are
    // matched to provinces by their anchor rather than by a second distance
    // rule of this file's own.
    const float yard = monumentEffect(countryId, (int)odmon::Kind::AdmiraltyYard);
    if (yard > 0.0f) {
        std::unordered_set<int> inRange;
        for (const auto& [pid, h] : m_monuments) {
            if (h.kind != odmon::Kind::AdmiraltyYard || !h.active) continue;
            if (monumentOwnerOf(pid) != countryId) continue;
            for (int p : provincesWithin(pid, odmon::radius(h.kind, h.level)))
                inRange.insert(p);
        }
        if (!inRange.empty()) {
            // Up to a fifth of a hull a turn at the top, which is a ship back
            // in the line in five turns rather than a ship replaced.
            const int heal = std::max(1, (int)(yard * 40.0f));
            for (NavyShip& ship : m_ships) {
                if (ship.countryId != countryId || ship.health >= 100) continue;
                int px = 0, py = 0;
                m_landSea.lonLatToPixel((float)ship.lon, (float)ship.lat, px, py);
                const Province* p = m_provinces.getProvince(px, py);
                // A ship at sea has no province under it; the nearest port
                // province it is sitting off does, which is what being in a
                // yard's reach means.
                if (!p || !inRange.count(p->id)) continue;
                ship.health = std::min(100, ship.health + heal);
            }
        }
    }
}

float Game::monumentEffect(int countryId, int kindIndex) const {
    if (kindIndex < 0 || kindIndex >= odmon::kKindCount) return 0.0f;
    auto it = m_monumentEffects.find(countryId);
    return it == m_monumentEffects.end() ? 0.0f : it->second.national[kindIndex];
}

float Game::monumentEffectAt(int countryId, int pid, int kindIndex) const {
    if (kindIndex < 0 || kindIndex >= odmon::kKindCount) return 0.0f;
    auto it = m_monumentEffects.find(countryId);
    if (it == m_monumentEffects.end()) return 0.0f;
    const auto& m = it->second.byProvince[kindIndex];
    auto pit = m.find(pid);
    return pit == m.end() ? 0.0f : pit->second;
}
