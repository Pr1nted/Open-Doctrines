// Airfields and AA sites: the arithmetic (src/AirStructures.h).
//
// As with the military budget, the first property is the one that keeps every
// existing world unchanged: AT A 100% AIR BUDGET NOTHING WEARS AND NOTHING
// HEALS, and a province with no structure shields nothing.

#include "AirStructures.h"
#include "MilitaryBudget.h"

#include <cmath>
#include <cstdio>
#include <string>

static int g_checks = 0, g_failed = 0;
static void ok(bool c, const std::string& w) {
    ++g_checks; if (c) return; ++g_failed; printf("  FAIL  %s\n", w.c_str());
}
static void section(const char* n) { printf("\n== %s ==\n", n); }
static bool near(float a, float b, float e = 1e-4f) { return std::fabs(a - b) <= e; }

int main() {
    using namespace odair;

    section("at exactly 100% the air budget does nothing");
    {
        ok(budgetWear(1.0f) == 0.0f, "no wear at 100%");
        ok(budgetHeal(1.0f) == 0.0f, "no healing at 100%");
        odmil::Budget b;
        ok(b.air == 1.0f && b.isDefault(), "a fresh budget pays the air force in full");
        b.of(odmil::BRANCH_AIR) = 0.8f;
        ok(!b.isDefault() && b.air == 0.8f && b.army == 1.0f && b.navy == 1.0f,
           "the air branch is its own slider");
    }

    section("wear and repair follow the shortfall and the surplus");
    {
        ok(near(budgetWear(0.5f), kWearAtHalfBudget), "full wear at 50%");
        ok(near(budgetWear(0.75f) * 2.0f, budgetWear(0.5f)), "half the shortfall, half the wear");
        ok(budgetWear(1.2f) == 0.0f, "an overfunded air force does not wear");
        ok(near(budgetHeal(1.5f), kHealAtTopBudget), "full repair at 150%");
        ok(budgetHeal(0.8f) == 0.0f, "an underfunded air force does not heal");
        ok(budgetWear(std::nanf("")) == 0.0f && budgetHeal(std::nanf("")) == 0.0f,
           "a NaN budget neither wears nor heals");
    }

    section("half damage takes a structure out of service");
    {
        Structure s{AIRFIELD, 2, 0.0f};
        ok(usable(s), "intact is usable");
        s.damage = 0.49f; ok(usable(s), "just under half is still usable");
        s.damage = 0.5f;  ok(!usable(s), "at half it is not");
        ok(!usable(Structure{}), "nothing is not usable");
        ok(clampDamage(-1.0f) == 0.0f && clampDamage(9.0f) == 1.0f && clampDamage(std::nanf("")) == 0.0f,
           "damage stays in 0..1");
    }

    section("prices");
    {
        ok(buildCost(AIRFIELD, 1) < buildCost(AIRFIELD, 2) && buildCost(AIRFIELD, 2) < buildCost(AIRFIELD, 3),
           "each airfield level costs more");
        ok(buildCost(AA, 0) == 0.0f && buildCost(AA, 4) == 0.0f && buildCost(NONE, 1) == 0.0f,
           "no price outside 1..3, or for nothing");
        ok(buildTurns(AIRFIELD, 1) > 0 && buildTurns(AA, 3) > 0, "every level takes time");
        ok(repairCost(Structure{AIRFIELD, 3, 0.0f}) == 0.0f, "nothing to repair, nothing to pay");
        ok(near(repairCost(Structure{AIRFIELD, 3, 0.5f}), buildCost(AIRFIELD, 3) * 0.5f * kRepairShare),
           "repair is a share of the level's price, by damage");
        ok(upkeep(Structure{AA, 3, 0.0f}) > upkeep(Structure{AA, 1, 0.0f}), "a bigger site costs more to run");
        ok(upkeep(Structure{}) == 0.0f, "nothing costs nothing");
    }

    section("AA: reach, chance, and how shields combine");
    {
        ok(aaReachSteps(1) == 0 && aaReachSteps(2) == 1 && aaReachSteps(3) == 2,
           "level 1 covers its province, level 3 two rings out");
        ok(aaInterceptChance(Structure{AA, 3, 0.0f}) > aaInterceptChance(Structure{AA, 1, 0.0f}),
           "a bigger battery stops more");
        ok(aaInterceptChance(Structure{AA, 2, 0.3f}) < aaInterceptChance(Structure{AA, 2, 0.0f}),
           "a damaged battery stops less");
        ok(aaInterceptChance(Structure{AA, 3, 0.6f}) == 0.0f, "an out-of-service battery stops nothing");
        ok(aaInterceptChance(Structure{AIRFIELD, 3, 0.0f}) == 0.0f, "an airfield is not a gun");
        ok(combineShield(0.0f, 0.0f) == 0.0f, "no shield and no shield is no shield");
        ok(near(combineShield(0.5f, 0.0f), 0.5f), "adding nothing changes nothing");
        ok(near(combineShield(0.5f, 0.5f), 0.75f), "two halves stop three quarters, not all of it");
        ok(combineShield(0.9f, 0.9f) == kShieldCap, "capped, like the monument's own check");
    }

    section("AA shoots at aircraft, not shells");
    {
        ok(airDelivered("napalm") && airDelivered("carpet"), "napalm and carpet bombing are aircraft");
        ok(!airDelivered("mortar") && !airDelivered("heavy") && !airDelivered("light"), "shells are not");
        ok(!airDelivered("nuclear") && !airDelivered(""), "nor is a missile, nor nothing");
    }

    section("names round-trip");
    {
        ok(kindFromKey(kindKey(AIRFIELD)) == AIRFIELD && kindFromKey(kindKey(AA)) == AA, "both kinds");
        ok(kindFromKey("tank") == NONE, "an unknown key is nothing, not an airfield");
    }

    printf("\n%d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
