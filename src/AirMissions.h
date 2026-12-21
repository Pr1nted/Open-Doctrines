#pragma once
// ═══ AIR MISSIONS: THE RULES ═════════════════════════════════════════════════
//
// Phase 4 of docs/design/military-budget-and-air-plan.md. Aircraft based at an
// airfield are assembled into a PACKAGE and sent on one mission:
//
//   patrol       fighters hold the sky over a ring of provinces, every turn,
//                until recalled, and attack enemy packages that cross it
//   bomb         bombs a province: troops, forts, industry, an airfield and
//                the aircraft parked on it
//   paradrop     transports land paratroopers, who assault like a landing
//   ship strike  attacks the enemy ship nearest a point at sea
//   monument     strikes a monument: a level off it, or a fragile one gone
//
// Every mission but a patrol flies once, in the turn it was ordered, and the
// survivors come home. On the way out a package is shot at in every province
// it crosses that an enemy holds: by AA sites, by the AirDefence monument and
// by enemy patrols.
//
// Pure functions, no Game: the turn applies them, the heatmap draws the same
// expected-loss numbers the turn rolls against, and tests/air_missions_test.cpp
// checks them. One copy of every number.

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "AirParts.h"
#include "AirStructures.h"

namespace odair {

enum MissionType : unsigned char { M_PATROL = 0, M_BOMB, M_PARADROP, M_SHIP_STRIKE, M_MONUMENT, M_TYPE_COUNT };

inline const char* missionKey(MissionType t) {
    static const char* K[M_TYPE_COUNT] = {"patrol", "bomb", "paradrop", "ship_strike", "monument"};
    return t < M_TYPE_COUNT ? K[t] : "";
}
inline MissionType missionFromKey(const std::string& s) {
    for (int i = 0; i < M_TYPE_COUNT; ++i) if (s == missionKey((MissionType)i)) return (MissionType)i;
    return M_TYPE_COUNT;
}
inline const char* missionName(MissionType t) {
    static const char* N[M_TYPE_COUNT] = {"Defend airspace", "Bomb province", "Paradrop", "Strike ship",
                                          "Strike monument"};
    return t < M_TYPE_COUNT ? N[t] : "";
}

/** Aircraft of one design taken from the base for a mission. */
struct Flight {
    int designId = 0;
    int count = 0;
};

struct Mission {
    int id = 0;
    int countryId = 0;
    MissionType type = M_PATROL;
    int basePid = 0;            // the airfield it flies from and returns to
    int targetPid = 0;          // the province struck, landed on, or patrolled around
    float shipLon = 0, shipLat = 0;   // ship strike: where the ship was when it was chosen
    std::vector<Flight> flights;
};

/** A package, as the numbers that decide a mission: totals and the weakest link. */
struct PackageStats {
    int   planes = 0;
    float attack = 0, bombload = 0, antiShip = 0;
    int   capacity = 0;         // paratroopers, in hundreds of men
    float armour = 0;           // average over the planes
    float reliability = 1;      // average
    float range = 0;            // the SHORTEST range in it: a package flies together
};

template <typename DesignOf>
inline PackageStats packageStats(const std::vector<Flight>& flights, DesignOf designOf) {
    PackageStats p;
    float armourSum = 0, relSum = 0;
    bool first = true;
    for (const Flight& f : flights) {
        if (f.count <= 0) continue;
        const Design* d = designOf(f.designId);
        if (!d) continue;
        const Stats s = designStats(*d);
        p.planes += f.count;
        p.attack += s.attack * f.count;
        p.bombload += s.bombload * f.count;
        p.antiShip += s.antiShip * f.count;
        p.capacity += s.capacity * f.count;
        armourSum += s.armour * f.count;
        relSum += s.reliability * f.count;
        p.range = first ? s.range : std::min(p.range, s.range);
        first = false;
    }
    if (p.planes > 0) {
        p.armour = armourSum / p.planes;
        p.reliability = relSum / p.planes;
    }
    return p;
}

/** Why a package cannot fly this mission at all (regardless of target), or "". */
inline std::string packageProblem(MissionType t, const PackageStats& p) {
    if (p.planes <= 0) return "No aircraft in the package";
    switch (t) {
        case M_PATROL:      return p.attack > 0 ? "" : "A patrol needs armed aircraft";
        case M_BOMB:        return p.bombload > 0 ? "" : "Nothing in the package carries bombs";
        case M_PARADROP:    return p.capacity > 0 ? "" : "Nothing in the package carries paratroopers";
        case M_SHIP_STRIKE: return p.bombload > 0 || p.antiShip > 0 ? "" : "Nothing in the package can hit a ship";
        case M_MONUMENT:    return p.bombload > 0 ? "" : "Nothing in the package carries bombs";
        default:            return "Unknown mission";
    }
}

// ── REACH ───────────────────────────────────────────────────────────────────

inline float greatCircleKm(float lon1, float lat1, float lon2, float lat2) {
    constexpr float kDeg = 3.14159265f / 180.0f;
    const float dlat = (lat2 - lat1) * kDeg, dlon = (lon2 - lon1) * kDeg;
    const float a = std::sin(dlat / 2) * std::sin(dlat / 2) +
                    std::cos(lat1 * kDeg) * std::cos(lat2 * kDeg) * std::sin(dlon / 2) * std::sin(dlon / 2);
    return 6371.0f * 2.0f * std::atan2(std::sqrt(a), std::sqrt(std::max(0.0f, 1.0f - a)));
}

/** A strike flies out and back on one tank: the target is half the range away at most. */
inline bool strikeInReach(float distKm, float range) { return distKm * 2.0f <= range; }

/** How far around its centre a patrol covers: a quarter of its range, out and back with time on station. */
inline float patrolRadiusKm(float range) { return std::clamp(range * 0.25f, 120.0f, 700.0f); }

// ── LOSSES ──────────────────────────────────────────────────────────────────
//
// Each is a FRACTION of the package lost, per province crossed. Armour takes
// a share off every one of them; the cap on the whole crossing is the same
// 0.95 every shield in the game is capped at, so nothing is certain death.

inline float armourFactor(float armour) { return 1.0f / (1.0f + std::max(0.0f, armour) / 8.0f); }

/** AA and the AirDefence monument, as one shield (odair::combineShield of both): what a crossing loses to it. */
inline float groundFireLoss(float shield, float armour) {
    return std::clamp(shield, 0.0f, kShieldCap) * 0.5f * armourFactor(armour);
}

/**
 * Enemy fighters on patrol over a province against a package crossing it.
 * `intercept` is the patrol's total attack, `escort` the package's. Returns
 * the fraction of the package lost; `patrolLoss` the fraction of the patrol.
 * No patrol, no fight; a package with no guns is simply shot at.
 */
inline float dogfightLoss(float intercept, float escort, float armour, float& patrolLoss) {
    patrolLoss = 0.0f;
    if (!(intercept > 0.0f)) return 0.0f;
    const float total = intercept + std::max(0.0f, escort);
    const float r = intercept / total;                 // 0..1: how badly outgunned the package is
    patrolLoss = escort > 0.0f ? 0.25f * (1.0f - r) : 0.0f;
    return std::min(0.6f, 0.45f * r * armourFactor(armour));
}

/** The losses of several independent crossings, combined. */
inline float combineLoss(float a, float b) {
    return std::min(kShieldCap, 1.0f - (1.0f - std::clamp(a, 0.0f, 1.0f)) * (1.0f - std::clamp(b, 0.0f, 1.0f)));
}

/**
 * How many of `n` are lost to a loss fraction `p`, given a roll `u` in
 * [0,1): the whole part of n*p, plus one more with the chance of the
 * fraction. Exact in expectation, and only one roll however big the package.
 */
inline int planesLost(int n, float p, float u) {
    if (n <= 0 || !(p > 0.0f)) return 0;
    const float e = n * std::clamp(p, 0.0f, 1.0f);
    int k = (int)e;
    if (u < e - (float)k) ++k;
    return std::min(n, k);
}

// ── WHAT ARRIVES ────────────────────────────────────────────────────────────

/** Bombs on a province. Every value scales with tonnes delivered. */
struct BombEffect {
    float troopKillPct = 0;     // of every army there
    float popKillPct = 0;
    float industryHitChance = 0;   // of one level off
    float fortHitChance = 0;       // of one level off
    float airfieldDamage = 0;      // added to the structure's damage
    float parkedLossPct = 0;       // of the aircraft parked there
};
inline BombEffect bombEffect(float tonnes) {
    BombEffect e;
    const float t = std::max(0.0f, tonnes);
    e.troopKillPct = std::min(30.0f, t * 1.5f);   // 0.8 until 1.4.1b: a medium bomber killed 1%
    e.popKillPct = std::min(3.0f, t * 0.05f);
    e.industryHitChance = std::min(0.8f, t / 25.0f);
    e.fortHitChance = std::min(0.8f, t / 20.0f);
    e.airfieldDamage = std::min(1.0f, t / 25.0f);
    e.parkedLossPct = std::min(60.0f, t * 2.0f);
    return e;
}

/** Health off a ship (of 100) from what reaches it. Torpedoes count double. */
inline int shipDamage(float antiShip, float bombload) {
    return (int)std::lround(std::min(100.0f, (antiShip * 2.0f + bombload * 0.5f) * 12.0f));
}

/** The chance a monument strike takes a level off (or a fragile monument away). */
inline float monumentHitChance(float tonnes) { return std::min(0.9f, std::max(0.0f, tonnes) / 10.0f); }

/** Men landed, in the army's internal units, from paratroop capacity (hundreds of men). */
inline int paratroopers(int capacity) { return std::max(0, capacity) * 100; }

/** How far a ship can have moved from the point it was targeted at and still be found, degrees. */
inline constexpr float kShipSearchDeg = 1.5f;

/**
 * Split `lost` aircraft over flights in proportion to their size, largest
 * remainder first, ties to the earlier flight -- so the same losses fall the
 * same way on every machine.
 */
inline std::vector<int> spreadLosses(const std::vector<Flight>& flights, int lost) {
    std::vector<int> out(flights.size(), 0);
    int total = 0;
    for (const Flight& f : flights) total += std::max(0, f.count);
    if (total <= 0 || lost <= 0) return out;
    lost = std::min(lost, total);
    std::vector<float> rem(flights.size(), 0.0f);
    int handed = 0;
    for (size_t i = 0; i < flights.size(); ++i) {
        const float exact = (float)lost * std::max(0, flights[i].count) / total;
        out[i] = (int)exact;
        rem[i] = exact - out[i];
        handed += out[i];
    }
    while (handed < lost) {
        size_t best = flights.size();
        for (size_t i = 0; i < flights.size(); ++i)
            if (out[i] < flights[i].count && (best == flights.size() || rem[i] > rem[best])) best = i;
        if (best == flights.size()) break;
        ++out[best];
        rem[best] = -1.0f;
        ++handed;
    }
    return out;
}

}  // namespace odair
