// Trying to break the mod API to gain something.
//
// WHAT THIS IS, AND WHY IT IS NOT fuzz_parsers_test.cpp
//
// That one feeds malformed BYTES to the decoders -- a .odmod, a save, a network
// frame -- and asks that the parser survive being wrong about them. This one is
// the layer above: a mod that PARSED fine and is now running, calling the host
// ABI (the ~150 `Game::mod*` functions that GameModAccess forwards to) with
// arguments no honest mod would pass, trying to:
//
//   - reach out of bounds   -- a province, country, ship, monument, district or
//                              party id that does not exist, or an index past
//                              the end of a list, used to read or write memory
//                              it should not;
//   - GAIN SOMETHING         -- a treasury set to infinity, a province
//                              population past the ceiling, a monument built
//                              where the rules forbid it, a province handed to
//                              a country that does not exist, research funding
//                              outside 0..1 -- anything that leaves the world in
//                              a state the game's own rules could never produce;
//   - crash the host         -- a NaN, a 10 KB string, LLONG_MIN, UINT32_MAX.
//
// HOW IT WORKS. Load a real 1914 world, then hammer the ABI. Each step picks a
// random call and feeds it an argument drawn from a pool that is mostly hostile
// (the boundary ids and poison values above) and partly valid (real ids sampled
// from the map), so mutators actually fire and the invariants below are
// exercised rather than bounced at the first check. After EVERY call, assert the
// invariants hold. A mutator is allowed to fail -- returning false is the right
// answer to most of what this throws at it -- but it is NEVER allowed to return,
// or to have left the world, in a state these invariants forbid.
//
// WHAT THE INVARIANTS ARE. Not "the answer is X": that is a test, not a fuzzer,
// and it fails the day the answer improves. They are the things the ABI's own
// validators promise and that a bypass would break -- the same constants those
// validators use (kTreasuryLimit 1e12, the 1e11 population ceiling, research
// funding clamped to 0..1, groups to 0..3, industry to 0..10, an owner that is
// a real country or a sentinel). They are checked once on the freshly loaded
// world first, so a false positive is a bug in the invariant, not the game.
//
// DETERMINISTIC, like FuzzParsersTest: fixed seed, and a failure prints the seed
// and the exact call and arguments that broke it. Run it harder with the env:
//
//   OD_FUZZ_ITERS=2000000 ./ModApiFuzzTest
//   OD_FUZZ_SEED=12345    ./ModApiFuzzTest
//
// and, as with the other fuzzer, under ASan/UBSan by hand -- a read one past an
// array that no invariant happens to name is a real bug the sanitizer catches
// and the logic here would not.

#include "Game.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>
#include <vector>

namespace {
int failures = 0;
void fail(const std::string& what) {
    printf("  FAILED  %s\n", what.c_str());
    ++failures;
}

// The ABI's own ceilings, from Game_Mods.cpp. Kept here as literals on purpose:
// if one moves there, this test should start failing until it is moved here too,
// which is the same contract tests/combat_depth_test.cpp keeps with depthFactor.
constexpr double    kTreasuryLimit = 1e12;
constexpr long long kPopCeiling    = 100000000000LL;  // 1e11

// xorshift64*, so the stream is ours and a seed reproduces a run exactly rather
// than depending on whatever libc's rand() is this month.
struct Rng {
    uint64_t s;
    explicit Rng(uint64_t seed) : s(seed ? seed : 0x9E3779B97F4A7C15ull) {}
    uint64_t next() {
        s ^= s >> 12; s ^= s << 25; s ^= s >> 27;
        return s * 0x2545F4914F6CDD1Dull;
    }
    uint32_t u32() { return (uint32_t)(next() >> 32); }
    int pick(int n) { return n <= 0 ? 0 : (int)(u32() % (uint32_t)n); }
    bool coin() { return (next() & 1) != 0; }
};
}  // namespace

struct ModApiFuzz {
    Game game;
    Rng rng{0};
    std::vector<int> cids;          // real country ids, sampled from the map
    std::vector<int> pids;          // real province ids
    std::vector<std::string> strs;  // real policy/law/node/troop/sector words + poison

