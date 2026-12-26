// The rule each troop kind has of its own, on a real map.
//
//   TroopRulesTest <data-dir>
//
// Home guard, breakthrough, exploitation and air supply (BuildCosts.h, ONE RULE
// PER KIND) each fire only when somebody fields that kind, and the shipped AI
// fields almost none of them: four maps of eighty turns raised 4% militia and
// nothing else. So play cannot show the rules work -- armour reached its push
// twice in those games and held both times, which a broken rule would also do.
// This sets each situation up directly and asserts the outcome.
//
// It runs against the SERVER build (no GL), like OrderValidationTest, which is
// what lets it load the 1914 map and resolve a real move order.

#include "../src/Game.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace {
int failures = 0;
void check(bool ok, const std::string& what) {
    printf("  %-66s %s\n", what.c_str(), ok ? "ok" : "FAILED");
    if (!ok) failures++;
}
bool near(double a, double b, double tol = 1e-9) { return std::fabs(a - b) <= tol * std::max(1.0, std::fabs(b)); }
}  // namespace

/** Friend of Game -- see the declaration there. */
struct TroopRulesTest {
    Game game;
    int A = 0, B = 0;            // attacker and defender
    int pa = 0, pb = 0, pc = 0;  // A's province, B's frontier, B's province behind it

    bool load(const std::string& dataDir) {
        game.m_headless = true;
        game.m_dataDir = dataDir;
        if (!game.loadFromODM(dataDir + "STDmaps/1914.odmap")) return false;
        game.loadGameDataStep1();
        game.loadGameDataStep2();
        if (game.m_provinceNeighbors.empty()) game.ensureProvinceNeighbors();
        return !game.m_provinceNeighbors.empty();
    }

    int owner(int pid) {
        const Province* p = game.m_provinces.getProvinceById(pid);
        return p ? p->countryId : 0;
    }
    bool real(int cid) { return cid > 0 && cid != Game::UNC_CID && cid != Game::BLC_CID; }
    const std::vector<int>& around(int pid) { return game.m_provinceNeighbors[pid]; }

    /// pa (A) borders pb (B); pc (B) borders pb and not pa. The first such
    /// triple, in id order, between two countries that are not allied.
    bool findFront() {
        std::vector<int> ids;
        for (const auto& [pid, p] : game.m_provinces.getAllProvinces()) ids.push_back(pid);
        std::sort(ids.begin(), ids.end());
        for (int a : ids) {
            const int ca = owner(a);
            if (!real(ca)) continue;
            for (int b : around(a)) {
                const int cb = owner(b);
                if (!real(cb) || cb == ca || game.alliedCids(ca, cb)) continue;
                for (int c : around(b)) {
                    if (c == a || owner(c) != cb || game.provincesAdjacent(a, c)) continue;
                    A = ca; B = cb; pa = a; pb = b; pc = c;
                    return true;
                }
            }
        }
        return false;
    }

    void clearArmies(int pid) { game.m_provinceArmies.erase(pid); }
    void put(int pid, int cid, TroopType t, int n) { game.m_provinceArmies[pid].push_back({cid, n, t}); }
    long long men(int pid, int cid, int type = -1) {
        long long n = 0;
        auto it = game.m_provinceArmies.find(pid);
        if (it == game.m_provinceArmies.end()) return 0;
        for (const auto& u : it->second)
            if (u.countryId == cid && (type < 0 || (int)u.type == type)) n += u.count;
        return n;
    }

    /// Every province of B next to pb except pc, held by a garrison no push
    /// could beat, so the only push on offer is the one into pc.
    void wallOff() {
        for (int n : around(pb))
            if (n != pc && owner(n) == B) { clearArmies(n); put(n, B, TROOP_LINE, 50000000); }
    }

    void march(int cid, int from, int to) {
        PendingMoveOrder mo;
        mo.fromProvince = from; mo.toProvince = to; mo.pct = 100; mo.countryId = cid;
        game.m_pendingMoveOrders.push_back(mo);
        game.processArmyMovement(cid);
    }

