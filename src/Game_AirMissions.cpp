// Air missions: planning, routing, resolution, and what the map shows of them.
// The rules are src/AirMissions.h; this file walks the world and applies them.
//
// ── EXACTLY NOTHING WITHOUT A MISSION ──
//
// resolveAirMissions returns at once when no mission exists, and the RNG is
// drawn only for a crossing that can lose aircraft, a bomb that can hit and a
// strike that can land -- so a world in which nobody flies resolves the same
// turn, with the same dice, as it did before air missions existed.
//
// ── THE ORDER OF A TURN ──
//
// Patrols are placed first, all of them, so a strike meets every patrol over
// its route whichever was ordered first. Then strikes fly, by mission id --
// the order they were ordered in, the same on every machine. Each strike is
// shot at province by province on the way OUT; whatever arrives delivers its
// load; the survivors are home for next turn.

#include "Game.h"
#include "util/OdEnv.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>

#include "AirMissions.h"
#include "GameInternals.h"
#include "Sheet.h"
#include "Palette.h"
#include "ai/AISystem.h"
#include "i18n/Locale.h"
#include "i18n/Text.h"
#include "json.hpp"

#include <algorithm>
#include <cmath>

namespace {
// Expected losses as a colour: Good up to 10%, blending through Warning to Bad
// at 50%. From odPalette, so every colourblind palette applies.
Color lossColour(float loss, unsigned char alpha) {
    auto mix = [](Color a, Color b, float t) {
        return Color{(unsigned char)(a.r + (b.r - a.r) * t), (unsigned char)(a.g + (b.g - a.g) * t),
                     (unsigned char)(a.b + (b.b - a.b) * t), 255};
    };
    const Color good = odPalette::of(odPalette::Role::Good);
    const Color warn = odPalette::of(odPalette::Role::Warning);
    const Color bad  = odPalette::of(odPalette::Role::Bad);
    const float t = std::clamp((loss - 0.1f) / 0.4f, 0.0f, 1.0f);
    Color c = t < 0.5f ? mix(good, warn, t * 2.0f) : mix(warn, bad, (t - 0.5f) * 2.0f);
    c.a = alpha;
    return c;
}
}  // namespace

// ── GEOMETRY ────────────────────────────────────────────────────────────────

bool Game::provinceLonLat(int pid, float& lon, float& lat) const {
    auto it = m_provinceCenters.find(pid);
    if (it == m_provinceCenters.end()) return false;
    m_landSea.pixelToLonLat((int)it->second.x, (int)it->second.y, lon, lat);
    return true;
}

std::vector<int> Game::routeProvinces(Vector2 from, Vector2 to) const {
    // Sampled along the straight line on the map, about one sample every
    // four pixels: finer than any province is wide, so none is skipped, and
    // bounded so a route across the world is still a few hundred reads.
    std::vector<int> out;
    const int W = m_provinces.getWidth(), H = m_provinces.getHeight();
    if (W <= 0 || H <= 0 || !m_provinces.hasPixels()) return out;
    // The map is a cylinder: go the short way round.
    float dx = to.x - from.x;
    if (dx > W / 2.0f) dx -= (float)W;
    else if (dx < -W / 2.0f) dx += (float)W;
    const float dy = to.y - from.y;
    const int n = std::clamp((int)(std::sqrt(dx * dx + dy * dy) / 4.0f), 1, 600);
    for (int i = 0; i <= n; ++i) {
        const float t = (float)i / (float)n;
        int x = (int)std::floor(from.x + dx * t);
        const int y = std::clamp((int)std::floor(from.y + dy * t), 0, H - 1);
        x = ((x % W) + W) % W;
        const int pid = m_provinces.idAt(x, y);
        if (pid > 0 && (out.empty() || out.back() != pid) &&
            std::find(out.begin(), out.end(), pid) == out.end())
            out.push_back(pid);
    }
    return out;
}

Vector2 Game::missionTargetPoint(const odair::Mission& m) const {
    if (m.type == odair::M_SHIP_STRIKE) {
        int px = 0, py = 0;
        m_landSea.lonLatToPixel(m.shipLon, m.shipLat, px, py);
        return {(float)px, (float)py};
    }
    auto it = m_provinceCenters.find(m.targetPid);
    return it == m_provinceCenters.end() ? Vector2{0, 0} : it->second;
}

float Game::missionDistanceKm(const odair::Mission& m) const {
    float lo1, la1;
    if (!provinceLonLat(m.basePid, lo1, la1)) return 1e9f;
    if (m.type == odair::M_SHIP_STRIKE) return odair::greatCircleKm(lo1, la1, m.shipLon, m.shipLat);
    float lo2, la2;
    if (!provinceLonLat(m.targetPid, lo2, la2)) return 1e9f;
    return odair::greatCircleKm(lo1, la1, lo2, la2);
}

// ── WHO HAS WHAT ────────────────────────────────────────────────────────────

int Game::aircraftAvailable(int pid, int countryId, int designId, int exceptMission) const {
    int n = 0;
    if (auto it = m_provinceAircraft.find(pid); it != m_provinceAircraft.end())
        for (const odair::Squadron& s : it->second)
            if (s.countryId == countryId && s.designId == designId) n += s.count;
    for (const odair::Mission& m : m_airMissions) {
        if (m.basePid != pid || m.countryId != countryId || m.id == exceptMission) continue;
        for (const odair::Flight& f : m.flights) if (f.designId == designId) n -= f.count;
    }
    return std::max(0, n);
}

odair::PackageStats Game::missionPackage(const odair::Mission& m) const {
    return odair::packageStats(m.flights, [&](int id) { return airDesign(m.countryId, id); });
}

// ── NEXT DOOR IS ALWAYS IN REACH ──
//
// Range is measured centre to centre, and a province is often several hundred
// kilometres across: a short-legged bomber on the border of a large province
// was told the province beside it was "Out of range" (a 1.4.0b report). An
// airfield's own neighbours are always reachable, so the first plane a player
// builds can always fly over the front line it was built behind.
bool Game::airReaches(int basePid, int targetPid, float km, float range, bool patrol) const {
    if (targetPid == basePid) return true;
    if (auto it = m_provinceNeighbors.find(basePid); it != m_provinceNeighbors.end())
        for (int n : it->second) if (n == targetPid) return true;
    return patrol ? km <= range * 0.5f : odair::strikeInReach(km, range);
}