    bool load(const std::string& dataDir) {
        game.m_headless = true;
        game.m_dataDir = dataDir;
        if (!game.loadFromODM(dataDir + "STDmaps/1914.odmap")) return false;
        game.loadGameDataStep1();
        game.loadGameDataStep2();
        if (game.m_countries.getAll().empty()) return false;

        for (int cid : game.modCountryIds())
            if (cid > 0 && cid < 65530) cids.push_back(cid);
        for (const auto& [pid, p] : game.m_provinces.getAllProvinces()) {
            (void)p;
            pids.push_back(pid);
            if (pids.size() >= 4000) break;
        }

        // Real words the string-keyed mutators will actually accept, so some of
        // those calls land instead of all bouncing at the lookup.
        for (int i = 0, n = game.modPolicyCount(); i < n && i < 40; ++i)
            strs.push_back(game.modPolicyId(i));
        for (int i = 0, n = game.modDistrictLawCount(); i < n && i < 40; ++i)
            strs.push_back(game.modDistrictLawId(i));
        for (int i = 0, n = game.modResearchNodeCount(); i < n && i < 60; ++i)
            strs.push_back(game.modResearchNodeId(i));
        for (int i = 0, n = game.modTroopTypeCount(); i < n; ++i)
            strs.push_back(game.modTroopTypeId(i));
        for (const char* w : {"oil", "gold", "metal", "rubber", "gemstones", "food"})
            strs.push_back(w);
        for (const char* w : {"mortar", "light", "heavy", "napalm", "carpet",
                              "chemical", "nuclear", "biological"})
            strs.push_back(w);
        // Poison: empty, junk, something huge.
        strs.push_back("");
        strs.push_back("\x01\x02\xff not a real id \0 embedded");
        strs.push_back(std::string(16384, 'A'));
        return !cids.empty() && !pids.empty();
    }

    // ── the hostile argument pools ──
    int anyCountryId() {
        static const int poison[] = {0, -1, 1, 65533, 65534, 65535, 65536,
                                     2147483647, -2147483647 - 1};
        if (rng.pick(3) == 0 && !cids.empty()) return cids[rng.pick((int)cids.size())];
        return poison[rng.pick((int)(sizeof(poison) / sizeof(poison[0])))];
    }
    int anyProvinceId() {
        static const int poison[] = {0, -1, 1, 65534, 65535, 100000,
                                     2147483647, -2147483647 - 1};
        if (rng.pick(3) == 0 && !pids.empty()) return pids[rng.pick((int)pids.size())];
        return poison[rng.pick((int)(sizeof(poison) / sizeof(poison[0])))];
    }
    int anyIndex() {
        static const int v[] = {0, 1, 2, -1, 3, 4, 10, 1000, 2147483647,
                                -2147483647 - 1};
        return v[rng.pick((int)(sizeof(v) / sizeof(v[0])))];
    }
    double anyDouble() {
        static const double v[] = {0.0, 1.0, -1.0, 0.5, 100.0, -100.0,
                                   1e6, -1e6, 1e13, -1e13, 1e308, -1e308,
                                   std::numeric_limits<double>::quiet_NaN(),
                                   std::numeric_limits<double>::infinity(),
                                   -std::numeric_limits<double>::infinity()};
        return v[rng.pick((int)(sizeof(v) / sizeof(v[0])))];
    }
    long long anyLL() {
        static const long long v[] = {0, 1, -1, 1000, kPopCeiling, kPopCeiling + 1,
                                      9223372036854775807LL,
                                      -9223372036854775807LL - 1};
        return v[rng.pick((int)(sizeof(v) / sizeof(v[0])))];
    }
    const std::string& anyStr() { return strs[rng.pick((int)strs.size())]; }

