#pragma once
// ═══ THE MILITARY BUDGET ═════════════════════════════════════════════════════
//
// How much of what its forces strictly NEED a country chooses to pay them,
// per branch. 1.0 is the bill exactly, and is what every country pays unless
// somebody moves the slider -- so a world in which nobody touches it is the
// world as it was before this file existed, to the bit. Every rule below is
// written to return exactly zero (or exactly its input) at 1.0, and
// tests/military_budget_test.cpp checks that rather than trusting it.
//
//   below 1.0  the shortfall costs something: men desert (and the province
//              they deserted from grows restless), hulls wear out
//   above 1.0  the surplus buys something: a little attack, defence or
//              manpower for an army, repairs and a little firepower for a navy
//
// Pure functions of their arguments, no Game, so the arithmetic is testable on
// its own and the panel, the turn and the tests all read ONE copy of it.
// See docs/design/military-budget-and-air-plan.md, Phase 1.

#include <algorithm>
#include <cmath>
#include <string>

namespace odmil {

enum Branch { BRANCH_ARMY = 0, BRANCH_NAVY = 1, BRANCH_AIR = 2, BRANCH_COUNT = 3 };

inline constexpr float kFundingMin  = 0.50f;
inline constexpr float kFundingMax  = 1.50f;
inline constexpr float kFundingStep = 0.05f;

/** One country's budget. Absent from the map means this, i.e. 100%. */
struct Budget {
    float army = 1.0f;
    float navy = 1.0f;
    float air  = 1.0f;   // airfields and AA sites; see src/AirStructures.h
    float of(int branch) const {
        return branch == BRANCH_NAVY ? navy : branch == BRANCH_AIR ? air : army;
    }
    float& of(int branch) {
        return branch == BRANCH_NAVY ? navy : branch == BRANCH_AIR ? air : army;
    }
    bool isDefault() const { return army == 1.0f && navy == 1.0f && air == 1.0f; }
};

/**
 * Bring any value into the slider's range and onto its 5% steps. NaN -- from a
 * save, a script or a client -- reads as the default rather than poisoning
 * every economy sum it would reach.
 */
inline float clampFunding(float f) {
    if (!(f == f)) return 1.0f;
    f = std::clamp(f, kFundingMin, kFundingMax);
    return std::round(f / kFundingStep) * kFundingStep;
}

// ── ARMY: SHORTFALL ─────────────────────────────────────────────────────────

/** Share of an unpaid army that walks away per turn, at a 100% shortfall. */
inline constexpr float kDesertAtFullShortfall = 0.08f;   // 4%/turn at a 50% budget

/**
 * The fraction of men who desert this turn. Zero at or above 1.0.
 * `desertionPct` is getTotalEffect("desertionPct"): a doctrine that holds an
 * army together is negative, one that leans on it harder is positive.
 */
inline float desertionRate(float funding, float desertionPct = 0.0f) {
    if (!(funding < 1.0f)) return 0.0f;
    const float shortfall = 1.0f - std::max(0.0f, funding);
    const float mod = std::max(0.0f, 1.0f + desertionPct / 100.0f);
    return std::clamp(shortfall * kDesertAtFullShortfall * mod, 0.0f, 0.5f);
}

/** Men who desert from a stack of `men`, rounded down so a stack of 10 at 4% loses none. */
inline long long desertersFrom(long long men, float rate) {
    if (men <= 0 || !(rate > 0.0f)) return 0;
    // The +0.001 absorbs float representation: 0.04f is 0.039999999..., and
    // 100,000 men at "4%" losing 3,999 is a number nobody can check by hand.
    return (long long)std::floor((double)men * (double)rate + 0.001);
}

/**
 * Unrest (rebellion-chance points, the scale getProvinceRebellionChance works
 * in) that `deserters` men leave behind in a province of `pop`. Desertion is
 * a few men going home armed and angry; it reads as a local grievance and it
 * is capped so an unpaid army cannot by itself put a province in revolt.
 */
inline constexpr float kDesertionUnrestPer1000 = 1.0f;   // per 0.1% of the population
inline constexpr float kDesertionUnrestCap     = 8.0f;
inline constexpr float kDesertionUnrestDecay   = 0.5f;   // halves every turn

inline float desertionUnrest(long long deserters, double pop) {
    if (deserters <= 0) return 0.0f;
    const double p = std::max(1000.0, pop);
    const float u = (float)((double)deserters / p * 1000.0) * kDesertionUnrestPer1000;
    return std::min(kDesertionUnrestCap, u);
}

// ── ARMY: SURPLUS ───────────────────────────────────────────────────────────

/**
 * What the surplus buys, in the units of the effects it adds to: armyAtkPct,
 * armyDefPct and conscriptionPct, all percentages.
 *
 * The whole surplus at the top of the slider (150%) is worth kOverfundPool
 * percentage points, shared between the three by weight. With no military
 * doctrine the weights are equal and each gets a third: +5% at 150%. A
 * doctrine moves weight -- Elite Professionals puts most of it into attack --
 * and so decides what an overspent army is FOR rather than making it bigger.
 */
inline constexpr float kOverfundPool = 15.0f;

struct OverfundBonus { float atkPct = 0, defPct = 0, manpowerPct = 0; };

inline OverfundBonus overfundBonus(float funding, float wAtk, float wDef, float wMan) {
    OverfundBonus b;
    if (!(funding > 1.0f)) return b;
    const float s = std::clamp((funding - 1.0f) / (kFundingMax - 1.0f), 0.0f, 1.0f);
    wAtk = std::max(0.0f, wAtk); wDef = std::max(0.0f, wDef); wMan = std::max(0.0f, wMan);
    const float w = wAtk + wDef + wMan;
    if (!(w > 0.0f)) return b;
    const float pool = kOverfundPool * s;
    b.atkPct = pool * wAtk / w;
    b.defPct = pool * wDef / w;
    b.manpowerPct = pool * wMan / w;
    return b;
}

// ── NAVY ────────────────────────────────────────────────────────────────────

inline constexpr int kHealthMax = 100;

/**
 * Turns a hull runs without its maintenance before it starts to wear. A
 * bigger, more complicated ship is better built and has more to go wrong:
 * it lasts longer before the first fault and then wears faster.
 */
inline int graceTurns(const std::string& type) {
    if (type == "carrier")    return 6;
    if (type == "battleship") return 6;
    if (type == "destroyer" || type == "frigate") return 4;
    return 3;   // boat, transport, a mod's own hull
}

/** Health lost per turn at a 100% shortfall, once the grace is used up. */
inline float hullWearRate(const std::string& type) {
    if (type == "carrier" || type == "battleship") return 6.0f;
    if (type == "destroyer" || type == "frigate")  return 4.0f;
    return 3.0f;
}

/**
 * Health a ship loses this turn. Proportional to the shortfall, so a navy at
 * 90% wears a fifth as fast as one at 50%. Zero at or above 1.0, and zero
 * during the grace. `decayPct` is getTotalEffect("navyDecayPct").
 */
inline float shipWear(const std::string& type, float funding, int turnsUnmaintained,
                      float decayPct = 0.0f) {
    if (!(funding < 1.0f)) return 0.0f;
    if (turnsUnmaintained < graceTurns(type)) return 0.0f;
    const float shortfall = (1.0f - std::max(0.0f, funding)) / (1.0f - kFundingMin);
    const float mod = std::max(0.0f, 1.0f + decayPct / 100.0f);
    return hullWearRate(type) * std::clamp(shortfall, 0.0f, 2.0f) * mod;
}

/**
 * Can a port of this level repair this hull at all? Level 1 is a fishing
 * harbour: boats and transports. Level 2 adds the warships short of a carrier.
 * Level 3 is a naval base and takes anything.
 */
inline bool portCanRepair(int portLevel, const std::string& type) {
    if (portLevel >= 3) return true;
    if (portLevel == 2) return type != "carrier";
    if (portLevel == 1) return type == "boat" || type == "transport";
    return false;
}

/** Turns a ship must sit in a friendly port's reach before repairs begin. */
inline constexpr int kDockTurnsBeforeRepair = 2;

/** How far from a port's province a ship can be and still be in its yard, in degrees. */
inline constexpr float kPortRepairRadiusDeg = 1.6f;

/**
 * Health repaired this turn.
 *
 *   portLevel       the yard's level, which sets the base rate (1 / 3 / 6)
 *   portOwnerFund   the HOST's navy budget: a yard whose own navy is starved
 *                   works slower, one that is overfunded works faster
 *   shipOwnerFund   the ship's owner's navy budget. Repairs are what a
 *                   SURPLUS buys, so below 1.0 there are none at all
 *   repairPct       getTotalEffect("navyOverfundRepairPct") of the owner
 */
inline int shipRepair(const std::string& type, int portLevel, int dockedTurns,
                      float portOwnerFund, float shipOwnerFund, float repairPct = 0.0f) {
    if (!(shipOwnerFund > 1.0f)) return 0;
    if (dockedTurns < kDockTurnsBeforeRepair) return 0;
    if (!portCanRepair(portLevel, type)) return 0;
    const float base = portLevel >= 3 ? 6.0f : portLevel == 2 ? 3.0f : 1.0f;
    const float host = std::clamp(portOwnerFund, kFundingMin, kFundingMax);
    const float own = 1.0f + (std::min(shipOwnerFund, kFundingMax) - 1.0f) / (kFundingMax - 1.0f);
    const float mod = std::max(0.0f, 1.0f + repairPct / 100.0f);
    return std::max(1, (int)std::lround(base * host * own * mod));
}

/**
 * Extra damage a ship DEALS when its navy is overfunded: better gunnery,
 * fresher ammunition. Small on purpose -- at most +10% at 150% -- and a
 * doctrine can move it (navyOverfundDamagePct). Added to navyAtkPct.
 */
inline constexpr float kNavyOverfundAtkPct = 10.0f;

inline float navyOverfundAtkPct(float funding, float doctrinePct = 0.0f) {
    if (!(funding > 1.0f)) return 0.0f;
    const float s = std::clamp((funding - 1.0f) / (kFundingMax - 1.0f), 0.0f, 1.0f);
    return std::max(0.0f, kNavyOverfundAtkPct + doctrinePct) * s;
}

}  // namespace odmil