std::string Game::missionProblem(const odair::Mission& m) const {
    if (m.type >= odair::M_TYPE_COUNT) return "Unknown mission";
    const Province* base = m_provinces.getProvinceById(m.basePid);
    const odair::Structure* st = airStructureAt(m.basePid);
    if (!base || base->countryId != m.countryId || !st || st->kind != odair::AIRFIELD) return "Not your airfield";
    if (!odair::usable(*st)) return "The airfield is out of service";
    if (m.flights.empty()) return "No aircraft in the package";
    for (const odair::Flight& f : m.flights) {
        if (f.count <= 0 || !airDesign(m.countryId, f.designId)) return "No aircraft in the package";
        if (f.count > aircraftAvailable(m.basePid, m.countryId, f.designId, m.id)) return "Not that many aircraft free there";
    }
    const odair::PackageStats p = missionPackage(m);
    if (std::string why = odair::packageProblem(m.type, p); !why.empty()) return why;

    const float km = missionDistanceKm(m);
    if (m.type == odair::M_PATROL) {
        const Province* t = m_provinces.getProvinceById(m.targetPid);
        if (!t) return "Pick a province to patrol over";
        if (t->countryId != m.countryId && !alliedCids(t->countryId, m.countryId))
            return "Patrol over your own or an ally's ground";
        if (!airReaches(m.basePid, m.targetPid, km, p.range, true)) return "Out of range";
        return "";
    }
    if (m.type == odair::M_SHIP_STRIKE ? !odair::strikeInReach(km, p.range)
                                       : !airReaches(m.basePid, m.targetPid, km, p.range, false))
        return "Out of range";
    if (m.type == odair::M_SHIP_STRIKE) {
        if (shipNearForStrike(m) < 0) return "No enemy ship there";
        return "";
    }
    const Province* t = m_provinces.getProvinceById(m.targetPid);
    if (!t || t->id <= 0) return "Pick a target";
    if (t->countryId == m.countryId || !atWarCids(m.countryId, t->countryId)) return "Only at war";
    if (m.type == odair::M_PARADROP && !mayEnterProvince(m.countryId, m.targetPid)) return "Cannot land there";
    if (m.type == odair::M_PARADROP && paratroopersAt(m.basePid, m.countryId) <= 0)
        return "No paratroopers at this airfield";
    if (m.type == odair::M_MONUMENT && !m_monuments.count(m.targetPid)) return "No monument there";
    return "";
}

int Game::shipNearForStrike(const odair::Mission& m) const {
    int best = -1;
    float bestD = odair::kShipSearchDeg * odair::kShipSearchDeg;
    for (size_t i = 0; i < m_ships.size(); ++i) {
        const NavyShip& s = m_ships[i];
        if (s.health <= 0 || s.countryId <= 0 || s.countryId == UNC_CID) continue;
        if (s.countryId == m.countryId || !atWarCids(m.countryId, s.countryId)) continue;
        const float dx = (float)s.lon - m.shipLon, dy = (float)s.lat - m.shipLat;
        const float d = dx * dx + dy * dy;
        if (d <= bestD) { bestD = d; best = (int)i; }
    }
    return best;
}

bool Game::queueAirMission(odair::Mission m) {
    if (!prepareAirMission(m)) return false;
    addAirMission(m);
    return true;
}

bool Game::prepareAirMission(odair::Mission& m) {
    m.id = 0;
    // Merge flights of one design, drop empty ones: the package is a set.
    std::vector<odair::Flight> fl;
    for (const odair::Flight& f : m.flights) {
        if (f.count <= 0) continue;
        auto it = std::find_if(fl.begin(), fl.end(), [&](const odair::Flight& x) { return x.designId == f.designId; });
        if (it == fl.end()) fl.push_back(f); else it->count += f.count;
    }
    m.flights = fl;
    if (!missionProblem(m).empty()) return false;
    m.id = m_nextAirMissionId++;
    return true;
}

void Game::addAirMission(const odair::Mission& m) {
    m_airMissions.push_back(m);
    if (m.countryId == m_playerCountryId && mpIsClient()) {
        MpAirOp op;
        op.op = "mission";
        op.mission = m;
        op.order = m.id;
        m_mpAirOps.push_back(op);
    }
}

bool Game::cancelAirMission(int countryId, int missionId) {
    auto it = std::find_if(m_airMissions.begin(), m_airMissions.end(), [&](const odair::Mission& m) {
        return m.id == missionId && m.countryId == countryId;
    });
    if (it == m_airMissions.end()) return false;
    m_airMissions.erase(it);
    if (countryId == m_playerCountryId && mpIsClient()) {
        auto mine = std::find_if(m_mpAirOps.begin(), m_mpAirOps.end(), [&](const MpAirOp& op) {
            return op.op == "mission" && op.order == missionId;
        });
        if (mine != m_mpAirOps.end()) {
            m_mpAirOps.erase(mine);
        } else {
            MpAirOp op;
            op.op = "cancel_mission";
            op.id = missionId;
            m_mpAirOps.push_back(op);
        }
    }
    return true;
}

// ── WHAT A ROUTE COSTS ──────────────────────────────────────────────────────

std::vector<int> Game::patrolCover(const odair::Mission& m) const {
    std::vector<int> out;
    const odair::PackageStats p = missionPackage(m);
    const float r = odair::patrolRadiusKm(p.range);
    float lo, la;
    if (!provinceLonLat(m.targetPid, lo, la)) return out;
    // Bounded by graph steps first, then measured: walking every province in
    // the world per patrol per turn would be the cost of this rule.
    for (int q : provincesWithin(m.targetPid, 8)) {
        float lo2, la2;
        if (provinceLonLat(q, lo2, la2) && odair::greatCircleKm(lo, la, lo2, la2) <= r) out.push_back(q);
    }
    return out;
}

float Game::crossingLoss(int attackerCid, int pid, const odair::PackageStats& p, bool seenOnly,
                         const std::unordered_map<int, std::vector<int>>* patrolsOver,
                         std::vector<std::pair<int, float>>* patrolHits) const {
    const Province* pr = m_provinces.getProvinceById(pid);
    if (!pr) return 0.0f;
    const int owner = pr->countryId;
    float loss = 0.0f;
    // WHOSE sight. fogHides() answers for the local player, which was right
    // for the planning window and wrong for the AI's air brain asking the
    // same question about its own strike -- it would have planned around the
    // HUMAN's view of the map. The attacker's own eyes, for whoever asks.
    auto unseen = [&](int q) {
        return seenOnly && m_fogOfWar && fogCountry(attackerCid) && !provinceVisibleTo(attackerCid, q);
    };
    const bool hidden = unseen(pid);
    // Ground fire: only over a country we are at war with, and only what the
    // planner can see when the planner is asking.
    if (owner > 0 && owner != attackerCid && atWarCids(attackerCid, owner) && !hidden) {
        float shield = monumentEffectAt(owner, pid, (int)odmon::Kind::AirDefence);
        if (!m_provinceAir.empty()) shield = odair::combineShield(shield, aaShieldAt(owner, pid));
        if (shield > 0.0f) loss = odair::combineLoss(loss, odair::groundFireLoss(shield, p.armour));
    }
    // Fighters: every enemy patrol over this province, whoever's ground it is.
    if (patrolsOver) {
        auto it = patrolsOver->find(pid);
        if (it != patrolsOver->end()) {
            float intercept = 0.0f;
            std::vector<int> mine;
            for (int mi : it->second) {
                const odair::Mission& pm = m_airMissions[(size_t)mi];
                if (pm.countryId == attackerCid || !atWarCids(attackerCid, pm.countryId)) continue;
                if (unseen(pm.targetPid)) continue;
                intercept += missionPackage(pm).attack;
                mine.push_back(mi);
            }
            float patrolLoss = 0.0f;
            const float d = odair::dogfightLoss(intercept, p.attack, p.armour, patrolLoss);
            if (d > 0.0f) loss = odair::combineLoss(loss, d);
            if (patrolHits && patrolLoss > 0.0f)
                for (int mi : mine) patrolHits->push_back({mi, patrolLoss});
        }
    }
    return loss;
}