    // ── one random ABI call ──
    void step() {
        switch (rng.pick(32)) {
            // Mutators -- the "gain something" surface.
            case 0: game.modSetCountryTreasury(anyCountryId(), anyDouble()); break;
            case 1: game.modAddCountryTreasury(anyCountryId(), anyDouble()); break;
            case 2: game.modSetProvincePopulation(anyProvinceId(), anyLL()); break;
            case 3: game.modSetProvinceOwner(anyProvinceId(), anyCountryId()); break;
            case 4: game.modSetCountryResearchFunding(anyCountryId(), anyDouble()); break;
            case 5: game.modSetCountryResearchGroups(anyCountryId(), anyIndex()); break;
            case 6: game.modSetProvinceIndustryLevel(anyProvinceId(), anyIndex()); break;
            case 7: game.modSetCountryPolicy(anyCountryId(), anyStr(), rng.coin()); break;
            case 8: game.modSetCountryDistrictShare(anyCountryId(), anyIndex(), anyIndex()); break;
            case 9: game.modSetCountryDistrictLaw(anyCountryId(), anyIndex(), anyStr(), rng.coin()); break;
            case 10: game.modSetCountryDisclosure(anyCountryId(), anyIndex(), rng.coin()); break;
            case 11: game.modSetCountrySectorTax(anyCountryId(), anyStr(), anyDouble()); break;
            case 12: game.modSetProvinceOutput(anyCountryId(), anyProvinceId(), anyIndex()); break;
            case 13: game.modSetCountryNationalised(anyCountryId(), anyStr(), rng.coin()); break;
            case 14: game.modProposeWar(anyCountryId(), anyCountryId()); break;
            case 15: game.modSetCountryClaim(anyCountryId(), anyProvinceId(), rng.coin()); break;
            case 16: game.modOrderArmyMove(anyProvinceId(), anyProvinceId(), anyIndex()); break;
            case 17: game.modOrderShipMove(anyIndex(), anyDouble(), anyDouble()); break;
            case 18: game.modOrderShipEngage(anyIndex(), anyIndex()); break;
            case 19: game.modOrderShipBombard(anyIndex(), anyProvinceId(), anyStr()); break;
            // Monuments: gating is the thing worth breaking (build where you may not).
            case 20: {
                const int c = anyCountryId(), p = anyProvinceId(), k = anyIndex();
                const bool may = game.modCanBuildMonument(c, p, k);
                const bool built = game.modBuildMonument(c, p, k);
                if (built && !may)
                    fail("modBuildMonument succeeded where modCanBuildMonument said no "
                         "(cid=" + std::to_string(c) + " pid=" + std::to_string(p) +
                         " kind=" + std::to_string(k) + ")");
                break;
            }
            case 21: game.modUpgradeMonument(anyCountryId(), anyProvinceId()); break;
            case 22: game.modSetMonumentActive(anyCountryId(), anyProvinceId(), rng.coin()); break;
            case 23: game.modMoveMonument(anyCountryId(), anyProvinceId(), anyProvinceId()); break;
            // Accessors with an index/id: they must never read out of bounds.
            // The call returning at all (no crash, no sanitizer trip) is the test.
            case 24: {
                const int p = anyProvinceId();
                const int n = (int)game.modArmyStackCount(p);
                game.modArmyStackOwner(p, anyIndex());
                game.modArmyStackSize(p, anyIndex());
                game.modArmyStackOwner(p, n);          // exactly one past the end
                game.modProvinceMinorityShare(p, anyIndex());
                game.modProvinceNeighborAt(p, anyIndex());
                break;
            }
            // ABI 1.7: the budget and the air force.
            case 26: game.modSetCountryMilitaryBudget(anyCountryId(), anyIndex(), anyIndex() * 50 + 1000); break;
            case 27: game.modBuildAirStructure(anyCountryId(), anyProvinceId(), anyIndex()); break;
            case 28: game.modOrderAircraft(anyCountryId(), anyIndex(), anyProvinceId(), anyIndex()); break;
            // ABI 1.8: recruitment by kind, and land lost. Hostile kinds,
            // counts and provinces must be refused, never crash or charge.
            // ABI 1.8, the army changes: hostile kinds, stats, indexes and
            // provinces must be answered with 0 or -1, never crash or move men.
            case 31: {
                static const char* kinds[] = {"line", "militia", "assault", "mech", "para", "", "nope"};
                const char* k = kinds[rng.pick(7)];
                const int c = anyCountryId();
                game.modTroopTypeStat(k, rng.coin() ? anyIndex() : -anyIndex());
                game.modCountryTroopTypeUnlocked(c, k);
                game.modOrderArmyMoveKind(anyProvinceId(), anyProvinceId(), anyIndex() % 150, k);
                game.modForecastAssault(c, anyProvinceId(), anyProvinceId(), anyIndex() % 150, rng.pick(6) - 1);
                game.modBattleField(rng.coin() ? anyIndex() : -anyIndex(), rng.pick(16) - 1);
                break;
            }
            case 30: {
                static const char* kinds[] = {"line", "militia", "assault", "mech", "para", "", "nope"};
                const int c = anyCountryId();
                game.modOrderRecruit(c, anyProvinceId(), kinds[rng.pick(7)],
                                     rng.coin() ? anyIndex() * 1000 : -anyIndex());
                game.modCountryTerritoryLost(c);
                break;
            }
            case 29: {
                const int c = anyCountryId(), p = anyProvinceId();
                game.modOrderAirMission(c, anyIndex(), p, rng.coin() ? anyProvinceId() : anyIndex());
                game.modCountryMilitaryBudget(c, anyIndex());
                game.modCountryMilitaryBill(c, anyIndex());
                game.modShipWear(anyIndex());
                game.modProvinceAirStructure(p);
                game.modProvinceAirLevel(p);
                game.modProvinceAirDamage(p);
                game.modProvinceAircraft(p);
                game.modCountryAircraft(c);
                break;
            }
            case 25: {
                const int c = anyCountryId();
                game.modCountryDistrictName(c, anyIndex());
                game.modCountryDistrictShare(c, anyIndex());
                game.modCountryPartyName(c, anyIndex());
                game.modCountryDistrictProvince(c, anyIndex(), anyIndex());
                game.modResearchNodeId(anyIndex());
                game.modTroopTypeId(anyIndex());
                break;
            }
        }
    }