    // Snapshot of the board around the front, so each case starts clean.
    std::unordered_map<int, std::vector<ArmyUnit>> armies;
    std::unordered_map<int, int> owners;
    void save() {
        armies = game.m_provinceArmies;
        for (int p : {pa, pb, pc}) owners[p] = owner(p);
    }
    void restore() {
        game.m_provinceArmies = armies;
        for (auto [p, c] : owners)
            if (owner(p) != c) game.m_provinces.getProvinceById(p)->countryId = c;
        game.m_battles.clear();
        game.m_pendingMoveOrders.clear();
    }

    bool war(const std::string& isoA, const std::string& isoB) {
        game.declareWar(isoA, isoB, /*chainGuarantees=*/false);
        return game.atWarCids(A, B);
    }

    void exploitation() {
        printf("\n== mechanised: exploitation ==\n");
        // All armour, plenty of it, into an empty frontier with an empty
        // province behind it.
        restore(); wallOff();
        clearArmies(pa); clearArmies(pb); clearArmies(pc);
        put(pa, A, TROOP_MECHANISED, 200000);
        const long long before = game.m_exploitations;
        march(A, pa, pb);
        check(owner(pb) == A, "the move order takes the frontier");
        check(game.m_exploitations == before + 1, "the armour pushes once");
        check(owner(pc) == A, "and takes the province behind it the same turn");
        check(men(pc, A, TROOP_MECHANISED) > 0 && men(pb, A, TROOP_MECHANISED) == 0,
              "the tanks stand in the second province, none left behind");

        // The same with line infantry: no push.
        restore(); wallOff();
        clearArmies(pa); clearArmies(pb); clearArmies(pc);
        put(pa, A, TROOP_LINE, 200000);
        const long long b2 = game.m_exploitations;
        march(A, pa, pb);
        check(owner(pb) == A && owner(pc) == B && game.m_exploitations == b2,
              "line infantry take the frontier and stop");

        // A line the armour cannot break behind the frontier: it holds. Few
        // tanks against armour behind a level-5 fort. (Not "many defenders":
        // the frontage caps how many count, and on this front the defender is
        // also short of supply, so 200,000 tanks break almost anything here --
        // which is the resolver being right, not the rule being wrong.)
        restore(); wallOff();
        clearArmies(pa); clearArmies(pb); clearArmies(pc);
        put(pa, A, TROOP_MECHANISED, 5000);
        put(pc, B, TROOP_MECHANISED, 1000000);
        const int fortWas = game.m_provinceIndustry[pc].fortification;
        game.m_provinceIndustry[pc].fortification = 5;
        const long long b3 = game.m_exploitations;
        march(A, pa, pb);
        check(owner(pb) == A && owner(pc) == B && game.m_exploitations == b3,
              "armour does not push into a line it cannot break");
        check(game.battleAt(pc, A) == nullptr, "and opens no battle there");
        check(men(pb, A, TROOP_MECHANISED) > 0, "it stays where it won");
        game.m_provinceIndustry[pc].fortification = fortWas;
    }

    void homeGuard() {
        printf("\n== militia: home guard ==\n");
        restore();
        ForceComposition atk; atk.add(TROOP_LINE, 1000);
        auto defPower = [&](int cid, TroopType t) {
            clearArmies(pb); put(pb, cid, t, 1000);
            return game.weighAssault(A, pb, atk, false).defPower;
        };
        // Any third country not allied to A stands in for "militia abroad".
        int C = 0;
        for (const auto& [cid, c] : game.m_countries.getAll())
            if (real(cid) && cid != A && cid != B && !game.alliedCids(A, cid)) { C = cid; break; }
        const double def = troopCost(TROOP_MILITIA).def;
        const double home = defPower(B, TROOP_MILITIA) / defPower(B, TROOP_LINE);
        const double abroad = C ? defPower(C, TROOP_MILITIA) / defPower(C, TROOP_LINE) : 0.0;
        check(near(home, def * MILITIA_HOME_DEF), "militia in their own province: x1.30 on their defence");
        check(C && near(abroad, def * MILITIA_ABROAD_DEF), "militia in somebody else's: x0.80");
    }

