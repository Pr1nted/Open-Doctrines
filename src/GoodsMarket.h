#pragma once
// The goods economy's world market, as rules: what a thing costs, what the
// production-priority dial does, and how hard a shortage bites in battle.
//
// No Game here, so tests/goods_market_test.cpp can hold every number to its
// promise. Game_Goods.cpp is where these meet the world.
//
// EIGHT ITEMS, ONE INDEX. The four raw materials first, in RawId order, then
// the four goods in GoodId order: item = raw, or RAW_COUNT + good. Gold is not
// on the market because gold is money (GameStructs.h says why).

#include "GameStructs.h"
#include "BuildCosts.h"

#include <algorithm>
#include <cmath>

namespace odmarket {

inline constexpr int ITEMS = (int)RAW_COUNT + (int)GOOD_COUNT;
static_assert(ITEMS == 8, "the market screen and the save are laid out for eight items");

inline bool isRaw(int item) { return item >= 0 && item < RAW_COUNT; }
inline bool isGood(int item) { return item >= RAW_COUNT && item < ITEMS; }
inline int goodOf(int item) { return item - RAW_COUNT; }
inline int itemOfGood(int good) { return RAW_COUNT + good; }

/// Stable key for saves and orders: the raw or good key it stands for.
inline const char* itemKey(int item) {
    return isRaw(item) ? rawKey(item) : isGood(item) ? goodKey(goodOf(item)) : "";
}
inline int itemFromKey(const std::string& k) {
    for (int i = 0; i < ITEMS; ++i)
        if (k == itemKey(i)) return i;
    return -1;
}

// ── WHAT THINGS COST ──
//
// A good's price at balance is roughly what its inputs cost a factory that
// has to BUY them (RAW_FLOOR_PRICE x RAW_MARKET_MARKUP for the fixed input),
// plus the work: so buying a good is never cheaper than buying the ore and
// making it, and never so dear that making it yourself stops being the point.
// Fuel sits under FUEL_SHORTFALL_PRICE, the price of fuel bought in a panic:
// buying ahead is cheaper than buying at the last moment, as it should be.
inline constexpr float GOOD_BASE_PRICE[GOOD_COUNT] = {
    1.0f,  // consumer  (0.35 of any raw, and the people to make it)
    2.0f,  // machinery (1 metal)
    2.0f,  // fuel      (1 oil)
    1.8f   // munitions (0.6 metal + 0.2 of anything)
};

/// How far a price may move from its base with world scarcity, either way.
inline constexpr float PRICE_MIN_MUL = 0.6f;
inline constexpr float PRICE_MAX_MUL = 2.5f;
/// The market keeps this share either side of the price: buy at +15%, sell at
/// -15%. Without a spread, buying and selling the same good in one turn would
/// cost nothing, and the market would be a place to park money.
inline constexpr float SPREAD = 0.15f;

/**
 * A good's price this turn: its base, scaled by how short the world is of it.
 *
 * `want` and `have` must be the same KIND of number (see the note on
 * a-flow-divided-by-a-reserve in the goods bench): a per-turn demand against a
 * per-turn production for consumer goods and fuel, and a standing reserve
 * against a standing stock for machinery and munitions. The square root keeps
 * a doubled shortage from doubling the price.
 */
inline float goodPrice(int good, float want, float have) {
    if (good < 0 || good >= GOOD_COUNT) return 0.0f;
    float mul = 1.0f;
    if (want > 0.0f || have > 0.0f) {
        const float r = (want + 1.0f) / (have + 1.0f);
        mul = std::clamp(std::sqrt(r), PRICE_MIN_MUL, PRICE_MAX_MUL);
    }
    return GOOD_BASE_PRICE[good] * mul;
}

/// What the player pays for one unit, and what one unit sold fetches.
///
/// Raw materials are not priced by scarcity: they already have two prices in
/// the game, the auto-sale's floor and what a factory pays to buy in. Buying
/// matches the factory's price and selling beats the floor by a quarter, so
/// choosing when to sell is worth something and buying to resell never is.
inline float buyPrice(int item, const float price[ITEMS]) {
    if (isRaw(item)) return RAW_FLOOR_PRICE[item] * RAW_MARKET_MARKUP;
    return isGood(item) ? price[item] * (1.0f + SPREAD) : 0.0f;
}
inline float sellPrice(int item, const float price[ITEMS]) {
    if (isRaw(item)) return RAW_FLOOR_PRICE[item] * 1.25f;
    return isGood(item) ? price[item] * (1.0f - SPREAD) : 0.0f;
}

/// The most a single order may move, either way, in one turn. A bound on what
/// a multiplayer client may ask of the host, not a game rule a player meets.
inline constexpr float ORDER_MAX = 1000000.0f;

// ── PRODUCTION PRIORITY ──
//
// One dial per country, 0 (all civilian) to 100 (all war), 50 the default. It
// weights what the automatic allocator (planOutputs) is told each good is
// needed for -- consumer goods on one side, fuel and munitions on the other --
// and leaves machinery alone, since both sides build with it. At 50 both
// weights are exactly 1 and the allocator sees what it always saw.
inline constexpr int PRIORITY_DEFAULT = 50;
inline float priorityWeight(int good, int priority) {
    const int p = std::clamp(priority, 0, 100);
    if (p == PRIORITY_DEFAULT) return 1.0f;
    const float civ = 0.25f + 1.5f * (100 - p) / 100.0f;   // 1.75 .. 1.0 .. 0.25
    const float war = 0.25f + 1.5f * p / 100.0f;           // 0.25 .. 1.0 .. 1.75
    switch (good) {
        case GOOD_CONSUMER:  return civ;
        case GOOD_FUEL:
        case GOOD_MUNITIONS: return war;
        default:             return 1.0f;
    }
}

// ── WHAT A SHORTAGE COSTS AN ARMY ──
//
// Two, both visible on the Goods tab while they apply:
//   munitions  an empty reserve fights at 80%, on attack and in defence;
//              proportional in between.
//   fuel       fuel the treasury could not buy in leaves that share of the army
//              unfuelled, and it attacks at up to 75%. Defence is not touched:
//              a dug-in line needs no petrol to hold.
inline constexpr float MUNITIONS_EMPTY_MUL = 0.80f;
inline constexpr float UNFUELLED_ATTACK_MUL = 0.75f;

/// `cover` is stock over the standing reserve, 0..1 (1 or more: no penalty).
inline float munitionsMul(float cover) {
    const float c = std::clamp(cover, 0.0f, 1.0f);
    return MUNITIONS_EMPTY_MUL + (1.0f - MUNITIONS_EMPTY_MUL) * c;
}
/// `unfuelled` is the share of last turn's fuel the army went without, 0..1.
inline float fuelAttackMul(float unfuelled) {
    const float u = std::clamp(unfuelled, 0.0f, 1.0f);
    return 1.0f - (1.0f - UNFUELLED_ATTACK_MUL) * u;
}

}  // namespace odmarket