std::unordered_map<int, std::vector<int>> Game::patrolsByProvince() const {
    std::unordered_map<int, std::vector<int>> out;
    for (size_t i = 0; i < m_airMissions.size(); ++i) {
        if (m_airMissions[i].type != odair::M_PATROL) continue;
        for (int q : patrolCover(m_airMissions[i])) out[q].push_back((int)i);
    }
    return out;
}

float Game::routeLossEstimate(int countryId, int basePid, Vector2 target, const odair::PackageStats& p,
                              const std::unordered_map<int, std::vector<int>>& patrols) const {
    auto bc = m_provinceCenters.find(basePid);
    if (bc == m_provinceCenters.end()) return 0.0f;
    float survive = 1.0f;
    for (int q : routeProvinces(bc->second, target)) {
        if (q == basePid) continue;
        survive *= 1.0f - crossingLoss(countryId, q, p, m_fogOfWar, &patrols, nullptr);
    }
    return 1.0f - survive;
}

// ── THE TURN ────────────────────────────────────────────────────────────────

void Game::removeAircraft(int pid, int countryId, int designId, int n) {
    if (n <= 0) return;
    auto it = m_provinceAircraft.find(pid);
    if (it == m_provinceAircraft.end()) return;
    for (odair::Squadron& s : it->second)
        if (s.countryId == countryId && s.designId == designId) {
            const int k = std::min(n, s.count);
            s.count -= k;
            n -= k;
        }
    auto& v = it->second;
    v.erase(std::remove_if(v.begin(), v.end(), [](const odair::Squadron& s) { return s.count <= 0; }), v.end());
    if (v.empty()) m_provinceAircraft.erase(it);
}

void Game::loseFlights(odair::Mission& m, int lost) {
    if (lost <= 0) return;
    const std::vector<int> per = odair::spreadLosses(m.flights, lost);
    for (size_t i = 0; i < m.flights.size(); ++i) {
        if (per[i] <= 0) continue;
        removeAircraft(m.basePid, m.countryId, m.flights[i].designId, per[i]);
        m.flights[i].count -= per[i];
    }
    m.flights.erase(std::remove_if(m.flights.begin(), m.flights.end(),
                                   [](const odair::Flight& f) { return f.count <= 0; }),
                    m.flights.end());
    m_airLostThisTurn[m.countryId] += lost;
    if (lost > 0 && m.countryId == m_playerCountryId) achNote("aircraft_lost", lost);
}

// Paradrops carried and repulsed, world-wide, printed under OD_ACT_HIST: the
// AI's drops make no report a player sees, and a rule that drops a lot and
// takes nothing is a rule that throws men away.
static std::atomic<long long> s_dropsTaken{0}, s_dropsFailed{0};
static void dumpParadrops() {
    fprintf(stderr, "[PARADROP] carried %lld, repulsed %lld\n", s_dropsTaken.load(), s_dropsFailed.load());
}

