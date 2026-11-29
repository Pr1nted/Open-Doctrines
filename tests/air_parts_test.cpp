// Aircraft parts, designs and role fit (src/AirParts.h).
//
// The property the whole mechanic exists for is tested first: NO DESIGN IS
// GOOD AT EVERYTHING. After that, the rules a design has to obey, the
// numbers it derives, and that the auto-designer is deterministic.

#include "AirParts.h"

#include <cstdio>
#include <set>
#include <string>

static int g_checks = 0, g_failed = 0;
static void ok(bool c, const std::string& w) {
    ++g_checks; if (c) return; ++g_failed; printf("  FAIL  %s\n", w.c_str());
}
static void section(const char* n) { printf("\n== %s ==\n", n); }

using namespace odair;

static auto all = [](const std::string&) { return true; };

static Design make(const char* body, const char* engine, const char* tank, const char* armour,
                   std::vector<std::string> w) {
    Design d;
    d.body = body; d.engine = engine; d.tank = tank; d.armour = armour; d.weapons = std::move(w);
    return d;
}

int main() {
    section("the catalogue");
    {
        std::set<std::string> ids;
        bool unique = true, named = true, kinds = true;
        for (const Part& p : kParts) {
            unique &= ids.insert(p.id).second;
            named &= p.name && *p.name;
            kinds &= p.kind < P_KIND_COUNT;
        }
        ok(unique, "part ids are unique");
        ok(named && kinds, "every part has a name and a kind");
        int bodies = 0, maxSlots = 0;
        for (const Part& p : kParts) if (p.kind == P_BODY) { ++bodies; maxSlots = std::max(maxSlots, p.slots); }
        ok(bodies >= 6, "airframes for every class");
        ok(maxSlots <= kMaxSlots, "kMaxSlots bounds every airframe");
        ok(findPart("arm_none") && !*findPart("arm_none")->research, "no armour needs no research");
        ok(findPart("nonsense") == nullptr, "an unknown id is nothing");
    }

    section("no design is good at everything");
    {
        // Every auto-design, for every role, with everything researched.
        float best[R_COUNT][R_COUNT] = {};
        for (int r = 0; r < R_COUNT; ++r) {
            Design d;
            ok(autoDesign((Role)r, all, d), std::string("there is a design for ") + roleKey((Role)r));
            const Stats s = designStats(d);
            for (int q = 0; q < R_COUNT; ++q) best[r][q] = s.fit[q];
        }
        for (int r = 0; r < R_COUNT; ++r) {
            ok(best[r][r] >= 0.55f, std::string("the best ") + roleKey((Role)r) + " design is good at it");
            int strong = 0;
            for (int q = 0; q < R_COUNT; ++q) if (best[r][q] >= 0.5f) ++strong;
            ok(strong <= 3, std::string("the best ") + roleKey((Role)r) + " design is not good at most roles");
        }
        ok(best[R_INTERCEPT][R_BOMBING] < 0.3f, "the best interceptor bombs badly");
        ok(best[R_BOMBING][R_INTERCEPT] < 0.3f, "the best bomber intercepts badly");
        ok(best[R_PARADROP][R_INTERCEPT] == 0.0f, "a transport intercepts nothing");
    }

    section("weight costs speed");
    {
        const Design light = make("body_fighter2", "eng_piston2", "tank_small", "arm_none", {"wpn_hmg", "wpn_hmg"});
        Design heavy = light;
        heavy.weapons = {"wpn_hmg", "wpn_hmg", "wpn_bay"};
        const Stats a = designStats(light), b = designStats(heavy);
        ok(b.weight > a.weight && b.speed < a.speed, "a bomb bay makes a fighter slower");
        ok(b.range < a.range, "and shorter-ranged");
        ok(b.bombload > a.bombload && b.fit[R_BOMBING] > a.fit[R_BOMBING], "but it can bomb now");
    }

    section("a design has to hold together");
    {
        ok(designProblem(make("body_fighter1", "eng_piston1", "tank_small", "arm_none", {"wpn_mg"})).empty(),
           "a plain fighter is fine");
        ok(!designProblem(make("", "eng_piston1", "tank_small", "arm_none", {})).empty(), "no airframe");
        ok(!designProblem(make("body_fighter1", "", "tank_small", "arm_none", {})).empty(), "no engine");
        ok(!designProblem(make("body_fighter1", "eng_piston1", "", "arm_none", {})).empty(), "no tank");
        ok(!designProblem(make("body_fighter1", "wpn_mg", "tank_small", "arm_none", {})).empty(),
           "a gun is not an engine");
        ok(!designProblem(make("body_fighter1", "eng_piston1", "tank_small", "arm_none",
                               {"wpn_mg", "wpn_mg", "wpn_mg"})).empty(),
           "three guns do not fit two slots");
        ok(designProblem(make("body_fighter1", "eng_piston1", "tank_small", "arm_none",
                              {"", "wpn_mg", ""})).empty(),
           "empty slots are not weapons");
        ok(!designProblem(make("body_trainer", "eng_radial", "tank_wing", "arm_plate", {})).empty(),
           "too heavy for the airframe");
        const Design d = make("body_fighter1", "eng_piston1", "tank_small", "arm_none", {"wpn_cannon"});
        ok(!designProblem(d, [](const std::string& r) { return r != "ap_gun3"; }).empty(),
           "an unresearched part is refused");
        ok(designProblem(d, [](const std::string& r) { return r != "ap_gun4"; }).empty(),
           "research the design does not use does not matter");
        const Stats s = designStats(make("body_trainer", "eng_radial", "tank_wing", "arm_plate", {}));
        ok(s.cost == 0.0f && s.fit[R_INTERCEPT] == 0.0f && s.weight > s.maxWeight,
           "a broken design costs nothing and fits nothing, but still says how heavy it is");
    }

    section("derived numbers");
    {
        const Stats s = designStats(make("body_fighter1", "eng_piston2", "tank_long", "arm_none", {"wpn_hmg", "wpn_hmg"}));
        ok(s.cls == C_FIGHTER && s.airfieldLevel == 2, "a fighter needs a level 2 airfield");
        ok(s.cost > 0 && s.upkeep > 0 && s.upkeep < s.cost, "it costs something to build and less to run");
        ok(s.buildTurns >= 1 && s.buildTurns <= 6, "it takes a few turns");
        ok(s.speed > 300 && s.speed < 1000, "a piston fighter flies at a piston fighter's speed");
        ok(s.range > 0 && s.reliability > 0 && s.reliability <= 1, "range and reliability are sane");
        ok(designStats(make("body_bomber1", "eng_radial", "tank_long", "arm_none", {"wpn_bay"})).airfieldLevel == 3,
           "a bomber needs a level 3 airfield");
        ok(designStats(make("body_transport1", "eng_radial", "tank_long", "arm_none", {})).airfieldLevel == 1,
           "a transport flies from a grass strip");
        ok(airfieldCapacity(1) < airfieldCapacity(2) && airfieldCapacity(2) < airfieldCapacity(3),
           "bigger airfields base more aircraft");
        ok(airfieldCapacity(0) == 0, "no airfield, no aircraft");
        ok(orderTurns(3, 1) == 3 && orderTurns(3, 20) > 3 && orderTurns(3, 0) == 0,
           "a bigger order takes longer, an empty one nothing");
    }

    section("auto-design");
    {
        Design a, b;
        ok(autoDesign(R_INTERCEPT, all, a) && autoDesign(R_INTERCEPT, all, b), "it finds one");
        ok(a.body == b.body && a.engine == b.engine && a.tank == b.tank && a.armour == b.armour &&
           a.weapons == b.weapons, "the same research always suggests the same aircraft");
        ok(designProblem(a).empty(), "and it holds together");

        // Only the first rung of everything: a trainer is the only airframe.
        auto first = [](const std::string& r) {
            return r == "ap_trainer" || r == "ap_engine1" || r == "ap_tank1" || r == "ap_gun1";
        };
        Design t;
        ok(autoDesign(R_INTERCEPT, first, t) && t.body == "body_trainer", "with only a trainer, a trainer intercepts");
        ok(designProblem(t, first).empty(), "using only researched parts");
        Design none;
        ok(!autoDesign(R_PARADROP, first, none), "no transport airframe, no paradrop design");
        ok(!autoDesign(R_INTERCEPT, [](const std::string&) { return false; }, none), "nothing researched, nothing");
    }

    printf("\n%d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