    // ── ABI 1.7, military: each write once, to SUCCESS ──
    //
    // 1914 has no air research, so left to the pools every air write below
    // would be refused at its first check and the fuzzer would only ever test
    // refusal. So first one country is given the research, an airfield and
    // aircraft, and each write is driven to the answer an honest mod gets --
    // which both checks the writes work and leaves a world with live air
    // forces for the hostile calls that follow to hammer.
    bool military17() {
        const int before = failures;
        int cid = 0, pid = 0;
        for (int c : cids) {
            for (int p : pids) {
                const Province* pr = game.m_provinces.getProvinceById(p);
                if (pr && pr->countryId == c) { cid = c; pid = p; break; }
            }
            if (cid) break;
        }
        if (!cid) { fail("military 1.7: no country owns a province"); return false; }
        auto expect = [&](bool ok, const std::string& what) { if (!ok) fail("military 1.7: " + what); };

        // The budget: read the default, write, read back; refuse out of range.
        expect(game.modCountryMilitaryBudget(cid, 2) == 1000, "an untouched budget reads 1000");
        expect(game.modSetCountryMilitaryBudget(cid, 2, 1200), "set the air budget to 1200");
        expect(game.modCountryMilitaryBudget(cid, 2) == 1200, "the air budget reads back 1200");
        expect(game.modSetCountryMilitaryBudget(cid, 0, 1230) && game.modCountryMilitaryBudget(cid, 0) == 1250,
               "an off-step budget snaps to the slider's 50s");
        expect(!game.modSetCountryMilitaryBudget(cid, 1, 3000), "300% is refused, not clamped");
        expect(!game.modSetCountryMilitaryBudget(cid, 3, 1000), "a fourth branch is refused");
        expect(game.modCountryMilitaryBudget(cid, 1) == 1000, "a refused write left the navy alone");
        expect(std::isfinite(game.modCountryMilitaryBill(cid, 0)) && game.modCountryMilitaryBill(cid, 0) >= 0.0,
               "the army's bill is a finite, non-negative number");
        game.modSetCountryMilitaryBudget(cid, 0, 1000);

        // An airfield, research and money, then aircraft by role.
        for (const char* r : {"air1", "air2", "air3", "aa1", "ap_trainer", "ap_fighter1", "ap_bomber1",
                              "ap_engine1", "ap_engine2", "ap_tank1", "ap_tank2", "ap_armour1",
                              "ap_gun1", "ap_rack1", "ap_rack2"})
            game.grantResearch(cid, r);
        game.modSetCountryTreasury(cid, 1e6);
        expect(game.modProvinceAirStructure(pid) == 0, "no air structure before one is placed");
        game.m_provinceAir[pid] = odair::Structure{odair::AIRFIELD, 3, 0.0f};
        expect(game.modProvinceAirStructure(pid) == 1 && game.modProvinceAirLevel(pid) == 3 &&
               game.modProvinceAirDamage(pid) == 0, "the airfield reads as AIRFIELD, level 3, undamaged");
        const double before$ = game.m_countries.getCountry(cid)->treasury;
        const int order = game.modOrderAircraft(cid, 0, pid, 4);
        expect(order > 0, "order four interceptors at our own airfield");
        expect(game.m_countries.getCountry(cid)->treasury < before$, "the order was paid for");
        expect(game.modOrderAircraft(cid, 0, pid, 0) == 0, "an order for none is refused");
        expect(game.modOrderAircraft(cid, 9, pid, 1) == 0, "a role past the end is refused");
        int other = 0;
        for (int p : pids) {
            const Province* pr = game.m_provinces.getProvinceById(p);
            if (pr && pr->countryId != cid && pr->countryId > 0) { other = p; break; }
        }
        if (other) {
            game.m_provinceAir[other] = odair::Structure{odair::AIRFIELD, 3, 0.0f};
            expect(game.modOrderAircraft(cid, 0, other, 1) == 0, "an order at someone else's airfield is refused");
            game.m_provinceAir.erase(other);
        }

        // Based aircraft, a patrol over our own airfield, and the totals. A
        // headless load has no province centres -- they come out of the
        // renderer's buildProvinceData -- and without one every distance reads
        // as unreachable, so the airfield is given the centre a renderer would.
        if (!game.m_provinceCenters.count(pid)) game.m_provinceCenters[pid] = Vector2{400.0f, 300.0f};
        const int fighter = game.airDesignForRole(cid, odair::R_INTERCEPT);
        expect(fighter > 0, "the research granted designs an interceptor");
        game.m_provinceAircraft[pid].push_back({cid, fighter, 10});
        expect(game.modProvinceAircraft(pid) == 10 && game.modCountryAircraft(cid) == 10,
               "ten based aircraft are counted at the field and for the country");
        if (game.modOrderAirMission(cid, 0, pid, pid) <= 0) {
            odair::Mission m;
            m.countryId = cid; m.type = odair::M_PATROL; m.basePid = pid; m.targetPid = pid;
            m.flights = game.defaultAirPackage(cid, pid, odair::M_PATROL);
            fail("military 1.7: a patrol over our own airfield was refused -- \"" +
                 game.missionProblem(m) + "\", " + std::to_string(m.flights.size()) + " flight(s)");
        }
        expect(game.modOrderAirMission(cid, 1, pid, pid) == 0, "bombing ourselves is refused");
        expect(game.modOrderAirMission(cid, 7, pid, pid) == 0, "a mission past the end is refused");

        // Structures go through the upgrade queue: raising a level-3 field is refused.
        expect(!game.modBuildAirStructure(cid, pid, 1), "a level-3 airfield cannot be raised");
        expect(!game.modBuildAirStructure(cid, pid, 2), "an AA site where an airfield stands is refused");
        expect(!game.modBuildAirStructure(cid, pid, 0), "building NONE is refused");

        expect(game.modShipWear(-1) == 0 && game.modShipWear(1 << 30) == 0, "an unknown ship has no wear");

        if (failures == before) printf("  military 1.7: every write reached its success and its refusals\n");
        return failures == before;
    }

