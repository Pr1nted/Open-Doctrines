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
#include "json.hpp"
#include "util/OdEnv.h"
#include "ai/AirBrain.h"
#include "AirMissions.h"

#include <algorithm>
#include <map>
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

// ── NOBODY STARTS WITH AN AIR FORCE THAT BANKRUPTS THEM ──
//
// The map's air forces are sized from armies and industry, not from money, so
// Estonia and Mexico began with the same forty-odd aircraft France's fields
// hold. A human there was overdrawn within a dozen turns, and the bankruptcy
// rules then cut their research and repealed their doctrines -- for a force
// they never asked for. Capped at 15% of gross income. Every country alike, so a
// player is not the only one who was cut.
void Game::trimStartingAirForces() {
    constexpr float kShare = 0.15f;
    std::map<int, std::vector<int>> byCountry;   // sorted, so every machine cuts the same ones
    for (const auto& [pid, s] : m_provinceAir) {
        const Province* p = m_provinces.getProvinceById(pid);
        if (p && p->countryId > 0 && s.kind != odair::NONE) byCountry[p->countryId].push_back(pid);
    }
    // Added up here, not asked of computeCountryIncome: this runs while the
    // world is loading, before the country -> provinces index it reads exists,
    // and it answers zero -- which grounded every air force on the map.
    std::unordered_map<int, float> gross;
    for (const auto& [pid, ind] : m_provinceIndustry)
        if (const Province* p = m_provinces.getProvinceById(pid); p && p->countryId > 0)
            gross[p->countryId] += ind.income + ind.popIncome;
    for (auto& [cid, pids] : byCountry) {
        const float budget = std::max(0.0f, gross[cid]) * kShare;
        std::sort(pids.begin(), pids.end(), [&](int a, int b) {   // what goes first, last
            const bool fa = m_provinceAir[a].kind == odair::AIRFIELD, fb = m_provinceAir[b].kind == odair::AIRFIELD;
            return fa != fb ? fa : a < b;
        });
        auto fieldCost = [&] { float c = 0; for (int pid : pids) c += odair::upkeep(m_provinceAir[pid]); return c; };
        auto planeCost = [&] {
            float c = 0;
            for (int pid : pids) {
                auto it = m_provinceAircraft.find(pid);
                if (it == m_provinceAircraft.end()) continue;
                for (const odair::Squadron& s : it->second)
                    if (const odair::Design* d = airDesign(s.countryId, s.designId))
                        c += odair::designStats(*d).upkeep * (float)s.count;
            }
            return c;
        };
        if (fieldCost() + planeCost() <= budget) continue;
        // Runways and guns may take three fifths of it. Levels come down before
        // anything is torn up, the guns' first and the main field's last, so a
        // country keeps its air map, only smaller.
        const float forFields = budget * 0.6f;
        for (bool cut = true; cut && fieldCost() > forFields;) {
            cut = false;
            for (size_t i = pids.size(); i-- > 0 && fieldCost() > forFields;) {
                odair::Structure& st = m_provinceAir[pids[i]];
                if (st.level > 1) { --st.level; cut = true; }
            }
        }
        while (!pids.empty() && fieldCost() > forFields) {
            if (pids.size() == 1 && fieldCost() <= budget) break;   // one, and it can be paid for
            m_provinceAir.erase(pids.back());
            m_provinceAircraft.erase(pids.back());
            pids.pop_back();
        }
        // Then the aircraft, one at a time round the squadrons: a few of
        // each kind, where cutting in proportion rounded every kind to none.
        float left = budget - fieldCost();
        struct Slot { odair::Squadron* s; int had; float each; };
        std::vector<Slot> slots;
        for (int pid : pids) {
            auto it = m_provinceAircraft.find(pid);
            if (it == m_provinceAircraft.end()) continue;
            for (odair::Squadron& q : it->second) {
                const odair::Design* d = airDesign(q.countryId, q.designId);
                const auto stats = d ? odair::designStats(*d) : decltype(odair::designStats(*d)){};
                const bool flies = d && m_provinceAir[pid].level >= stats.airfieldLevel;
                slots.push_back({&q, flies ? q.count : 0, stats.upkeep});
                q.count = 0;
            }
        }
        for (bool any = true; any;) {
            any = false;
            for (Slot& sl : slots)
                if (sl.s->count < sl.had && sl.each <= left) { ++sl.s->count; left -= sl.each; any = true; }
        }
        for (int pid : pids) {
            auto it = m_provinceAircraft.find(pid);
            if (it == m_provinceAircraft.end()) continue;
            it->second.erase(std::remove_if(it->second.begin(), it->second.end(),
                                            [](const odair::Squadron& q) { return q.count <= 0; }), it->second.end());
            if (it->second.empty()) m_provinceAircraft.erase(it);
        }
    }
    if (OD_ENV("OD_AIR_AUDIT"))
        for (const auto& [cid, pids] : byCountry) {
            float c = 0; int n = 0;
            for (int pid : pids) {
                c += odair::upkeep(m_provinceAir[pid]);
                if (auto it = m_provinceAircraft.find(pid); it != m_provinceAircraft.end())
                    for (const auto& s : it->second)
                        if (const auto* d = airDesign(s.countryId, s.designId)) { c += odair::designStats(*d).upkeep * s.count; n += s.count; }
            }
            printf("[AIR] %s gross %.1f fields %d aircraft %d upkeep %.1f\n", m_countries.getCountry(cid)->isoA3.c_str(),
                   gross[cid], (int)pids.size(), n, c);
        }
}

