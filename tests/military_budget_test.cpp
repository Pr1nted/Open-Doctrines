// The military budget's arithmetic (src/MilitaryBudget.h).
//
// The property that matters most is the first one: AT 100% EVERY RULE IS
// EXACTLY NOTHING. That is what lets a world where nobody moves a slider be
// the old world to the bit, and it is easy to lose -- one `>=` where a `>`
// belongs and every country in the game starts repairing ships or shedding
// men. So it is checked on every function, not assumed.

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
    using namespace odmil;
    const char* hulls[] = {"boat", "transport", "destroyer", "frigate", "carrier", "battleship", "modhull"};

    section("at exactly 100% nothing happens, on every rule");
    {
        ok(desertionRate(1.0f) == 0.0f, "no desertion at 100%");
        ok(desertionRate(1.0f, 500.0f) == 0.0f, "no desertion at 100% even with a harsh doctrine");
        const OverfundBonus b = overfundBonus(1.0f, 1, 1, 1);
        ok(b.atkPct == 0.0f && b.defPct == 0.0f && b.manpowerPct == 0.0f, "no bonus at 100%");
        ok(navyOverfundAtkPct(1.0f, 50.0f) == 0.0f, "no naval damage bonus at 100%");
        for (const char* h : hulls) {
            ok(shipWear(h, 1.0f, 1000) == 0.0f, std::string("no wear at 100%: ") + h);
            ok(shipRepair(h, 3, 100, 1.5f, 1.0f) == 0, std::string("no repair at 100%: ") + h);
        }
        ok(Budget{}.isDefault(), "a fresh budget is the default");
    }

    section("the slider's range and steps");
    {
        ok(clampFunding(0.0f) == kFundingMin, "below the floor clamps to 50%");
        ok(clampFunding(9.0f) == kFundingMax, "above the ceiling clamps to 150%");
        ok(near(clampFunding(0.93f), 0.95f), "snaps to the nearest 5%");
        ok(clampFunding(std::nanf("")) == 1.0f, "NaN reads as the default, not as poison");
        ok(clampFunding(1.0f) == 1.0f, "100% is exactly representable");
    }

    section("an unpaid army deserts, in proportion to the shortfall");
    {
        ok(near(desertionRate(0.5f), 0.04f), "4% a turn at a 50% budget");
        ok(near(desertionRate(0.75f), 0.02f), "half the shortfall, half the desertion");
        ok(desertionRate(0.95f) < desertionRate(0.9f), "less short, fewer deserters");
        ok(desertionRate(0.5f, -60.0f) < desertionRate(0.5f), "Iron Discipline holds men");
        ok(desertionRate(0.5f, -200.0f) == 0.0f, "a doctrine can stop it but never make it negative");
        ok(desertersFrom(10, 0.04f) == 0, "a stack of ten at 4% loses nobody");
        ok(desertersFrom(100000, 0.04f) == 4000, "100,000 at 4% loses 4,000");
        ok(desertersFrom(0, 0.5f) == 0 && desertersFrom(-5, 0.5f) == 0, "nothing from nothing");
    }

    section("deserters leave unrest where they walked out");
    {
        ok(desertionUnrest(0, 1e6) == 0.0f, "no deserters, no unrest");
        ok(near(desertionUnrest(1000, 1e6), 1.0f), "0.1% of the population is one point");
        ok(desertionUnrest(10000000, 1e6) == kDesertionUnrestCap, "capped: an unpaid army alone cannot start a revolt");
        ok(desertionUnrest(1000, 0.0) <= kDesertionUnrestCap, "an empty province does not divide by zero");
    }

    section("an overpaid army is better, and doctrines decide at what");
    {
        const OverfundBonus top = overfundBonus(1.5f, 1, 1, 1);
        ok(near(top.atkPct, 5.0f) && near(top.defPct, 5.0f) && near(top.manpowerPct, 5.0f),
           "equal thirds: +5% each at 150%");
        const OverfundBonus half = overfundBonus(1.25f, 1, 1, 1);
        ok(near(half.atkPct, 2.5f), "half the surplus, half the bonus");
        const OverfundBonus elite = overfundBonus(1.5f, 4, 1, 1);
        ok(elite.atkPct > elite.defPct && near(elite.atkPct + elite.defPct + elite.manpowerPct, kOverfundPool),
           "a doctrine moves weight without making the pool bigger");
        ok(overfundBonus(3.0f, 1, 1, 1).atkPct == top.atkPct, "past 150% buys nothing more");
        const OverfundBonus zero = overfundBonus(1.5f, 0, 0, 0);
        ok(zero.atkPct == 0 && zero.defPct == 0 && zero.manpowerPct == 0, "no weight anywhere is no bonus, not NaN");
        ok(overfundBonus(0.5f, 1, 1, 1).atkPct == 0.0f, "underfunding never pays a bonus");
    }

    section("hulls wear after their grace, faster the shorter the money");
    {
        ok(shipWear("destroyer", 0.5f, graceTurns("destroyer") - 1) == 0.0f, "no wear inside the grace");
        ok(shipWear("destroyer", 0.5f, graceTurns("destroyer")) > 0.0f, "wear starts when it ends");
        ok(graceTurns("carrier") > graceTurns("boat"), "a carrier lasts longer before the first fault");
        ok(near(shipWear("carrier", 0.75f, 99) * 2.0f, shipWear("carrier", 0.5f, 99)),
           "wear is proportional to the shortfall");
        ok(shipWear("carrier", 0.5f, 99, -30.0f) < shipWear("carrier", 0.5f, 99), "Naval Tradition slows wear");
        ok(shipWear("modhull", 0.5f, 99) > 0.0f, "a mod's hull wears like a small one rather than never");
    }

    section("ports repair by level, and only with a surplus");
    {
        ok(portCanRepair(1, "boat") && portCanRepair(1, "transport"), "level 1 fixes boats");
        ok(!portCanRepair(1, "destroyer") && !portCanRepair(1, "carrier"), "level 1 fixes nothing bigger");
        ok(portCanRepair(2, "destroyer") && portCanRepair(2, "battleship") && !portCanRepair(2, "carrier"),
           "level 2 fixes everything but carriers");
        ok(portCanRepair(3, "carrier"), "level 3 fixes anything");
        ok(!portCanRepair(0, "boat"), "no port, no yard");
        ok(shipRepair("boat", 1, kDockTurnsBeforeRepair - 1, 1.0f, 1.5f) == 0, "not before two turns docked");
        ok(shipRepair("boat", 1, kDockTurnsBeforeRepair, 1.0f, 1.5f) > 0, "from two turns on");
        ok(shipRepair("carrier", 2, 9, 1.5f, 1.5f) == 0, "a carrier in a level 2 port stays broken");
        ok(shipRepair("destroyer", 3, 9, 1.0f, 1.5f) > shipRepair("destroyer", 2, 9, 1.0f, 1.5f),
           "a level 3 yard works faster");
        ok(shipRepair("destroyer", 3, 9, 1.5f, 1.5f) > shipRepair("destroyer", 3, 9, 0.5f, 1.5f),
           "a yard whose own navy is starved works slower");
        ok(shipRepair("destroyer", 3, 9, 1.0f, 1.5f) > shipRepair("destroyer", 3, 9, 1.0f, 1.1f),
           "the better the owner pays, the faster it heals");
        ok(shipRepair("destroyer", 3, 9, 1.5f, 0.9f) == 0, "an underfunded owner gets no repairs anywhere");
        ok(shipRepair("destroyer", 3, 9, 1.0f, 1.5f, 50.0f) > shipRepair("destroyer", 3, 9, 1.0f, 1.5f),
           "Naval Tradition repairs faster");
    }

    section("an overfunded navy hits harder, a little");
    {
        ok(near(navyOverfundAtkPct(1.5f), kNavyOverfundAtkPct), "+10% at 150%");
        ok(navyOverfundAtkPct(1.5f, 5.0f) > navyOverfundAtkPct(1.5f), "a doctrine can raise it");
        ok(navyOverfundAtkPct(0.6f) == 0.0f, "an underfunded navy gets nothing");
    }

    printf("\n%d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