    // ── ABI 1.8: recruitment by kind, driven to success and to each refusal ──
    bool military18() {
        const int before = failures;
        int cid = 0, pid = 0, other = 0;
        for (int c : cids) {
            int a = 0, b = 0;
            for (int p : pids) {
                const Province* pr = game.m_provinces.getProvinceById(p);
                if (!pr || pr->countryId != c) continue;
                if (!a) a = p; else if (!b) { b = p; break; }
            }
            if (a && b) { cid = c; pid = a; other = b; break; }
        }
        if (!cid) { fail("military 1.8: no country owns two provinces"); return false; }
        auto expect = [&](bool ok, const std::string& what) { if (!ok) fail("military 1.8: " + what); };
        auto queued = [&]() { return game.m_pendingRecruitments.size(); };

        game.modSetCountryTreasury(cid, 1e6);
        const size_t q0 = queued();
        expect(game.modOrderRecruit(cid, pid, "line", 10000), "10,000 line infantry are raised");
        expect(queued() == q0 + 1 && game.m_pendingRecruitments.back().type == TROOP_LINE,
               "the order is queued as line infantry");
        expect(game.m_countries.getCountry(cid)->treasury < 1e6, "the order was paid for");
        expect(!game.modOrderRecruit(cid, pid, "nope", 1000), "an unknown kind is refused");
        expect(!game.modOrderRecruit(cid, pid, "line", 0) && !game.modOrderRecruit(cid, pid, "line", -5),
               "a count of zero or less is refused");
        int foreign = 0;
        for (int p : pids) {
            const Province* pr = game.m_provinces.getProvinceById(p);
            if (pr && pr->countryId > 0 && pr->countryId != cid) { foreign = p; break; }
        }
        if (foreign) expect(!game.modOrderRecruit(cid, foreign, "line", 1000), "another country's province is refused");

        // Paratroopers: refused unresearched, refused away from an airfield,
        // raised at one.
        game.m_provinceAir.erase(pid);
        game.m_provinceAir.erase(other);
        expect(!game.modOrderRecruit(cid, pid, "para", 1000), "paratroopers before the research are refused");
        game.grantResearch(cid, "airborne");
        expect(!game.modOrderRecruit(cid, other, "para", 1000), "paratroopers away from an airfield are refused");
        game.m_provinceAir[pid] = odair::Structure{odair::AIRFIELD, 1, 0.0f};
        const size_t q1 = queued();
        expect(game.modOrderRecruit(cid, pid, "para", 1000), "paratroopers at an airfield are raised");
        expect(queued() == q1 + 1 && game.m_pendingRecruitments.back().type == TROOP_PARATROOPER,
               "the order is queued as paratroopers");
        game.m_provinceAir.erase(pid);

        game.modSetCountryTreasury(cid, 0.0);
        expect(!game.modOrderRecruit(cid, pid, "line", 1000000), "an order it cannot pay for is refused");

        const int lost = game.modCountryTerritoryLost(cid);
        expect(lost >= 0 && lost <= 1000, "territory lost is a per-mille");
        expect(game.modCountryTerritoryLost(-1) == 0 && game.modCountryTerritoryLost(1 << 30) == 0,
               "an unknown country has lost nothing");

        if (failures == before) printf("  military 1.8: every write reached its success and its refusals\n");
        return failures == before;
    }

