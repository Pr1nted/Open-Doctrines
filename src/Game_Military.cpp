// The military budget, resolved: what an unpaid army and a starved or
// pampered navy do over a turn. The rules themselves are src/MilitaryBudget.h;
// this file only walks the world and applies them.
//
// ── EXACTLY NOTHING AT 100% ──
//
// Every branch below is entered only for a country whose budget differs from
// 1.0, apart from two bookkeeping counters on ships (turnsUnmaintained and
// dockedTurns), which nothing reads unless a budget moves. A world in which
// nobody touches a slider therefore resolves the same turn it always did,
// with no extra RNG draws -- none of this uses the RNG at all.

#include "Game.h"
#include "GameInternals.h"

#include <algorithm>
#include <cmath>

bool Game::shipInFriendlyYard(const NavyShip& s, int& portLevel, int& portOwner) const {
    portLevel = 0;
    portOwner = 0;
    const float r2 = odmil::kPortRepairRadiusDeg * odmil::kPortRepairRadiusDeg;
    for (const auto& [pid, port] : m_provincePorts) {
        if (port.level <= 0) continue;
        const Province* p = m_provinces.getProvinceById(pid);
        if (!p || p->countryId <= 0) continue;
        const int owner = p->countryId;
        if (owner != s.countryId && !alliedCids(owner, s.countryId)) continue;
        const Vector2 a = portAnchor(pid);
        float lon = 0, lat = 0;
        m_landSea.pixelToLonLat((int)a.x, (int)a.y, lon, lat);
        const float dx = (float)s.lon - lon, dy = (float)s.lat - lat;
        if (dx * dx + dy * dy > r2) continue;
        // The best yard in reach, not the first: a carrier beside both a
        // fishing harbour and a naval base is in the naval base.
        if (port.level > portLevel) { portLevel = port.level; portOwner = owner; }
    }
    return portLevel > 0;
}

int Game::researchedAirLevel(int countryId, odair::Kind k) const {
    const char* pre = (k == odair::AIRFIELD) ? "air" : (k == odair::AA) ? "aa" : nullptr;
    if (!pre) return 0;
    int lvl = 0;
    for (int l = 1; l <= odair::kMaxLevel; ++l)
        if (hasResearched(std::string(pre) + std::to_string(l), countryId)) lvl = l;
    return lvl;
}

float Game::aaShieldAt(int countryId, int pid) const {
    if (m_provinceAir.empty() || countryId <= 0) return 0.0f;
    float shield = 0.0f;
    for (const auto& [site, s] : m_provinceAir) {
        if (s.kind != odair::AA) continue;
        const float p = odair::aaInterceptChance(s);
        if (!(p > 0.0f)) continue;
        const Province* sp = m_provinces.getProvinceById(site);
        // The guns belong to whoever holds the ground they stand on, and they
        // shoot over their own country's provinces -- an ally's battery does
        // not cover you, the same as an ally's monument does not.
        if (!sp || sp->countryId != countryId) continue;
        bool covers = (site == pid);
        if (!covers) {
            const int steps = odair::aaReachSteps(s.level);
            if (steps > 0)
                for (int q : provincesWithin(site, steps))
                    if (q == pid) { covers = true; break; }
        }
        if (covers) shield = odair::combineShield(shield, p);
    }
    return shield;
}

float Game::airUpkeepRequired(int countryId) const {
    float sum = 0.0f;
    for (const auto& [pid, s] : m_provinceAir) {
        if (s.kind == odair::NONE) continue;
        const Province* p = m_provinces.getProvinceById(pid);
        if (p && p->countryId == countryId) sum += odair::upkeep(s);
    }
    return sum;
}

