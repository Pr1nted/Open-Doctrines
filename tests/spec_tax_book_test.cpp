// The sector tax book's rules, without a Game.
//
// tests/policy_rules_test.cpp checks the same rules through Game, which needs
// a world loaded first. This is the part that does not: a target snaps and is
// clamped, the rate in force walks to it, a narrowed ceiling bites at once, and
// a country back at zero leaves nothing behind.

#include "SpecTaxBook.h"

#include <cstdio>
#include <limits>

static int g_checks = 0, g_failed = 0;
static void check(bool ok, const char* what) {
    ++g_checks;
    if (!ok) { ++g_failed; std::printf("FAIL  %s\n", what); }
}

int main() {
    const SpecTaxBook::Room room{30.0f, 30.0f};
    const int oil = 0, gold = 1, cid = 7;

    {
        SpecTaxBook b;
        check(b.countries().empty() && !b.anyInForce(cid), "a new book is empty");
        check(b.setTarget(cid, oil, 33.0f, room) && b.target(cid, oil) == 30.0f,
              "33% snaps to 35 and is held at the 30% ceiling");
        check(b.inForce(cid, oil, room) == 0.0f, "setting a target charges nothing yet");
        check(b.turnsLeft(cid, oil, room) == 15, "30 points at 2 a turn is 15 turns");
        check(!b.setTarget(cid, oil, 31.0f, room), "a target that snaps to the same value is no change");
        check(!b.setTarget(0, oil, 10.0f, room) && !b.setTarget(cid, 5, 10.0f, room),
              "no country 0, no sixth resource");
    }
    {
        SpecTaxBook b;
        b.setTarget(cid, oil, 10.0f, room);
        auto moved = b.advance([&](int) { return room; });
        check(moved.size() == 1 && moved[0] == cid, "advance reports who moved");
        check(b.inForce(cid, oil, room) == SpecTaxBook::kDrift, "one turn is kDrift points");
        for (int i = 0; i < 10; ++i) b.advance([&](int) { return room; });
        check(b.inForce(cid, oil, room) == 10.0f, "and it stops at the target");
        check(b.advance([&](int) { return room; }).empty(), "a book at rest moves nobody");

        // A doctrine narrows the ceiling: the rate in force reads through it at
        // once, while the stored rate and the player's target are kept.
        const SpecTaxBook::Room narrow{5.0f, 5.0f};
        check(b.inForce(cid, oil, narrow) == 5.0f, "a narrower ceiling bites at once");
        check(b.target(cid, oil) == 10.0f && b.storedInForce(cid, oil) == 10.0f,
              "while the choice itself is kept");

        b.setTarget(cid, oil, 0.0f, room);
        for (int i = 0; i < 10; ++i) b.advance([&](int) { return room; });
        check(!b.hasTarget(cid) && !b.anyInForce(cid) && b.countries().empty(),
              "back to zero leaves nothing behind");
    }
    {
        SpecTaxBook b;
        b.setTarget(cid, gold, -20.0f, room);
        b.advance([&](int) { return room; });
        check(b.inForce(cid, gold, room) == -2.0f, "a subsidy walks down the same way");
        check(b.setInForce(cid, gold, -20.0f, room) && b.inForce(cid, gold, room) == -20.0f,
              "setInForce skips the walk");
        check(b.turnsLeft(cid, gold, room) == 0, "and leaves nothing to walk");
    }
    {
        SpecTaxBook b;
        b.load(cid, oil, 500.0f, std::numeric_limits<float>::quiet_NaN(), 60.0f);
        check(b.target(cid, oil) == 60.0f && !b.anyInForce(cid),
              "a loaded rate is held to the widest ceiling, and NaN is nothing");
        b.load(3, gold, 0.0f, 10.0f, 60.0f);
        const auto c = b.countries();
        check(c.size() == 2 && c[0] == 3 && c[1] == cid, "countries() is every holder, ascending");
    }

    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