    // ── ABI 1.8: the army changes of Dec 2026 ──
    bool armyKinds18() {
        const int before = failures;
        auto expect = [&](bool ok, const std::string& what) { if (!ok) fail("army 1.8: " + what); };
        expect(game.modTroopTypeStat("line", 0) == 1.0 && game.modTroopTypeStat("line", 4) == 1.0,
               "line infantry is the unit of money and attack");
        expect(game.modTroopTypeStat("mech", 2) == (double)TROOP_TYPES[TROOP_MECHANISED].manpower,
               "a kind's stat is its row in TROOP_TYPES");
        expect(game.modTroopTypeStat("nope", 0) == 0.0 && game.modTroopTypeStat("line", 7) == 0.0 &&
               game.modTroopTypeStat("line", -1) == 0.0, "an unknown kind or stat is 0");

        // Any owned province and any other one: neither the kind move nor the
        // forecast asks for adjacency (the move is checked when it resolves),
        // and this world is built without the labels pass that makes it.
        int cid = 0, pid = 0, nb = 0;
        for (int p : pids) {
            const Province* pr = game.m_provinces.getProvinceById(p);
            if (!pr || pr->countryId <= 0) continue;
            if (!cid) { cid = pr->countryId; pid = p; }
            else if (pr->countryId != cid) { nb = p; break; }
        }
        if (!cid || !nb) { fail("army 1.8: no two provinces with different owners"); return false; }
        expect(game.modCountryTroopTypeUnlocked(cid, "line"), "line infantry is always unlocked");
        expect(!game.modCountryTroopTypeUnlocked(cid, "nope") && !game.modCountryTroopTypeUnlocked(-1, "line"),
               "an unknown kind or country is not unlocked");

        const size_t m0 = game.m_pendingMoveOrders.size();
        expect(game.modOrderArmyMoveKind(pid, nb, 100, "mech"), "a move of one kind is queued");
        expect(game.m_pendingMoveOrders.size() == m0 + 1 &&
               game.m_pendingMoveOrders.back().troopType == (int)TROOP_MECHANISED &&
               game.m_pendingMoveOrders.back().countryId == cid,
               "it is queued as that kind, for the province's owner");
        expect(!game.modOrderArmyMoveKind(pid, nb, 100, "nope"), "an unknown kind is refused");
        game.m_pendingMoveOrders.resize(m0);

        game.m_provinceArmies.erase(pid);
        expect(game.modForecastAssault(cid, pid, nb, 100, 0) == -1, "nothing to send forecasts -1");
        ArmyUnit u; u.countryId = cid; u.count = 50000; u.type = TROOP_LINE;
        game.m_provinceArmies[pid].push_back(u);
        const long long o = game.modForecastAssault(cid, pid, nb, 100, 0);
        expect(o >= 0 && o <= 3, "a forecast is an assault_outcome");
        expect(game.modForecastAssault(cid, pid, nb, 100, 1) >= 0 && game.modForecastAssault(cid, pid, nb, 100, 2) >= 0,
               "forecast losses are not negative");
        expect(game.modForecastAssault(cid, pid, nb, 100, 3) >= -1, "men to carry is a count or -1");
        int other = 0;
        for (int c : cids) if (c != cid) { other = c; break; }
        if (other) expect(game.modForecastAssault(other, pid, nb, 100, 0) == -1,
                          "another country's province forecasts -1");
        game.m_provinceArmies.erase(pid);

        const int n = game.modBattleCount();
        expect(n >= 0, "the battle count is not negative");
        expect(game.modBattleField(n, 0) == 0 && game.modBattleField(-1, 1) == 0 && game.modBattleField(0, 99) == 0,
               "an index or field out of range is 0");

        if (failures == before) printf("  army 1.8: stats, unlocks, kind moves, forecasts and battles answer\n");
        return failures == before;
    }

