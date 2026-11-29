// Air missions: the rules (src/AirMissions.h).
//
// Losses are fractions and must stay fractions; a package that does not fit
// a mission is refused before anything is rolled; and the same losses always
// fall on the same aircraft.

#include "AirMissions.h"

#include <cstdio>
#include <string>

static int g_checks = 0, g_failed = 0;
static void ok(bool c, const std::string& w) {
    ++g_checks; if (c) return; ++g_failed; printf("  FAIL  %s\n", w.c_str());
}
static void section(const char* n) { printf("\n== %s ==\n", n); }

using namespace odair;

int main() {
    // Three designs from the auto-designer, so the test reads real numbers.
    auto all = [](const std::string&) { return true; };
    Design fighter, bomber, transport;
    autoDesign(R_INTERCEPT, all, fighter);  fighter.id = 1;
    autoDesign(R_BOMBING, all, bomber);     bomber.id = 2;
    autoDesign(R_PARADROP, all, transport); transport.id = 3;
    auto designOf = [&](int id) -> const Design* {
        return id == 1 ? &fighter : id == 2 ? &bomber : id == 3 ? &transport : nullptr;
    };

    section("a package is what is in it");
    {
        const PackageStats p = packageStats({{1, 4}, {2, 6}}, designOf);
        ok(p.planes == 10, "ten aircraft");
        ok(p.attack > 0 && p.bombload > 0, "guns from the fighters, bombs from the bombers");
        ok(p.range <= designStats(fighter).range && p.range <= designStats(bomber).range,
           "it flies as far as its shortest-legged aircraft");
        ok(packageStats({{9, 4}}, designOf).planes == 0, "an unknown design is nothing");
        ok(packageStats({{1, 0}}, designOf).planes == 0, "zero aircraft is nothing");
    }

    section("a package has to fit the mission");
    {
        const PackageStats f = packageStats({{1, 4}}, designOf);
        const PackageStats b = packageStats({{2, 4}}, designOf);
        const PackageStats t = packageStats({{3, 4}}, designOf);
        ok(packageProblem(M_PATROL, f).empty(), "fighters patrol");
        ok(!packageProblem(M_PATROL, t).empty(), "transports do not");
        ok(packageProblem(M_BOMB, b).empty() && !packageProblem(M_BOMB, f).empty(), "only bombers bomb");
        ok(packageProblem(M_PARADROP, t).empty() && !packageProblem(M_PARADROP, b).empty(),
           "only transports drop paratroopers");
        ok(packageProblem(M_SHIP_STRIKE, b).empty(), "bombs hit ships too");
        ok(!packageProblem(M_BOMB, PackageStats{}).empty(), "an empty package flies nowhere");
    }

    section("reach");
    {
        ok(greatCircleKm(0, 0, 0, 0) < 1e-3f, "nowhere is no distance");
        const float london_paris = greatCircleKm(-0.13f, 51.51f, 2.35f, 48.86f);
        ok(london_paris > 330 && london_paris < 360, "London to Paris is about 344 km");
        ok(greatCircleKm(179.5f, 0, -179.5f, 0) < 120, "the date line is not a wall");
        ok(strikeInReach(400, 800) && !strikeInReach(401, 800), "a strike flies out and back");
        ok(patrolRadiusKm(100) >= 120 && patrolRadiusKm(1e6f) <= 700, "a patrol's ring is bounded");
    }

    section("losses are fractions");
    {
        ok(groundFireLoss(0, 0) == 0, "no guns, no loss");
        ok(groundFireLoss(0.9f, 0) > groundFireLoss(0.9f, 10), "armour helps");
        ok(groundFireLoss(5.0f, 0) <= 0.5f, "even an absurd shield is capped");
        float pl = 1;
        ok(dogfightLoss(0, 10, 0, pl) == 0 && pl == 0, "no patrol, no fight");
        const float alone = dogfightLoss(50, 0, 0, pl);
        ok(alone > 0 && pl == 0, "an unescorted package is shot at and shoots nothing");
        const float escorted = dogfightLoss(50, 50, 0, pl);
        ok(escorted < alone && pl > 0, "an escort cuts the losses and costs the patrol");
        ok(dogfightLoss(1e9f, 0, 0, pl) <= 0.6f, "a dogfight is never certain death");
        ok(combineLoss(0.5f, 0.5f) == 0.75f, "two halves lose three quarters");
        ok(combineLoss(0.99f, 0.99f) <= kShieldCap, "and no route is certain death");
    }

    section("rolling losses");
    {
        ok(planesLost(10, 0.0f, 0.0f) == 0, "nothing lost at no risk");
        ok(planesLost(10, 0.25f, 0.99f) == 2 && planesLost(10, 0.25f, 0.1f) == 3,
           "2.5 expected is two or three, by the roll");
        ok(planesLost(10, 1.0f, 0.5f) == 10 && planesLost(10, 2.0f, 0.5f) == 10, "never more than there are");
        ok(planesLost(0, 0.5f, 0.0f) == 0, "none from none");
        int sum = 0;
        for (int i = 0; i < 1000; ++i) sum += planesLost(7, 0.3f, (i + 0.5f) / 1000.0f);
        ok(sum >= 2095 && sum <= 2105, "exact in expectation (7 x 0.3 = 2.1)");
    }

    section("spreading losses over a package");
    {
        const std::vector<Flight> f{{1, 6}, {2, 3}, {3, 1}};
        auto s = spreadLosses(f, 5);
        ok(s[0] + s[1] + s[2] == 5, "every loss lands somewhere");
        ok(s[0] >= s[1] && s[1] >= s[2], "bigger flights lose more");
        ok(spreadLosses(f, 5) == s, "and the same way every time");
        auto all10 = spreadLosses(f, 99);
        ok(all10[0] == 6 && all10[1] == 3 && all10[2] == 1, "never more than a flight has");
        auto none = spreadLosses(f, 0);
        ok(none[0] == 0 && none[1] == 0 && none[2] == 0, "no losses, none spread");
    }

    section("what arrives");
    {
        const BombEffect none = bombEffect(0), some = bombEffect(5), lots = bombEffect(500);
        ok(none.troopKillPct == 0 && none.industryHitChance == 0, "no bombs, no damage");
        ok(some.troopKillPct > 0 && some.troopKillPct < lots.troopKillPct, "more bombs, more damage");
        ok(lots.troopKillPct <= 30 && lots.industryHitChance <= 0.8f && lots.parkedLossPct <= 60,
           "and every effect is capped");
        ok(shipDamage(1, 0) > shipDamage(0, 1), "a torpedo is worth more than a bomb against a ship");
        ok(shipDamage(100, 100) == 100, "no more than a ship's health");
        ok(monumentHitChance(0) == 0 && monumentHitChance(1000) <= 0.9f, "a monument strike can miss");
        ok(paratroopers(20) == 2000 && paratroopers(-1) == 0, "paratroopers in hundreds");
    }

    section("names round-trip");
    {
        bool rt = true;
        for (int t = 0; t < M_TYPE_COUNT; ++t) rt &= missionFromKey(missionKey((MissionType)t)) == t;
        ok(rt, "every mission type");
        ok(missionFromKey("kamikaze") == M_TYPE_COUNT, "an unknown one is none");
    }

    printf("\n%d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