void Game::processMilitaryBudgets() {
    // ── UNREST LEFT BY DESERTERS FADES ──
    for (auto it = m_provinceDesertionUnrest.begin(); it != m_provinceDesertionUnrest.end();) {
        it->second *= odmil::kDesertionUnrestDecay;
        if (it->second < 0.05f) it = m_provinceDesertionUnrest.erase(it);
        else ++it;
    }
    m_countryDesertersLastTurn.clear();

    // ── AN UNPAID ARMY ──
    //
    // Deserters leave the stack they belonged to and simply go home: they do
    // not join a rebellion or a militia. What they leave behind is the unrest,
    // and it lands in the province they walked out of.
    if (!m_countryMilitaryBudget.empty()) {
        std::unordered_map<int, float> rateOf;   // cid -> desertion rate this turn
        for (const auto& [cid, b] : m_countryMilitaryBudget) {
            const float r = odmil::desertionRate(b.army, getTotalEffect("desertionPct", cid));
            if (r > 0.0f) rateOf[cid] = r;
        }
        if (!rateOf.empty()) {
            for (auto& [pid, units] : m_provinceArmies) {
                long long here = 0;
                for (ArmyUnit& u : units) {
                    auto r = rateOf.find(u.countryId);
                    if (r == rateOf.end() || u.count <= 0) continue;
                    const long long d = odmil::desertersFrom(u.count, r->second);
                    if (d <= 0) continue;
                    u.count -= (int)d;
                    here += d;
                    m_countryDesertersLastTurn[u.countryId] += d;
                }
                if (here > 0) {
                    auto pop = m_provincePopulations.find(pid);
                    const double people = pop != m_provincePopulations.end() ? (double)pop->second : 0.0;
                    float& u = m_provinceDesertionUnrest[pid];
                    u = std::min(odmil::kDesertionUnrestCap, u + odmil::desertionUnrest(here, people));
                }
            }
            // AFTER the walk, never during it: erasing from a container being
            // iterated is the move-order crash this codebase has already had.
            for (auto& [pid, units] : m_provinceArmies)
                units.erase(std::remove_if(units.begin(), units.end(),
                                           [](const ArmyUnit& u) { return u.count <= 0; }),
                            units.end());
        }
    }

    // ── AIRFIELDS AND AA SITES ──
    //
    // The air budget wears them when it is short and mends them when it is
    // long. Only structures whose owner's budget is off 100% are touched, so a
    // world where nobody moves the air slider never changes a damage value.
    if (!m_provinceAir.empty() && !m_countryMilitaryBudget.empty()) {
        for (auto& [pid, s] : m_provinceAir) {
            if (s.kind == odair::NONE) continue;
            const Province* p = m_provinces.getProvinceById(pid);
            if (!p || p->countryId <= 0) continue;
            const float f = militaryFunding(p->countryId, odmil::BRANCH_AIR);
            if (f < 1.0f)      s.damage = odair::clampDamage(s.damage + odair::budgetWear(f));
            else if (f > 1.0f) s.damage = odair::clampDamage(s.damage - odair::budgetHeal(f));
        }
    }

    // ── THE NAVY ──
    //
    // Two counters on every ship. turnsUnmaintained is the grace before an
    // underfunded hull starts to wear; dockedTurns is how long it has sat in a
    // friendly yard. Only a country with a budget off 100% reads either, but
    // both are kept for every ship so that changing the slider mid-war starts
    // from the truth rather than from zero.
    const bool anyNavyBudget = std::any_of(
        m_countryMilitaryBudget.begin(), m_countryMilitaryBudget.end(),
        [](const auto& kv) { return kv.second.navy != 1.0f; });
    for (NavyShip& s : m_ships) {
        if (s.countryId <= 0 || s.health <= 0) continue;
        const float fund = militaryFunding(s.countryId, odmil::BRANCH_NAVY);
        s.turnsUnmaintained = (fund < 1.0f) ? s.turnsUnmaintained + 1 : 0;

        if (!anyNavyBudget) { s.dockedTurns = 0; continue; }

        int portLevel = 0, portOwner = 0;
        const bool docked = shipInFriendlyYard(s, portLevel, portOwner);
        s.dockedTurns = docked ? s.dockedTurns + 1 : 0;

        if (fund < 1.0f) {
            s.wearCarry += odmil::shipWear(s.type, fund, s.turnsUnmaintained,
                                           getTotalEffect("navyDecayPct", s.countryId));
            const int lose = (int)s.wearCarry;
            if (lose > 0) {
                s.wearCarry -= (float)lose;
                // Wear never sinks a ship. It takes it down to 1 -- a hull
                // that cannot fight and must be brought home -- and the sea or
                // the enemy does the rest. A budget slider that silently
                // deleted a fleet would be a mechanic nobody could read.
                s.health = std::max(1, s.health - lose);
            }
        } else if (fund > 1.0f && docked && s.health < odmil::kHealthMax) {
            const int heal = odmil::shipRepair(
                s.type, portLevel, s.dockedTurns,
                militaryFunding(portOwner, odmil::BRANCH_NAVY), fund,
                getTotalEffect("navyOverfundRepairPct", s.countryId));
            if (heal > 0) {
                s.health = std::min(odmil::kHealthMax, s.health + heal);
                s.wearCarry = 0.0f;
            }
        }
    }
}