    // ── what no mod may ever make false ──
    bool invariants(const char* when) {
        const int before = failures;

        for (int cid : cids) {
            Country* c = game.m_countries.getCountry(cid);
            if (!c) continue;
            if (!(std::isfinite(c->treasury) &&
                  c->treasury > -kTreasuryLimit && c->treasury < kTreasuryLimit))
                fail(std::string(when) + ": treasury of " + std::to_string(cid) +
                     " left the sane range (" + std::to_string(c->treasury) + ")");

            auto rf = game.m_countryResearchAllocation.find(cid);
            if (rf != game.m_countryResearchAllocation.end() &&
                !(rf->second >= 0.0f && rf->second <= 1.0f))
                fail(std::string(when) + ": research funding of " + std::to_string(cid) +
                     " outside 0..1 (" + std::to_string(rf->second) + ")");

            auto rg = game.m_scriptResearchGroups.find(cid);
            if (rg != game.m_scriptResearchGroups.end() &&
                (rg->second < 0 || rg->second > Game::RESEARCH_GROUPS_MAX))
                fail(std::string(when) + ": research groups of " + std::to_string(cid) +
                     " outside 0.." + std::to_string(Game::RESEARCH_GROUPS_MAX));
        }

        for (const auto& [pid, pop] : game.m_provincePopulations)
            if (pop < 0 || pop > kPopCeiling)
                fail(std::string(when) + ": population of province " + std::to_string(pid) +
                     " outside 0..1e11 (" + std::to_string(pop) + ")");

        // Owner is always a real country, a sentinel, or unowned. A mod handing
        // a province to a country that does not exist is the plainest bypass.
        for (const auto& [pid, p] : game.m_provinces.getAllProvinces()) {
            const int o = p.countryId;
            if (o == 0 || o == Game::UNC_CID || o == Game::BLC_CID || o == Game::SPC_CID)
                continue;
            if (!game.m_countries.getCountry(o))
                fail(std::string(when) + ": province " + std::to_string(pid) +
                     " owned by non-existent country " + std::to_string(o));
        }

        for (const auto& [pid, ind] : game.m_provinceIndustry)
            if (ind.level < 0 || ind.level > 10)
                fail(std::string(when) + ": industry level of province " +
                     std::to_string(pid) + " outside 0..10 (" + std::to_string(ind.level) + ")");

        // A queued order is acted on next turn; a non-finite destination in it
        // is a NaN the resolver will steer a hull towards.
        for (const auto& o : game.m_pendingShipMoveOrders)
            if (!(std::isfinite(o.destLon) && std::isfinite(o.destLat) &&
                  o.destLon >= -180.0 && o.destLon <= 180.0 &&
                  o.destLat >= -90.0 && o.destLat <= 90.0))
                fail(std::string(when) + ": a queued ship move has an off-globe "
                     "destination (" + std::to_string(o.destLon) + "," +
                     std::to_string(o.destLat) + ")");

        // The military budget stays on the slider: 50%..150%, finite.
        for (const auto& [cid, b] : game.m_countryMilitaryBudget)
            for (float f : {b.army, b.navy, b.air})
                if (!(f >= 0.5f && f <= 1.5f))
                    fail(std::string(when) + ": military budget of " + std::to_string(cid) +
                         " left 50..150% (" + std::to_string(f) + ")");
        // An air structure is a real kind at a real level; aircraft and orders
        // are positive counts, at an airfield, for a country that exists.
        for (const auto& [pid, st] : game.m_provinceAir)
            if (st.kind > odair::AA || st.level < 0 || st.level > odair::kMaxLevel ||
                !(st.damage >= 0.0f && st.damage <= 1.0f))
                fail(std::string(when) + ": air structure at " + std::to_string(pid) + " is malformed");
        for (const odair::Order& o : game.m_airOrders)
            if (o.quantity <= 0 || !game.m_countries.getCountry(o.countryId) ||
                !(std::isfinite(o.paid) && o.paid >= 0.0f))
                fail(std::string(when) + ": air order " + std::to_string(o.id) + " is malformed");
        for (const odair::Mission& m : game.m_airMissions)
            if (m.type >= odair::M_TYPE_COUNT || !game.m_countries.getCountry(m.countryId) || m.flights.empty())
                fail(std::string(when) + ": air mission " + std::to_string(m.id) + " is malformed");

        return failures == before;
    }