bool Game::airCostsFor(int countryId) const {
    return humanHolds(countryId) || AirBrain::enabled();
}

float Game::airUpkeepRequired(int countryId) const {
    if (!airCostsFor(countryId)) return 0.0f;
    float sum = 0.0f;
    for (const auto& [pid, s] : m_provinceAir) {
        if (s.kind == odair::NONE) continue;
        const Province* p = m_provinces.getProvinceById(pid);
        if (p && p->countryId == countryId) sum += odair::upkeep(s);
    }
    // And the aircraft based at them: an air force is the planes as well as
    // the runways.
    return sum + aircraftUpkeepRequired(countryId);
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

// ═══ AIRCRAFT ════════════════════════════════════════════════════════════════
//
// Designs, production and basing (src/AirParts.h). Nothing here draws on the
// RNG and nothing runs for a country that has no design, so a world without
// aircraft resolves exactly the turn it always did.

const odair::Design* Game::airDesign(int countryId, int designId) const {
    auto it = m_countryAirDesigns.find(countryId);
    if (it == m_countryAirDesigns.end()) return nullptr;
    for (const odair::Design& d : it->second) if (d.id == designId) return &d;
    return nullptr;
}

nlohmann::json Game::airDesignJson(const odair::Design& d) {
    nlohmann::json e = {{"id", d.id}, {"n", d.name}, {"b", d.body}, {"e", d.engine},
                        {"t", d.tank}, {"a", d.armour}};
    e["w"] = nlohmann::json::array();
    for (const std::string& w : d.weapons) e["w"].push_back(w);
    return e;
}

bool Game::airDesignFromJson(const nlohmann::json& e, odair::Design& d) {
    if (!e.is_object()) return false;
    auto str = [&](const char* k, std::string& out, size_t maxLen) {
        if (!e.contains(k)) return true;
        if (!e[k].is_string()) return false;
        out = e[k].get<std::string>();
        return out.size() <= maxLen;
    };
    // A part id is a catalogue id or nothing; anything else is not a design
    // this build can read, and is dropped rather than half-kept.
    auto part = [](const std::string& id, odair::PartKind k) {
        if (id.empty()) return true;
        const odair::Part* p = odair::findPart(id);
        return p && p->kind == k;
    };
    odair::Design out;
    if (!e.contains("id") || !e["id"].is_number_integer()) return false;
    const long long id = e["id"].get<long long>();
    if (id < 1 || id > 100000) return false;
    out.id = (int)id;
    if (!str("n", out.name, 40) || !str("b", out.body, 32) || !str("e", out.engine, 32) ||
        !str("t", out.tank, 32) || !str("a", out.armour, 32))
        return false;
    if (out.armour.empty()) out.armour = "arm_none";
    if (!part(out.body, odair::P_BODY) || !part(out.engine, odair::P_ENGINE) ||
        !part(out.tank, odair::P_TANK) || !part(out.armour, odair::P_ARMOUR))
        return false;
    if (e.contains("w")) {
        if (!e["w"].is_array() || e["w"].size() > (size_t)odair::kMaxSlots) return false;
        for (const auto& w : e["w"]) {
            if (!w.is_string()) return false;
            std::string id2 = w.get<std::string>();
            if (!part(id2, odair::P_WEAPON)) return false;
            out.weapons.push_back(std::move(id2));
        }
    }
    d = std::move(out);
    return true;
}

bool Game::airDesignInUse(int countryId, int designId) const {
    for (const auto& [pid, sq] : m_provinceAircraft)
        for (const odair::Squadron& s : sq)
            if (s.countryId == countryId && s.designId == designId && s.count > 0) return true;
    for (const odair::Order& o : m_airOrders)
        if (o.countryId == countryId && o.designId == designId) return true;
    return false;
}

std::string Game::saveAirDesign(int countryId, odair::Design d, int* idOut) {
    if (countryId <= 0 || !m_countries.getCountry(countryId)) return "No country";
    if (d.weapons.size() > (size_t)odair::kMaxSlots) return "More weapons than the airframe has slots";
    // Empty trailing slots are not part of a design.
    while (!d.weapons.empty() && d.weapons.back().empty()) d.weapons.pop_back();
    const std::string why = odair::designProblem(d, [&](const std::string& r) { return airResearchHas(countryId, r); });
    if (!why.empty()) return why;
    if (d.name.size() > 40) d.name.resize(40);
    auto& list = m_countryAirDesigns[countryId];
    if (d.id > 0) {
        for (odair::Design& e : list) {
            if (e.id != d.id) continue;
            // An aircraft IS its design: changing one that has been built
            // would change every aircraft of it in the field.
            if (airDesignInUse(countryId, d.id)) return "Aircraft of this design exist: save it as a new design";
            e = d;
            if (idOut) *idOut = d.id;
            recordMpAirDesign(countryId, d);
            return "";
        }
        // An id this country has not used: accepted as given, so a client
        // and its host number the same design the same way.
    } else {
        int next = 1;
        for (const odair::Design& e : list) next = std::max(next, e.id + 1);
        d.id = next;
    }
    if (list.size() >= 64) return "Too many designs: delete one first";
    if (d.name.empty()) {
        const odair::Stats s = odair::designStats(d);
        d.name = std::string(odair::className(s.cls)) + " " + std::to_string(d.id);
    }
    list.push_back(d);
    if (idOut) *idOut = d.id;
    recordMpAirDesign(countryId, d);
    return "";
}

void Game::recordMpAirDesign(int countryId, const odair::Design& d) {
    if (countryId != m_playerCountryId || !mpIsClient()) return;
    MpAirOp op;
    op.op = "design";
    op.design = d;
    m_mpAirOps.push_back(op);
}

bool Game::deleteAirDesign(int countryId, int designId) {
    auto it = m_countryAirDesigns.find(countryId);
    if (it == m_countryAirDesigns.end() || airDesignInUse(countryId, designId)) return false;
    auto& v = it->second;
    const size_t before = v.size();
    v.erase(std::remove_if(v.begin(), v.end(), [&](const odair::Design& d) { return d.id == designId; }), v.end());
    const bool gone = v.size() != before;
    if (v.empty()) m_countryAirDesigns.erase(it);
    if (gone && countryId == m_playerCountryId && mpIsClient()) {
        MpAirOp op;
        op.op = "delete_design";
        op.id = designId;
        m_mpAirOps.push_back(op);
    }
    return gone;
}

int Game::aircraftBasedAt(int pid) const {
    auto it = m_provinceAircraft.find(pid);
    if (it == m_provinceAircraft.end()) return 0;
    int n = 0;
    for (const odair::Squadron& s : it->second) n += std::max(0, s.count);
    return n;
}

int Game::aircraftOrderedFor(int pid) const {
    int n = 0;
    for (const odair::Order& o : m_airOrders) if (o.pid == pid) n += o.quantity;
    return n;
}

// i18n-begin: in English for the AI and the host, translated where it is drawn
std::string Game::airOrderProblem(int countryId, int designId, int qty, int pid, float* costOut) const {
    if (costOut) *costOut = 0.0f;
    const odair::Design* d = airDesign(countryId, designId);
    if (!d) return "No such design";
    if (qty < 1 || qty > odair::kMaxOrderQuantity) return "Order between 1 and 60";
    const std::string why = odair::designProblem(*d, [&](const std::string& r) { return airResearchHas(countryId, r); });
    if (!why.empty()) return why;
    const odair::Stats s = odair::designStats(*d);
    const float cost = s.cost * (float)qty;
    if (costOut) *costOut = cost;
    const Province* p = m_provinces.getProvinceById(pid);
    if (!p || p->countryId != countryId) return "Not your airfield";
    const odair::Structure* st = airStructureAt(pid);
    if (!st || st->kind != odair::AIRFIELD) return "No airfield there";
    if (!odair::usable(*st)) return "The airfield is out of service";
    if (st->level < s.airfieldLevel)
        return s.airfieldLevel >= 3 ? "Needs a level 3 airfield" : "Needs a level 2 airfield";
    const int room = odair::airfieldCapacity(st->level) - aircraftBasedAt(pid) - aircraftOrderedFor(pid);
    if (qty > room) return room > 0 ? TextFormat("Room for %d more there", room) : "The airfield is full";
    const Country* c = m_countries.getCountry(countryId);
    if (!c || c->treasury < cost) return "Not enough money";
    return "";
}
// i18n-end

int Game::airDesignForRole(int countryId, odair::Role r) {
    if (r >= odair::R_COUNT || !m_countries.getCountry(countryId)) return 0;
    const std::string name = std::string(odair::roleNoun(r)) + " Mk 1";
    if (auto it = m_countryAirDesigns.find(countryId); it != m_countryAirDesigns.end())
        for (const odair::Design& d : it->second)
            if (d.name == name) return d.id;
    odair::Design d;
    auto has = [&](const std::string& rid) { return airResearchHas(countryId, rid); };
    if (!odair::autoDesign(r, has, d)) return 0;
    d.name = name;
    int id = 0;
    return saveAirDesign(countryId, d, &id).empty() ? id : 0;
}

bool Game::queueAirOrder(int countryId, int designId, int qty, int pid) {
    odair::Order o;
    if (!prepareAirOrder(countryId, designId, qty, pid, o)) return false;
    addAirOrder(o);
    return true;
}

bool Game::prepareAirOrder(int countryId, int designId, int qty, int pid, odair::Order& o) {
    float cost = 0.0f;
    if (!airOrderProblem(countryId, designId, qty, pid, &cost).empty()) return false;
    auto it = m_countries.getAll().find(countryId);
    if (it == m_countries.getAll().end()) return false;
    it->second.treasury -= cost;
    const odair::Stats s = odair::designStats(*airDesign(countryId, designId));
    o = odair::Order{};
    o.id = m_nextAirOrderId++;
    o.countryId = countryId;
    o.designId = designId;
    o.quantity = qty;
    o.pid = pid;
    o.turnsLeft = odair::orderTurns(s.buildTurns, qty);
    o.paid = cost;
    return true;
}

void Game::addAirOrder(const odair::Order& o) {
    m_airOrders.push_back(o);
    invalidateIncomeCache();
    if (o.countryId == m_playerCountryId && mpIsClient()) {
        MpAirOp op;
        op.op = "order";
        op.id = o.designId; op.qty = o.quantity; op.pid = o.pid; op.order = o.id;
        m_mpAirOps.push_back(op);
    }
}

// Park `qty` of a design at `pid`, joining the squadron already there.
static void landAircraft(std::unordered_map<int, std::vector<odair::Squadron>>& based, int pid, int countryId,
                         int designId, int qty) {
    auto& sq = based[pid];
    auto s = std::find_if(sq.begin(), sq.end(), [&](const odair::Squadron& x) {
        return x.countryId == countryId && x.designId == designId;
    });
    if (s == sq.end()) sq.push_back({countryId, designId, qty});
    else s->count += qty;
}

// Take `qty` of a design off `pid`'s apron. The caller has checked they are there.
static void liftAircraft(std::unordered_map<int, std::vector<odair::Squadron>>& based, int pid, int countryId,
                         int designId, int qty) {
    auto it = based.find(pid);
    if (it == based.end()) return;
    auto& v = it->second;
    for (odair::Squadron& s : v)
        if (s.countryId == countryId && s.designId == designId) s.count -= qty;
    v.erase(std::remove_if(v.begin(), v.end(), [](const odair::Squadron& s) { return s.count <= 0; }), v.end());
    if (v.empty()) based.erase(it);
}

bool Game::cancelAirOrder(int countryId, int orderId) {
    for (auto it = m_airOrders.begin(); it != m_airOrders.end(); ++it) {
        if (it->id != orderId || it->countryId != countryId) continue;
        auto c = m_countries.getAll().find(countryId);
        if (c != m_countries.getAll().end()) c->second.treasury += it->paid;
        if (it->fromPid > 0) {
            // A recalled rebase lands back where it took off -- unless that
            // field has been lost meanwhile, and then, like everything else
            // caught without an airfield, it is gone.
            const Province* p = m_provinces.getProvinceById(it->fromPid);
            const odair::Structure* st = airStructureAt(it->fromPid);
            if (p && p->countryId == countryId && st && st->kind == odair::AIRFIELD &&
                airDesign(countryId, it->designId))
                landAircraft(m_provinceAircraft, it->fromPid, countryId, it->designId, it->quantity);
        }
        m_airOrders.erase(it);
        invalidateIncomeCache();
        if (countryId == m_playerCountryId && mpIsClient()) {
            // An order placed this very turn never reached the host: un-send
            // it rather than ask the host to cancel an id it never issued.
            auto mine = std::find_if(m_mpAirOps.begin(), m_mpAirOps.end(), [&](const MpAirOp& op) {
                return (op.op == "order" || op.op == "rebase") && op.order == orderId;
            });
            if (mine != m_mpAirOps.end()) {
                m_mpAirOps.erase(mine);
            } else {
                MpAirOp op;
                op.op = "cancel";
                op.id = orderId;
                m_mpAirOps.push_back(op);
            }
        }
        return true;
    }
    return false;
}

// ── REBASING AND SCRAPPING ──
//
// A player asked how to move aircraft to another airfield, and whether they
// could be scrapped. Neither existed: an aircraft stayed where it was built
// until it was shot down or its field was taken. A rebase is an Order with
// fromPid set and nothing paid, so delivery, the lost-airfield rule, the
// field's room, the save and the fog filter are all the production queue's
// own. It is a one-way ferry flight, so the design's whole range counts, and
// a neighbouring field is always in reach, as for missions.
// i18n-begin: in English for the host, translated where it is drawn
std::string Game::airRebaseProblem(int countryId, int fromPid, int designId, int qty, int toPid) const {
    const odair::Design* d = airDesign(countryId, designId);
    if (!d) return "No such design";
    if (qty < 1 || qty > odair::kMaxOrderQuantity) return "Order between 1 and 60";
    if (fromPid == toPid) return "Pick another airfield";
    if (qty > aircraftAvailable(fromPid, countryId, designId)) return "Not that many aircraft free there";
    const Province* p = m_provinces.getProvinceById(toPid);
    if (!p || p->countryId != countryId) return "Not your airfield";
    const odair::Structure* st = airStructureAt(toPid);
    if (!st || st->kind != odair::AIRFIELD) return "No airfield there";
    if (!odair::usable(*st)) return "The airfield is out of service";
    const odair::Stats s = odair::designStats(*d);
    if (st->level < s.airfieldLevel)
        return s.airfieldLevel >= 3 ? "Needs a level 3 airfield" : "Needs a level 2 airfield";
    const int room = odair::airfieldCapacity(st->level) - aircraftBasedAt(toPid) - aircraftOrderedFor(toPid);
    if (qty > room) return room > 0 ? TextFormat("Room for %d more there", room) : "The airfield is full";
    // A neighbouring field is in reach whatever the centres say, so a missing
    // centre counts as infinitely far rather than refusing outright. And
    // patrol=true measures against half the range it is given: twice the
    // range is the whole of it, one way.
    float lo1 = 0, la1 = 0, lo2 = 0, la2 = 0;
    const float km = provinceLonLat(fromPid, lo1, la1) && provinceLonLat(toPid, lo2, la2)
                         ? odair::greatCircleKm(lo1, la1, lo2, la2) : 1e9f;
    if (!airReaches(fromPid, toPid, km, s.range * 2.0f, true)) return "Out of range";
    return "";
}
// i18n-end

bool Game::rebaseAircraft(int countryId, int fromPid, int designId, int qty, int toPid) {
    if (!airRebaseProblem(countryId, fromPid, designId, qty, toPid).empty()) return false;
    liftAircraft(m_provinceAircraft, fromPid, countryId, designId, qty);
    odair::Order o;
    o.id = m_nextAirOrderId++;
    o.countryId = countryId;
    o.designId = designId;
    o.quantity = qty;
    o.pid = toPid;
    o.fromPid = fromPid;
    o.turnsLeft = 1;
    m_airOrders.push_back(o);
    invalidateIncomeCache();
    if (countryId == m_playerCountryId && mpIsClient()) {
        MpAirOp op;
        op.op = "rebase";
        op.id = designId; op.qty = qty; op.pid = toPid; op.from = fromPid; op.order = o.id;
        m_mpAirOps.push_back(op);
    }
    return true;
}

int Game::scrapAircraft(int countryId, int pid, int designId, int qty) {
    // Only aircraft not committed to a mission: a package already planned
    // keeps the aircraft it was planned with.
    const int n = std::min(qty, aircraftAvailable(pid, countryId, designId));
    if (n <= 0) return 0;
    liftAircraft(m_provinceAircraft, pid, countryId, designId, n);
    invalidateIncomeCache();
    if (countryId == m_playerCountryId && mpIsClient()) {
        MpAirOp op;
        op.op = "scrap";
        op.id = designId; op.qty = n; op.pid = pid;
        m_mpAirOps.push_back(op);
    }
    return n;
}

void Game::addAircraftUpkeep(std::unordered_map<int, float>& into) const {
    for (const auto& [pid, sq] : m_provinceAircraft)
        for (const odair::Squadron& s : sq) {
            if (s.count <= 0) continue;
            const odair::Design* d = airDesign(s.countryId, s.designId);
            if (d) into[s.countryId] += odair::designStats(*d).upkeep * (float)s.count;
        }
}

float Game::aircraftUpkeepRequired(int countryId) const {
    if (m_provinceAircraft.empty()) return 0.0f;
    std::unordered_map<int, float> m;
    addAircraftUpkeep(m);
    auto it = m.find(countryId);
    return it == m.end() ? 0.0f : it->second;
}

void Game::processAirProduction() {
    if (m_airOrders.empty() && m_provinceAircraft.empty()) return;

    // ── AIRCRAFT CAUGHT ON THE GROUND ──
    //
    // An airfield that changed hands, or stopped being an airfield, takes its
    // aircraft with it: there is nowhere for them to go until Phase 4 gives
    // them missions to fly out on. An ally's airfield does not shelter them
    // either -- they belong to the field they were built at.
    for (auto it = m_provinceAircraft.begin(); it != m_provinceAircraft.end();) {
        const Province* p = m_provinces.getProvinceById(it->first);
        const odair::Structure* st = airStructureAt(it->first);
        auto& v = it->second;
        v.erase(std::remove_if(v.begin(), v.end(), [&](const odair::Squadron& s) {
                    return s.count <= 0 || !p || p->countryId != s.countryId || !st ||
                           st->kind != odair::AIRFIELD || !airDesign(s.countryId, s.designId);
                }),
                v.end());
        if (v.empty()) it = m_provinceAircraft.erase(it);
        else ++it;
    }

    // ── ORDERS ──
    //
    // In the order they were placed, so two orders for one full airfield are
    // settled the same way on every machine.
    std::vector<odair::Order> keep;
    keep.reserve(m_airOrders.size());
    for (odair::Order& o : m_airOrders) {
        const Province* p = m_provinces.getProvinceById(o.pid);
        const odair::Structure* st = airStructureAt(o.pid);
        if (!p || p->countryId != o.countryId || !st || st->kind != odair::AIRFIELD ||
            !airDesign(o.countryId, o.designId))
            continue;   // the airfield is lost, and the money -- or the rebasing aircraft -- with it
        if (!odair::usable(*st)) { keep.push_back(o); continue; }   // paused, not lost
        if (--o.turnsLeft > 0) { keep.push_back(o); continue; }
        landAircraft(m_provinceAircraft, o.pid, o.countryId, o.designId, o.quantity);
    }
    m_airOrders = std::move(keep);
    invalidateIncomeCache();
}

void Game::openAirProductionFor(int pid, int page) {
    m_inClaims = m_inEconomy = m_inPolitics = m_inResearch = m_inMonuments = false;
    m_armyBudgetDrag = -1;
    m_inArmyPanel = true;
    m_activeSidebarTab = 6;
    m_armyPanelTab = (page == 1) ? 1 : 2;
    m_airOrderField = pid;
    m_armyPanelScroll = 0;
    if (m_renderer) m_renderer->setPaused(true);
}