void Game::resolveAirMissions() {
    m_airLostThisTurn.clear();
    m_airMissionReports.clear();
    if (m_airMissions.empty()) return;

    // ── WHAT STILL STANDS ──
    //
    // A mission whose airfield was lost, or whose aircraft were lost under
    // it, is clamped to what is there or dropped. Same order every turn.
    {
        std::vector<odair::Mission> keep;
        for (odair::Mission& m : m_airMissions) {
            const Province* bp = m_provinces.getProvinceById(m.basePid);
            const odair::Structure* st = airStructureAt(m.basePid);
            if (!bp || bp->countryId != m.countryId || !st || st->kind != odair::AIRFIELD) continue;
            for (odair::Flight& f : m.flights) {
                int based = 0;
                if (auto it = m_provinceAircraft.find(m.basePid); it != m_provinceAircraft.end())
                    for (const odair::Squadron& s : it->second)
                        if (s.countryId == m.countryId && s.designId == f.designId) based += s.count;
                // Earlier missions from the same field have first call on its aircraft.
                for (const odair::Mission& k : keep)
                    if (k.basePid == m.basePid && k.countryId == m.countryId)
                        for (const odair::Flight& kf : k.flights) if (kf.designId == f.designId) based -= kf.count;
                f.count = std::min(f.count, std::max(0, based));
            }
            m.flights.erase(std::remove_if(m.flights.begin(), m.flights.end(),
                                           [](const odair::Flight& f) { return f.count <= 0; }),
                            m.flights.end());
            if (!m.flights.empty()) keep.push_back(m);
        }
        m_airMissions = std::move(keep);
    }
    if (m_airMissions.empty()) return;

    // ── PATROLS UP ──
    const auto patrols = patrolsByProvince();

    // ── STRIKES OUT ──
    std::vector<int> spent;   // mission ids that flew and are done
    std::sort(m_airMissions.begin(), m_airMissions.end(),
              [](const odair::Mission& a, const odair::Mission& b) { return a.id < b.id; });
    for (size_t mi = 0; mi < m_airMissions.size(); ++mi) {
        odair::Mission& m = m_airMissions[mi];
        if (m.type == odair::M_PATROL) continue;
        spent.push_back(m.id);
        // A target that stopped being one (peace, the province changed hands,
        // the ship sank) is not flown at: the aircraft stay home.
        if (!missionProblem(m).empty()) continue;

        auto bc = m_provinceCenters.find(m.basePid);
        if (bc == m_provinceCenters.end()) continue;
        const Vector2 tp = missionTargetPoint(m);
        // PARATROOPERS BOARD BEFORE TAKE-OFF: as many of those stationed here
        // as the transports hold. They leave the airfield whether or not they
        // land; the ones on a transport that is shot down are lost with it.
        long long boarded = 0;
        int capacityOut = 0;
        if (m.type == odair::M_PARADROP) {
            capacityOut = missionPackage(m).capacity;
            boarded = std::min<long long>(odair::paratroopers(capacityOut), paratroopersAt(m.basePid, m.countryId));
            long long left = boarded;
            if (auto a = m_provinceArmies.find(m.basePid); a != m_provinceArmies.end()) {
                for (ArmyUnit& u : a->second) {
                    if (left <= 0) break;
                    if (u.countryId != m.countryId || u.type != TROOP_PARATROOPER) continue;
                    const long long take = std::min<long long>(left, u.count);
                    u.count -= (int)take;
                    left -= take;
                }
                a->second.erase(std::remove_if(a->second.begin(), a->second.end(),
                                               [](const ArmyUnit& u) { return u.count <= 0; }),
                                a->second.end());
            }
        }
        int lostTotal = 0;
        // For the battle replay (Game_BattleReplay.cpp): what flew, and whether
        // fighters came up as well as the guns. Read, never fed back.
        const int planesOut = missionPackage(m).planes;
        int interceptorsLost = 0;
        bool intercepted = false;
        for (int q : routeProvinces(bc->second, tp)) {
            if (q == m.basePid || m.flights.empty()) continue;
            const odair::PackageStats p = missionPackage(m);
            std::vector<std::pair<int, float>> hits;
            const float loss = crossingLoss(m.countryId, q, p, false, &patrols, &hits);
            if (loss > 0.0f) {
                const int lost = odair::planesLost(p.planes, loss, (float)(simRand() % 1000) / 1000.0f);
                loseFlights(m, lost);
                lostTotal += lost;
            }
            // The patrol that fought it pays too.
            for (const auto& [pmi, frac] : hits) {
                odair::Mission& pm = m_airMissions[(size_t)pmi];
                const int n = missionPackage(pm).planes;
                const int pl = odair::planesLost(n, frac, (float)(simRand() % 1000) / 1000.0f);
                loseFlights(pm, pl);
                interceptorsLost += pl;
                intercepted = true;
            }
        }
        if (m.flights.empty()) {
            if (m.countryId == m_playerCountryId)
                m_airMissionReports.push_back(TextFormat(T("%s: every aircraft was lost on the way."),
                                                         T(odair::missionName(m.type))));
            continue;
        }

        // ── OVER THE TARGET ──
        const odair::PackageStats p = missionPackage(m);
        // The replay's record of the raid, filled in as the load lands.
        NotableBattle raid;
        const bool raidRec = replayWanted() && m.type != odair::M_PARADROP;
        if (raidRec) {
            raid.kind = NotableBattle::AIR;
            raid.turn = m_turnNumber;
            raid.provinceId = m.targetPid;
            raid.attackerCid = m.countryId;
            if (const Province* tp0 = m_provinces.getProvinceById(m.targetPid)) raid.defenderCid = tp0->countryId;
            raid.origin = bc->second;
            raid.hasOrigin = true;
            raid.target = tp;
            raid.airMission = (int)m.type;
            raid.planesOut = planesOut;
            raid.planesLost = lostTotal;
            raid.interceptorsLost = interceptorsLost;
            raid.intercepted = intercepted;
            raid.tonnes = p.bombload * p.reliability;
            raid.airResult = 1;
            // Close is the raid that lost about as many as came through.
            raid.atkPower = planesOut - lostTotal;
            raid.defPower = lostTotal;
        }
        const float tonnes = p.bombload * p.reliability;
        const Province* tgt = m_provinces.getProvinceById(m.targetPid);
        const std::string where = tgt && !tgt->name.empty() ? od::i18n::properName(tgt->name)
                                  : std::string(TextFormat(T("province %d"), m.targetPid));
        std::string done;
        switch (m.type) {
            case odair::M_BOMB: {
                const odair::BombEffect e = odair::bombEffect(tonnes);
                long long killed = 0;
                if (auto a = m_provinceArmies.find(m.targetPid); a != m_provinceArmies.end())
                    for (ArmyUnit& u : a->second) {
                        if (u.countryId == m.countryId || !atWarCids(m.countryId, u.countryId)) continue;
                        const int k = (int)(u.count * e.troopKillPct / 100.0f);
                        u.count = std::max(0, u.count - k);
                        killed += k;
                    }
                if (auto pp = m_provincePopulations.find(m.targetPid); pp != m_provincePopulations.end())
                    pp->second = std::max(0LL, pp->second - (long long)(pp->second * e.popKillPct / 100.0f));
                if (auto ind = m_provinceIndustry.find(m.targetPid); ind != m_provinceIndustry.end()) {
                    if (ind->second.level > 0 && (float)(simRand() % 1000) / 1000.0f < e.industryHitChance) {
                        const int was = ind->second.level;
                        ind->second.level = was - 1;
                        ind->second.income *= (float)(was - 1) / (float)was;
                    }
                    if (ind->second.fortification > 0 && (float)(simRand() % 1000) / 1000.0f < e.fortHitChance)
                        ind->second.fortification -= 1;
                }
                if (auto ab = m_provinceAir.find(m.targetPid); ab != m_provinceAir.end() && ab->second.kind != odair::NONE)
                    ab->second.damage = odair::clampDamage(ab->second.damage + e.airfieldDamage);
                if (auto pk = m_provinceAircraft.find(m.targetPid); pk != m_provinceAircraft.end()) {
                    for (odair::Squadron& s : pk->second)
                        s.count -= (int)(s.count * e.parkedLossPct / 100.0f);
                }
                done = TextFormat(T("Bombed %s: %.1f t dropped, %lld troops killed."), where.c_str(), tonnes, killed);
                raid.troopsKilled = killed;
                if (m.countryId == m_playerCountryId) achNote("air_bombings");
                break;
            }
            case odair::M_PARADROP: {
                // Those on the transports that got through.
                const long long men = capacityOut > 0 ? boarded * p.capacity / capacityOut : 0;
                ForceComposition drop, survivors;
                drop.add(TROOP_PARATROOPER, men);
                if (replayWanted()) m_replayAssaultCtx = {true, NotableBattle::PARADROP, bc->second, std::string()};
                m_assaultFromAir = true;
                const bool took = men > 0 && resolveAssault(m.countryId, m.targetPid, drop, survivors);
                m_assaultFromAir = false;
                m_replayAssaultCtx = ReplayAssaultContext{};
                if (took && m.countryId == m_playerCountryId) achNote("paradrop_captures");
                static const bool reg = OD_ENV("OD_ACT_HIST") ? (atexit(&dumpParadrops), true) : false;
                (void)reg;
                ++(took ? s_dropsTaken : s_dropsFailed);
                done = took ? TextFormat(T("Paratroopers took %s."), where.c_str())
                            : TextFormat(T("Paratroopers landed on %s and failed."), where.c_str());
                break;
            }
            case odair::M_SHIP_STRIKE: {
                const int si = shipNearForStrike(m);
                if (si < 0) { done = T("The ship was not found."); break; }
                NavyShip& s = m_ships[(size_t)si];
                raid.defenderCid = s.countryId;   // before a sinking makes it nobody's
                raid.shipType = s.type;
                raid.airResult = 2;
                const int dmg = (int)(odair::shipDamage(p.antiShip, p.bombload) * p.reliability);
                s.health = std::max(0, s.health - dmg);   // saved as one byte; -6 read back as 250
                if (s.health <= 0) {
                    m_navSinkings++;
                    if (s.crew > 0) { m_navTransportsSunk++; m_navCrewDrowned += s.crew; }
                    if (m_ai) m_ai->noteShipSunk(m.countryId, s.countryId, s.crew);
                    s.countryId = UNC_CID;
                    s.crew = 0;
                    done = TextFormat(T("Sank a %s."), s.type.c_str());
                    raid.airResult = 3;
                    if (m.countryId == m_playerCountryId) achNote("air_ships_sunk");
                } else {
                    done = TextFormat(T("Hit a %s for %d damage."), s.type.c_str(), dmg);
                }
                break;
            }
            case odair::M_MONUMENT: {
                auto mon = m_monuments.find(m.targetPid);
                if (mon == m_monuments.end()) break;
                if ((float)(simRand() % 1000) / 1000.0f < odair::monumentHitChance(tonnes)) {
                    if (destroyMonumentByOrdnance(m.targetPid)) {
                        done = TextFormat(T("Destroyed the monument at %s."), where.c_str());
                        if (m.countryId == m_playerCountryId) achNote("monuments_bombed");
                    } else if (mon->second.level > 1) {
                        mon->second.level -= 1;
                        rebuildMonumentEffects();
                        done = TextFormat(T("Damaged the monument at %s."), where.c_str());
                    } else {
                        done = TextFormat(T("Hit the monument at %s; it still stands."), where.c_str());
                    }
                } else {
                    done = TextFormat(T("Missed the monument at %s."), where.c_str());
                }
                break;
            }
            default: break;
        }
        if (raidRec && lostTotal > 0) recordFight(raid);
        if (m.countryId == m_playerCountryId && !done.empty()) {
            if (lostTotal > 0) done += TextFormat(T(" %d aircraft lost."), lostTotal);
            m_airMissionReports.push_back(done);
        }
    }

    // Parked aircraft a bomb found, and anything left empty.
    for (auto it = m_provinceAircraft.begin(); it != m_provinceAircraft.end();) {
        auto& v = it->second;
        v.erase(std::remove_if(v.begin(), v.end(), [](const odair::Squadron& s) { return s.count <= 0; }), v.end());
        if (v.empty()) it = m_provinceAircraft.erase(it); else ++it;
    }
    // Strikes fly once. Patrols stay up until recalled, or until they have
    // nothing left to fly.
    m_airMissions.erase(std::remove_if(m_airMissions.begin(), m_airMissions.end(),
                                       [&](const odair::Mission& m) {
                                           return m.flights.empty() ||
                                                  std::find(spent.begin(), spent.end(), m.id) != spent.end();
                                       }),
                        m_airMissions.end());
    for (const std::string& r : m_airMissionReports) addNotification(r, Color{150, 200, 230, 255});
    invalidateIncomeCache();
}