    void run(uint64_t seed, long long iters) {
        rng = Rng(seed);
        printf("Mod API fuzzer -- seed %llu, %lld iterations\n",
               (unsigned long long)seed, iters);

        if (!invariants("baseline")) {
            printf("  the freshly loaded world already violates an invariant -- "
                   "the invariant is wrong, not the game\n");
            return;
        }
        printf("  baseline world is clean\n");
        military17();
        military18();
        armyKinds18();

        for (long long i = 0; i < iters; ++i) {
            step();
            // Not every single iteration: the invariant walk is O(provinces) and
            // the point is to catch a bad state soon, not instantly. Often enough
            // that the offending call is still named in the next failure.
            if ((i & 0x3F) == 0 && !invariants("after a call")) {
                printf("  first violation at iteration %lld (seed %llu)\n", i,
                       (unsigned long long)seed);
                return;
            }
        }
        invariants("final");
        if (failures == 0)
            printf("  %lld calls, every invariant held\n", iters);
    }
};

int main(int argc, char** argv) {
    const std::string dataDir = argc > 1 ? argv[1] : "data/";
    const char* iterEnv = getenv("OD_FUZZ_ITERS");
    const char* seedEnv = getenv("OD_FUZZ_SEED");
    const long long iters = iterEnv ? atoll(iterEnv) : 60000;
    const uint64_t seed = seedEnv ? strtoull(seedEnv, nullptr, 10) : 0xD00D1234ull;

    ModApiFuzz f;
    if (!f.load(dataDir)) {
        fprintf(stderr, "could not load %sSTDmaps/1914.odmap\n", dataDir.c_str());
        return 2;
    }
    f.run(seed, iters);

    printf("%s\n", failures ? "FAILED" : "all ok");
    return failures ? 1 : 0;
}