    void breakthrough() {
        printf("\n== assault infantry: breakthrough ==\n");
        restore();
        clearArmies(pb); put(pb, B, TROOP_LINE, 1000);
        game.m_provinceIndustry[pb].fortification = 4;     // +40%
        ForceComposition line, assault, half;
        line.add(TROOP_LINE, 1000);
        assault.add(TROOP_ASSAULT, 1000);
        half.add(TROOP_LINE, 1000); half.add(TROOP_ASSAULT, 1000);
        const double vsLine = game.weighAssault(A, pb, line, false).defPower;
        const double vsAssault = game.weighAssault(A, pb, assault, false).defPower;
        const double vsHalf = game.weighAssault(A, pb, half, false).defPower;
        check(near(vsAssault / vsLine, 1.20 / 1.40), "all assault: the fort counts half (+20% not +40%)");
        const double share = troopCost(TROOP_ASSAULT).atk / (troopCost(TROOP_ASSAULT).atk + 1.0);
        // The fort is a float in the resolver, so a share that is not a round
        // number lands within float precision, not to the bit.
        check(near(vsHalf / vsLine, (1.0 + 0.40 * (1.0 - 0.5 * share)) / 1.40, 1e-6),
              "a mixed attack: by assault's share of the power");
        game.m_provinceIndustry[pb].fortification = 0;
        check(near(game.weighAssault(A, pb, assault, false).defPower,
                   game.weighAssault(A, pb, line, false).defPower),
              "no fort, nothing to ignore");
    }

    void airSupply() {
        printf("\n== paratroopers: air supply ==\n");
        restore();
        // A province of B that A's supply does not fully reach.
        int far = 0;
        std::vector<int> ids;
        for (const auto& [pid, p] : game.m_provinces.getAllProvinces())
            if (p.countryId == B) ids.push_back(pid);
        std::sort(ids.begin(), ids.end());
        for (int pid : ids)
            if (game.supplyFactor(A, pid) < 0.99f) { far = pid; break; }
        check(far != 0, "a province beyond A's full supply exists");
        if (!far) return;
        ForceComposition paras, line;
        paras.add(TROOP_PARATROOPER, 1000);
        line.add(TROOP_LINE, 1000);
        const double overland = game.weighAssault(A, far, paras, false).atkSupply;
        game.m_assaultFromAir = true;
        const double dropped = game.weighAssault(A, far, paras, false).atkSupply;
        const double lineDropped = game.weighAssault(A, far, line, false).atkSupply;
        game.m_assaultFromAir = false;
        check(overland < 0.99, "paratroopers marching there are short of supply");
        check(near(dropped, 1.0), "dropped there, they fight at full supply");
        check(near(lineDropped, overland), "the flag lifts paratroopers only");
    }
};

int main(int argc, char** argv) {
    const std::string dataDir = argc > 1 ? std::string(argv[1]) : std::string("data/");
    static TroopRulesTest t;
    if (!t.load(dataDir)) { printf("could not load %sSTDmaps/1914.odmap\n", dataDir.c_str()); return 1; }
    if (!t.findFront()) { printf("no front found on the 1914 map\n"); return 1; }
    const Country* a = t.game.m_countries.getCountry(t.A);
    const Country* b = t.game.m_countries.getCountry(t.B);
    printf("front: %s %d -> %s %d -> %d\n", a->isoA3.c_str(), t.pa, b->isoA3.c_str(), t.pb, t.pc);
    if (!t.war(a->isoA3, b->isoA3)) { printf("declareWar did not make a war\n"); return 1; }
    t.save();
    t.exploitation();
    t.homeGuard();
    t.breakthrough();
    t.airSupply();
    printf("\n%s\n", failures ? "FAILED" : "all ok");
    return failures ? 1 : 0;
}