// ── SAVE / WIRE ─────────────────────────────────────────────────────────────

nlohmann::json Game::airMissionJson(const odair::Mission& m) {
    nlohmann::json e = {{"id", m.id}, {"c", m.countryId}, {"type", odair::missionKey(m.type)},
                        {"base", m.basePid}, {"target", m.targetPid}};
    if (m.type == odair::M_SHIP_STRIKE) { e["lon"] = m.shipLon; e["lat"] = m.shipLat; }
    e["flights"] = nlohmann::json::array();
    for (const odair::Flight& f : m.flights) e["flights"].push_back({{"d", f.designId}, {"n", f.count}});
    return e;
}

bool Game::airMissionFromJson(const nlohmann::json& e, odair::Mission& m) {
    if (!e.is_object()) return false;
    auto num = [&](const char* k, long long lo, long long hi, long long dflt) -> long long {
        if (!e.contains(k)) return dflt;
        if (!e[k].is_number_integer()) return lo - 1;
        const long long v = e[k].get<long long>();
        return (v < lo || v > hi) ? lo - 1 : v;
    };
    odair::Mission out;
    out.id = (int)num("id", 0, 1 << 30, 0);
    out.countryId = (int)num("c", 0, 1 << 20, 0);
    out.basePid = (int)num("base", 1, 0xFFFFFF, 0);
    out.targetPid = (int)num("target", 0, 0xFFFFFF, 0);
    if (out.id < 0 || out.countryId < 0 || out.basePid < 1 || out.targetPid < 0) return false;
    if (!e.contains("type") || !e["type"].is_string()) return false;
    out.type = odair::missionFromKey(e["type"].get<std::string>());
    if (out.type >= odair::M_TYPE_COUNT) return false;
    auto deg = [&](const char* k, float lim, float& v) {
        if (!e.contains(k)) return true;
        if (!e[k].is_number()) return false;
        const double d = e[k].get<double>();
        if (!(d >= -lim && d <= lim)) return false;
        v = (float)d;
        return true;
    };
    if (!deg("lon", 360.0f, out.shipLon) || !deg("lat", 90.0f, out.shipLat)) return false;
    if (!e.contains("flights") || !e["flights"].is_array() || e["flights"].size() > 64) return false;
    for (const auto& f : e["flights"]) {
        if (!f.is_object() || !f.contains("d") || !f["d"].is_number_integer() ||
            !f.contains("n") || !f["n"].is_number_integer())
            return false;
        const long long d = f["d"].get<long long>(), n = f["n"].get<long long>();
        if (d < 1 || d > 100000 || n < 1 || n > 100000) return false;
        out.flights.push_back({(int)d, (int)n});
    }
    m = std::move(out);
    return true;
}

// ── PLANNING ────────────────────────────────────────────────────────────────
//
// Click an airfield in the Air view, "Plan a mission": a window on the right
// picks the mission and the aircraft, and the map takes the target. While a
// strike is being planned the enemy provinces in reach are dotted by the
// share of the package expected to be lost getting there -- reckoned from
// what this player can see, never the truth (src/AirMissions.h).

namespace {
const Color kTypeColor[odair::M_TYPE_COUNT] = {
    {110, 210, 130, 255},   // patrol
    {235, 150, 70, 255},    // bomb
    {120, 190, 240, 255},   // paradrop
    {80, 210, 200, 255},    // ship strike
    {200, 140, 230, 255},   // monument
};
}  // namespace

Rectangle Game::airPlanningWindowRect() const {
    return {(float)(m_screenW - 480), 70.0f, 370.0f, (float)std::min(560, m_screenH - 180)};
}

