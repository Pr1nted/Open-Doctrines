#pragma once
// ═══ AIRFIELDS AND ANTI-AIRCRAFT SITES ═══════════════════════════════════════
//
// The air layer's ground half (Phase 2 of
// docs/design/military-budget-and-air-plan.md). A province holds at most ONE
// air structure -- an airfield or an AA site, never both -- with a level from
// 1 to 3 and a damage from 0 (intact) to 1 (wrecked).
//
//   airfield  1  small operations: transport and trainer aircraft (Phase 3)
//             2  fighters
//             3  bombers
//   AA site      shoots at what flies over it: here, the air-delivered
//                ordnance an artillery order can call in; in Phase 4, planes
//
// A structure at half damage or worse is UNUSABLE: an airfield cannot fly
// from it and an AA site does not fire. The air budget wears structures down
// when it is short and repairs them when it is long, and a damaged one can be
// repaired outright for money.
//
// Pure functions, no Game, for the same reason as src/MilitaryBudget.h: one
// copy of every number, read by the panel, the turn and the test.

#include <algorithm>
#include <string>

namespace odair {

enum Kind : unsigned char { NONE = 0, AIRFIELD = 1, AA = 2 };

inline constexpr int kMaxLevel = 3;

struct Structure {
    Kind  kind = NONE;
    int   level = 0;        // 1..3 when kind != NONE
    float damage = 0.0f;    // 0 intact .. 1 wrecked
};

/** Half damage or worse: an airfield cannot fly, an AA site cannot fire. */
inline constexpr float kUnusableAt = 0.5f;
inline bool usable(const Structure& s) {
    return s.kind != NONE && s.level > 0 && s.damage < kUnusableAt;
}

inline float clampDamage(float d) {
    if (!(d == d)) return 0.0f;
    return std::clamp(d, 0.0f, 1.0f);
}

// ── PRICES ──────────────────────────────────────────────────────────────────
//
// Index is the level being BUILT. An airfield is dearer than a port level
// (60) at the top and cheaper at the bottom: a grass strip is cheap, a
// bomber base with hardened shelters is not.
//
// Cut in 1.4.1b from {40,80,140} in {3,4,5} turns and AA {30,60,100} in
// {2,3,4}: a 1.4.0b player found the air war slower and dearer than it was
// worth, and left it alone.
inline constexpr float AIRFIELD_COST[kMaxLevel + 1]  = {0.0f, 25.0f, 45.0f, 80.0f};
inline constexpr int   AIRFIELD_TURNS[kMaxLevel + 1] = {0, 2, 2, 3};
inline constexpr float AA_COST[kMaxLevel + 1]        = {0.0f, 20.0f, 35.0f, 60.0f};
inline constexpr int   AA_TURNS[kMaxLevel + 1]       = {0, 1, 2, 3};

inline float buildCost(Kind k, int level) {
    if (level < 1 || level > kMaxLevel) return 0.0f;
    return k == AIRFIELD ? AIRFIELD_COST[level] : k == AA ? AA_COST[level] : 0.0f;
}
inline int buildTurns(Kind k, int level) {
    if (level < 1 || level > kMaxLevel) return 0;
    return k == AIRFIELD ? AIRFIELD_TURNS[level] : k == AA ? AA_TURNS[level] : 0;
}

/** What it costs to put damage right: a share of what the level cost to build. */
inline constexpr float kRepairShare = 0.6f;
inline float repairCost(const Structure& s) {
    if (s.kind == NONE || !(s.damage > 0.0f)) return 0.0f;
    return buildCost(s.kind, s.level) * clampDamage(s.damage) * kRepairShare;
}

/** Running cost per turn, before the air budget scales it. */
inline float upkeep(const Structure& s) {
    if (s.kind == NONE || s.level < 1) return 0.0f;
    // Halved in 1.4.1b (was {1, 2, 3.5} and {0.8, 1.6, 2.8}).
    static constexpr float AF[kMaxLevel + 1] = {0.0f, 0.5f, 1.0f, 1.75f};
    static constexpr float AAU[kMaxLevel + 1] = {0.0f, 0.4f, 0.8f, 1.4f};
    const int l = std::min(s.level, kMaxLevel);
    return s.kind == AIRFIELD ? AF[l] : AAU[l];
}

// ── THE AIR BUDGET ──────────────────────────────────────────────────────────
//
// Same shape as the navy's: nothing at exactly 100%, wear in proportion to a
// shortfall, repair in proportion to a surplus. 0.5 and 1.5 are the slider's
// ends (odmil::kFundingMin / kFundingMax); repeated here so this file has no
// dependency on that one.
inline constexpr float kWearAtHalfBudget = 0.08f;   // a wreck in about 12 turns at 50%
inline constexpr float kHealAtTopBudget  = 0.10f;   // whole from half-wrecked in 5 at 150%

/** Damage this turn from an air budget of `funding`. Zero at or above 1.0. */
inline float budgetWear(float funding) {
    if (!(funding < 1.0f)) return 0.0f;
    const float shortfall = std::clamp((1.0f - funding) / 0.5f, 0.0f, 2.0f);
    return kWearAtHalfBudget * shortfall;
}
/** Damage repaired this turn from an air budget of `funding`. Zero at or below 1.0. */
inline float budgetHeal(float funding) {
    if (!(funding > 1.0f)) return 0.0f;
    const float surplus = std::clamp((funding - 1.0f) / 0.5f, 0.0f, 1.0f);
    return kHealAtTopBudget * surplus;
}

// ── AA ──────────────────────────────────────────────────────────────────────

/** How many province steps an AA site of this level covers beyond its own. */
inline int aaReachSteps(int level) { return std::clamp(level - 1, 0, kMaxLevel - 1); }

/**
 * The chance one AA site stops one air-delivered strike in its cover. A
 * damaged site fires less well, and an unusable one not at all.
 */
inline float aaInterceptChance(const Structure& s) {
    if (s.kind != AA || !usable(s)) return 0.0f;
    static constexpr float P[kMaxLevel + 1] = {0.0f, 0.20f, 0.30f, 0.40f};
    return P[std::min(s.level, kMaxLevel)] * (1.0f - clampDamage(s.damage));
}

/**
 * Several independent shields, combined: 1 - product of the misses. The AirDefence
 * monument is one more term in the same product. Capped where the monument's
 * own check is capped, so no stack of guns makes a province untouchable.
 */
inline constexpr float kShieldCap = 0.95f;
inline float combineShield(float a, float b) {
    a = std::clamp(a, 0.0f, 1.0f); b = std::clamp(b, 0.0f, 1.0f);
    return std::min(kShieldCap, 1.0f - (1.0f - a) * (1.0f - b));
}

/**
 * Is this ordnance delivered from the air? AA shoots at aircraft, so it stops
 * a bomber's load and not a howitzer's shell. The two ARTY_COSTS marks
 * "aircraft" (BuildCosts.h); a nuclear or chemical strike may be a missile or
 * a shell and is the AirDefence monument's business, not a gun battery's.
 */
inline bool airDelivered(const std::string& ammo) {
    return ammo == "napalm" || ammo == "carpet";
}

// ── NAMES ───────────────────────────────────────────────────────────────────
inline const char* kindKey(Kind k) { return k == AIRFIELD ? "airfield" : k == AA ? "aa" : ""; }
inline Kind kindFromKey(const std::string& s) {
    return s == "airfield" ? AIRFIELD : s == "aa" ? AA : NONE;
}

}  // namespace odair