void Game::beginAirPlanning(int basePid) {
    m_airPlanning = true;
    m_airPlan = odair::Mission{};
    m_airPlan.countryId = m_playerCountryId;
    m_airPlan.basePid = basePid;
    m_airPlan.type = odair::M_PATROL;
    m_airPlanMsg.clear();
    m_airHeat.clear();
    m_airHeatKey.clear();
    // Open on the most striking mission the field can fly.
    bool bombs = false, troops = false;
    if (auto it = m_provinceAircraft.find(basePid); it != m_provinceAircraft.end())
        for (const odair::Squadron& s : it->second) {
            const odair::Design* d = s.countryId == m_playerCountryId ? airDesign(s.countryId, s.designId) : nullptr;
            if (!d || aircraftAvailable(basePid, m_playerCountryId, s.designId) <= 0) continue;
            const odair::Stats st = odair::designStats(*d);
            bombs |= st.bombload > 0;
            troops |= st.capacity > 0;
        }
    fillAirPlanPackage(bombs ? odair::M_BOMB : troops ? odair::M_PARADROP : odair::M_PATROL);
}

std::vector<odair::Flight> Game::defaultAirPackage(int countryId, int basePid, odair::MissionType t) const {
    // THE AIRCRAFT THE MISSION IS FOR, and only those. Everything free was
    // the first version, and a package flies as far as its shortest-legged
    // aircraft: one interceptor in a bombing package cut its reach to a
    // quarter. Escorts are the player's to add with "+".
    std::vector<odair::Flight> out;
    auto it = m_provinceAircraft.find(basePid);
    if (it == m_provinceAircraft.end()) return out;
    for (const odair::Squadron& s : it->second) {
        if (s.countryId != countryId) continue;
        const odair::Design* d = airDesign(s.countryId, s.designId);
        const int free = aircraftAvailable(basePid, countryId, s.designId);
        if (!d || free <= 0) continue;
        const odair::Stats st = odair::designStats(*d);
        const bool fits = t == odair::M_PATROL      ? st.attack > 0 && st.cls == odair::C_FIGHTER
                        : t == odair::M_PARADROP    ? st.capacity > 0
                        : t == odair::M_SHIP_STRIKE ? st.antiShip > 0 || st.bombload > 0
                                                    : st.bombload > 0;
        if (fits && std::none_of(out.begin(), out.end(),
                                 [&](const odair::Flight& f) { return f.designId == s.designId; }))
            out.push_back({s.designId, free});
    }
    return out;
}

void Game::fillAirPlanPackage(odair::MissionType t) {
    m_airPlan.type = t;
    m_airPlan.flights = defaultAirPackage(m_playerCountryId, m_airPlan.basePid, t);
}

bool Game::updateAirPlanning() {
    if (!m_airPlanning) return false;
    const Province* bp = m_provinces.getProvinceById(m_airPlan.basePid);
    if (m_activeViewTab != 10 || IsKeyPressed(KEY_ESCAPE) || !bp || bp->countryId != m_playerCountryId) {
        m_airPlanning = false;
        m_blockLeftPanTimer = 2;
        return false;
    }
    m_renderer->setBlockLeftPan(true);
    const Vector2 mp = getMouse();
    const bool onWindow = CheckCollisionPointRec(mp, airPlanningWindowRect());
    const bool onPanel = mp.x >= 0 && mp.x < 360 && mp.y >= 68 && mp.y < 68 + std::min(m_screenH - 80 - 16 - 68, 700);
    if (!IsMouseButtonPressed(MOUSE_BUTTON_LEFT) || onWindow || onPanel) return false;
    int px = 0, py = 0;
    m_renderer->screenToPixel(mp.x, mp.y, px, py);
    if (m_airPlan.type == odair::M_SHIP_STRIKE) {
        float lon = 0, lat = 0;
        m_landSea.pixelToLonLat(px, py, lon, lat);
        odair::Mission probe = m_airPlan;
        probe.shipLon = lon; probe.shipLat = lat;
        const int si = shipNearForStrike(probe);
        if (si >= 0 && !fogHidesShip((size_t)si)) {
            m_airPlan.shipLon = (float)m_ships[(size_t)si].lon;
            m_airPlan.shipLat = (float)m_ships[(size_t)si].lat;
            m_airPlan.targetPid = 0;
            m_airPlanMsg.clear();
        } else {
            m_airPlanMsg = T("Click an enemy ship.");
        }
        return true;
    }
    const Province* hp = m_provinces.getProvince(px, py);
    if (hp && hp->id > 0) {
        m_airPlan.targetPid = hp->id;
        m_airPlanMsg.clear();
    }
    return true;
}

void Game::drawAirPlanningWindow() {
    if (!m_airPlanning || m_activeViewTab != 10) return;
    const Rectangle w = airPlanningWindowRect();
    const Vector2 mouse = getMouse();
    const bool click = IsMouseButtonReleased(MOUSE_BUTTON_LEFT);
    const Color accent = hexToColor(m_config.accent());
    const Color dim{150, 158, 175, 255};
    const int cid = m_playerCountryId;
    const bool sheet = sheetsOn();
    if (sheet) {
        DrawRectangleRec(w, odSheet::kGround);
        DrawRectangleLinesEx(w, 2, odSheet::kEdge);
    } else {
        DrawRectangleRounded(w, 0.04f, 8, Color{18, 20, 30, 235});
        DrawRectangleRoundedLines(w, 0.04f, 8, Color{90, 100, 130, 220});
    }
    const int x = (int)w.x + 14;
    int y = (int)w.y + 12;
    auto provName = [&](int pid) -> std::string {
        const Province* p = m_provinces.getProvinceById(pid);
        return p && !p->name.empty() ? od::i18n::properName(p->name) : std::string(TextFormat(T("province %d"), pid));
    };
    auto button = [&](Rectangle r, const char* label, bool enabled, Color edge, int fs = 14) {
        if (sheet) return sheetButton(r, label, enabled, false, fs);
        const bool hov = enabled && CheckCollisionPointRec(mouse, r);
        DrawRectangleRounded(r, 0.25f, 6, !enabled ? Color{36, 36, 44, 220} : hov ? Color{62, 66, 92, 235} : Color{44, 46, 64, 230});
        DrawRectangleRoundedLines(r, 0.25f, 6, enabled ? edge : Color{70, 70, 80, 200});
        const int tw = MeasureText(label, fs);
        DrawText(label, (int)(r.x + (r.width - tw) / 2), (int)(r.y + (r.height - fs) / 2), fs,
                 enabled ? RAYWHITE : Color{110, 110, 120, 255});
        return hov && click;
    };

    DrawText(TextFormat(T("Mission from %s"), provName(m_airPlan.basePid).c_str()), x, y, 18, accent);
    if (button({w.x + w.width - 34, w.y + 8, 24, 24}, "X", true, Color{180, 180, 180, 200})) {
        m_airPlanning = false;
        return;
    }
    y += 28;

    // ── WHAT ──
    for (int t = 0; t < odair::M_TYPE_COUNT; ++t) {
        const int col = t % 2, row = t / 2;
        const Rectangle r{(float)(x + col * 172), (float)(y + row * 30), 166, 26};
        const bool on = m_airPlan.type == t;
        if (button(r, T(odair::missionName((odair::MissionType)t)), true, on ? kTypeColor[t] : Color{100, 100, 120, 200})) {
            if (m_airPlan.type != t) {
                fillAirPlanPackage((odair::MissionType)t);
                m_airPlan.targetPid = 0;
                m_airPlan.shipLon = m_airPlan.shipLat = 0;
                m_airPlanMsg.clear();
            }
        }
        if (on) DrawRectangleLinesEx(r, 2.0f, kTypeColor[t]);
    }
    y += 3 * 30 + 6;

    // ── WITH WHAT ──
    DrawText(T("Aircraft"), x, y, 15, RAYWHITE);
    y += 20;
    std::vector<int> designsHere;
    if (auto it = m_provinceAircraft.find(m_airPlan.basePid); it != m_provinceAircraft.end())
        for (const odair::Squadron& s : it->second)
            if (s.countryId == cid && std::find(designsHere.begin(), designsHere.end(), s.designId) == designsHere.end())
                designsHere.push_back(s.designId);
    if (designsHere.empty()) {
        DrawText(T("No aircraft based here."), x + 6, y, 14, dim);
        y += 20;
    }
    for (int did : designsHere) {
        const odair::Design* d = airDesign(cid, did);
        const int free = aircraftAvailable(m_airPlan.basePid, cid, did);
        auto f = std::find_if(m_airPlan.flights.begin(), m_airPlan.flights.end(),
                              [&](const odair::Flight& fl) { return fl.designId == did; });
        int n = f == m_airPlan.flights.end() ? 0 : f->count;
        DrawText(d ? d->name.c_str() : "?", x + 6, y + 4, 14, RAYWHITE);
        const int bx = x + 200;
        if (button({(float)bx, (float)y, 26, 22}, "-", n > 0, accent)) --n;
        DrawText(TextFormat("%d / %d", n, free), bx + 34, y + 4, 14, RAYWHITE);
        if (button({(float)(bx + 104), (float)y, 26, 22}, "+", n < free, accent)) ++n;
        n = std::clamp(n, 0, free);
        if (f == m_airPlan.flights.end() && n > 0) m_airPlan.flights.push_back({did, n});
        else if (f != m_airPlan.flights.end()) f->count = n;
        y += 26;
    }
    m_airPlan.flights.erase(std::remove_if(m_airPlan.flights.begin(), m_airPlan.flights.end(),
                                           [](const odair::Flight& fl) { return fl.count <= 0; }),
                            m_airPlan.flights.end());
    const odair::PackageStats p = missionPackage(m_airPlan);
    DrawText(TextFormat(T("%d aircraft, range %.0f km, attack %.0f, bombs %.1f t"), p.planes, p.range, p.attack,
                        p.bombload + p.antiShip),
             x, y + 2, 13, dim);
    y += 18;
    if (p.capacity > 0) {
        DrawText(TextFormat(T("Carries %d paratroopers, %lld stationed here"), odair::paratroopers(p.capacity),
                            paratroopersAt(m_airPlan.basePid, m_playerCountryId)),
                 x, y + 2, 13, dim);
        y += 18;
    }
    y += 6;

    // ── WHERE ──
    std::string target;
    if (m_airPlan.type == odair::M_SHIP_STRIKE)
        target = (m_airPlan.shipLon != 0 || m_airPlan.shipLat != 0) ? std::string(T("an enemy ship")) : std::string();
    else if (m_airPlan.targetPid > 0)
        target = provName(m_airPlan.targetPid);
    DrawText(target.empty() ? (m_airPlan.type == odair::M_PATROL ? T("Click the province to patrol over.")
                                                                 : T("Click a target on the map."))
                            : TextFormat(T("Target: %s"), target.c_str()),
             x, y, 15, target.empty() ? Color{230, 200, 120, 255} : RAYWHITE);
    y += 22;
    const std::string why = missionProblem(m_airPlan);
    const bool hasTarget = !target.empty();
    if (hasTarget && !why.empty()) {
        DrawText(T(why.c_str()), x, y, 14, Color{230, 130, 110, 255});
        y += 20;
    } else if (hasTarget && m_airPlan.type != odair::M_PATROL) {
        const float loss = routeLossEstimate(cid, m_airPlan.basePid, missionTargetPoint(m_airPlan), p, patrolsByProvince());
        DrawText(TextFormat(T("Expected losses on the way: %.0f%%"), loss * 100.0f), x, y, 14,
                 lossColour(loss, 255));
        y += 20;
    } else if (hasTarget) {
        DrawText(TextFormat(T("Covers %d provinces, radius %.0f km. Stays up until recalled."),
                            (int)patrolCover(m_airPlan).size(), odair::patrolRadiusKm(p.range)),
                 x, y, 14, dim);
        y += 20;
    }
    if (!m_airPlanMsg.empty()) {
        DrawText(m_airPlanMsg.c_str(), x, y, 14, Color{230, 200, 120, 255});
        y += 20;
    }
    y += 4;
    if (button({(float)x, (float)y, 166, 28}, T("Launch"), hasTarget && why.empty(), accent, 15)) {
        if (queueAirMission(m_airPlan)) {
            Audio::get().playSfx("confirm");
            const int base = m_airPlan.basePid;
            beginAirPlanning(base);   // the next package, from what is left
            m_airPlanMsg = T("Launched: it flies when the turn resolves.");
        }
    }
    if (button({(float)(x + 172), (float)y, 166, 28}, T("Close"), true, Color{140, 140, 160, 200}, 15))
        m_airPlanning = false;
    y += 38;

    // ── WHAT IS ALREADY FLYING FROM HERE ──
    DrawText(T("Missions from this airfield"), x, y, 15, RAYWHITE);
    y += 20;
    int recall = 0;
    bool any = false;
    for (const odair::Mission& m : m_airMissions) {
        if (m.countryId != cid || m.basePid != m_airPlan.basePid) continue;
        any = true;
        const int n = missionPackage(m).planes;
        const std::string tgt = m.type == odair::M_SHIP_STRIKE ? std::string(T("ship")) : provName(m.targetPid);
        DrawText(TextFormat("%s: %s (%d)", T(odair::missionName(m.type)), tgt.c_str(), n), x + 6, y + 4, 13,
                 kTypeColor[m.type]);
        if (button({w.x + w.width - 90, (float)y, 76, 22}, T("Recall"), true, Color{180, 120, 110, 220}, 13)) recall = m.id;
        y += 26;
        if (y > w.y + w.height - 20) break;
    }
    if (!any) DrawText(T("None."), x + 6, y + 2, 13, dim);
    if (recall > 0) cancelAirMission(cid, recall);
}

void Game::drawAirMissionOverlay(const std::function<Vector2(Vector2)>& worldToScreen) {
    if (m_activeViewTab != 10) return;
    const int cid = m_playerCountryId;
    const float zoom = m_renderer->getZoom();
    auto onScreen = [&](Vector2 v) { return v.x > -50000.0f; };

    // A patrol's ring: its radius in km, put on the map at its centre.
    auto ringRadiusPx = [&](int pid, float km) -> float {
        float lon, lat;
        if (!provinceLonLat(pid, lon, lat)) return 0.0f;
        auto c = m_provinceCenters.find(pid);
        int ex = 0, ey = 0;
        m_landSea.lonLatToPixel(lon, std::clamp(lat + km / 111.0f, -89.0f, 89.0f), ex, ey);
        const Vector2 a = worldToScreen(c->second), b = worldToScreen({(float)ex, (float)ey});
        if (!onScreen(a) || !onScreen(b)) return 0.0f;
        return std::fabs(b.y - a.y);
    };
    // A strike's arrow: a dashed line, and a plane at the head.
    auto arrow = [&](Vector2 from, Vector2 to, Color col) {
        const Vector2 a = worldToScreen(from), b = worldToScreen(to);
        if (!onScreen(a) || !onScreen(b)) return;
        const float dx = b.x - a.x, dy = b.y - a.y, len = std::sqrt(dx * dx + dy * dy);
        if (len < 4.0f) return;
        const float ux = dx / len, uy = dy / len;
        const float dash = 10.0f, gap = 6.0f;
        for (float s = 0.0f; s < len - 14.0f; s += dash + gap) {
            const float e = std::min(s + dash, len - 14.0f);
            DrawLineEx({a.x + ux * s, a.y + uy * s}, {a.x + ux * e, a.y + uy * e}, 2.5f, col);
        }
        // The plane: fuselage along the line, wings across it.
        const float sz = std::clamp(7.0f * zoom, 6.0f, 12.0f);
        const Vector2 nose{b.x, b.y}, tail{b.x - ux * sz * 2.0f, b.y - uy * sz * 2.0f};
        const Vector2 mid{b.x - ux * sz * 0.9f, b.y - uy * sz * 0.9f};
        DrawLineEx(tail, nose, 3.0f, col);
        DrawTriangle({mid.x - uy * sz, mid.y + ux * sz}, {mid.x + ux * sz * 0.5f, mid.y + uy * sz * 0.5f},
                     {mid.x + uy * sz, mid.y - ux * sz}, col);
        DrawTriangle({mid.x + uy * sz, mid.y - ux * sz}, {mid.x + ux * sz * 0.5f, mid.y + uy * sz * 0.5f},
                     {mid.x - uy * sz, mid.y + ux * sz}, col);
    };

    for (const odair::Mission& m : m_airMissions) {
        if (m.countryId != cid) continue;
        auto bc = m_provinceCenters.find(m.basePid);
        if (bc == m_provinceCenters.end()) continue;
        if (m.type == odair::M_PATROL) {
            const float r = ringRadiusPx(m.targetPid, odair::patrolRadiusKm(missionPackage(m).range));
            auto tc = m_provinceCenters.find(m.targetPid);
            if (r > 0.0f && tc != m_provinceCenters.end()) {
                const Vector2 c = worldToScreen(tc->second);
                DrawCircleV(c, r, Fade(kTypeColor[0], 0.10f));
                DrawCircleLinesV(c, r, Fade(kTypeColor[0], 0.8f));
            }
            if (tc != m_provinceCenters.end() && m.targetPid != m.basePid) arrow(bc->second, tc->second, kTypeColor[0]);
        } else {
            arrow(bc->second, missionTargetPoint(m), kTypeColor[m.type]);
        }
    }

    if (!m_airPlanning) return;
    // ── THE PLAN: heat over the targets in reach, then the arrow ──
    const odair::PackageStats p = missionPackage(m_airPlan);
    const bool strike = m_airPlan.type == odair::M_BOMB || m_airPlan.type == odair::M_PARADROP ||
                        m_airPlan.type == odair::M_MONUMENT;
    std::string key = TextFormat("%d|%d|%d|", m_airPlan.basePid, (int)m_airPlan.type, m_turnNumber);
    for (const odair::Flight& f : m_airPlan.flights) key += TextFormat("%d:%d,", f.designId, f.count);
    key += TextFormat("|%zu", m_airMissions.size());
    if (key != m_airHeatKey) {
        m_airHeatKey = key;
        m_airHeat.clear();
        if (strike && p.planes > 0) {
            const auto patrols = patrolsByProvince();
            float blo, bla;
            if (provinceLonLat(m_airPlan.basePid, blo, bla))
                for (const auto& [pid, c] : m_provinceCenters) {
                    const Province* pr = m_provinces.getProvinceById(pid);
                    if (!pr || pr->countryId == cid || !atWarCids(cid, pr->countryId) || fogHides(pid)) continue;
                    float lo, la;
                    if (!provinceLonLat(pid, lo, la) ||
                        !airReaches(m_airPlan.basePid, pid, odair::greatCircleKm(blo, bla, lo, la), p.range, false))
                        continue;
                    m_airHeat[pid] = routeLossEstimate(cid, m_airPlan.basePid, c, p, patrols);
                }
        }
    }
    const float dot = std::clamp(5.0f * zoom, 4.0f, 10.0f);
    for (const auto& [pid, loss] : m_airHeat) {
        auto c = m_provinceCenters.find(pid);
        if (c == m_provinceCenters.end()) continue;
        const Vector2 s = worldToScreen(c->second);
        if (!onScreen(s) || s.x < 0 || s.y < 0 || s.x > m_screenW || s.y > m_screenH) continue;
        // Good (safe), through Warning, to Bad at half the package lost --
        // odPalette's three, so the colourblind setting reaches the heatmap.
        const Color col = lossColour(loss, 210);
        DrawCircleV(s, dot, col);
        DrawCircleLinesV(s, dot, Color{20, 20, 20, 160});
    }
    auto bc = m_provinceCenters.find(m_airPlan.basePid);
    if (bc != m_provinceCenters.end()) {
        if (m_airPlan.type == odair::M_PATROL && m_airPlan.targetPid > 0) {
            const float r = ringRadiusPx(m_airPlan.targetPid, odair::patrolRadiusKm(p.range));
            auto tc = m_provinceCenters.find(m_airPlan.targetPid);
            if (r > 0.0f && tc != m_provinceCenters.end())
                DrawCircleLinesV(worldToScreen(tc->second), r, Fade(kTypeColor[0], 0.6f));
        } else if (m_airPlan.targetPid > 0 || m_airPlan.type == odair::M_SHIP_STRIKE) {
            if (m_airPlan.type != odair::M_SHIP_STRIKE || m_airPlan.shipLon != 0 || m_airPlan.shipLat != 0)
                arrow(bc->second, missionTargetPoint(m_airPlan), Fade(kTypeColor[m_airPlan.type], 0.6f));
        }
        const Vector2 b = worldToScreen(bc->second);
        if (onScreen(b)) DrawCircleLinesV(b, dot * 2.0f, WHITE);
    }
}
