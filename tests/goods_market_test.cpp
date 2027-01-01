// The goods market's rules (src/GoodsMarket.h) and the goods icons
// (src/GoodsIcons.h), held to what the Goods, Market and Factories screens
// tell the player.
//
//   The priority dial at its default changes nothing. This one is load-bearing:
//   autoAssignOutputs skips the weighting at 50, and a weight that drifted off
//   exactly 1 would change every goods world's allocation with nobody asking.
//
//   Buying is never cheaper than selling, for every item and every state of
//   the world -- otherwise the market prints money, one click at a time.
//
//   A raw material bought on the market costs what a factory pays to buy it
//   in, so the player and the factories share one price.
//
//   Shortage multipliers stay in their stated bounds and are 1 when covered.
//
//   Item keys round-trip, and the icon mapping matches the enums it indexes.
//
// No window, no map, no game.

#include "GoodsMarket.h"
#include "GoodsIcons.h"

#include <cmath>
#include <cstdio>
#include <string>

static int checks = 0, fails = 0;
static void check(const char* what, bool ok) {
    ++checks;
    if (!ok) { ++fails; std::printf("  FAIL  %s\n", what); }
}

int main() {
    using namespace odmarket;

    std::printf("=== priority ===\n");
    {
        bool identity = true;
        for (int g = 0; g < GOOD_COUNT; ++g) identity = identity && priorityWeight(g, PRIORITY_DEFAULT) == 1.0f;
        check("the default leaves every weight exactly 1", identity);
        check("civilian favours consumer goods",
              priorityWeight(GOOD_CONSUMER, 0) > 1.0f && priorityWeight(GOOD_MUNITIONS, 0) < 1.0f);
        check("war favours fuel and munitions",
              priorityWeight(GOOD_FUEL, 100) > 1.0f && priorityWeight(GOOD_MUNITIONS, 100) > 1.0f &&
              priorityWeight(GOOD_CONSUMER, 100) < 1.0f);
        bool machineryNeutral = true, positive = true, monotone = true;
        for (int p = -10; p <= 110; ++p) {
            machineryNeutral = machineryNeutral && priorityWeight(GOOD_MACHINERY, p) == 1.0f;
            for (int g = 0; g < GOOD_COUNT; ++g) positive = positive && priorityWeight(g, p) > 0.0f;
            if (p > 0)
                monotone = monotone && priorityWeight(GOOD_CONSUMER, p) <= priorityWeight(GOOD_CONSUMER, p - 1) &&
                           priorityWeight(GOOD_MUNITIONS, p) >= priorityWeight(GOOD_MUNITIONS, p - 1);
        }
        check("machinery is never weighted", machineryNeutral);
        check("no good is ever weighted to nothing, out-of-range input included", positive);
        check("the dial moves each side one way", monotone);
    }

    std::printf("=== prices ===\n");
    {
        bool spread = true, bounded = true, finite = true;
        const float states[][2] = {{0, 0}, {1, 1}, {100, 1}, {1, 100}, {1e6f, 0}, {0, 1e6f}, {50, 50}};
        for (const auto& s : states) {
            float price[ITEMS];
            for (int r = 0; r < RAW_COUNT; ++r) price[r] = RAW_FLOOR_PRICE[r] * 1.5f;
            for (int g = 0; g < GOOD_COUNT; ++g) {
                price[itemOfGood(g)] = goodPrice(g, s[0], s[1]);
                const float mul = price[itemOfGood(g)] / GOOD_BASE_PRICE[g];
                bounded = bounded && mul >= PRICE_MIN_MUL - 1e-5f && mul <= PRICE_MAX_MUL + 1e-5f;
            }
            for (int i = 0; i < ITEMS; ++i) {
                const float b = buyPrice(i, price), se = sellPrice(i, price);
                spread = spread && b > se && se > 0.0f;
                finite = finite && std::isfinite(b) && std::isfinite(se);
            }
        }
        check("buying always costs more than selling fetches", spread);
        check("a good's price stays within its stated band", bounded);
        check("prices are finite", finite);
        check("a balanced world prices a good at its base",
              std::fabs(goodPrice(GOOD_FUEL, 40, 40) - GOOD_BASE_PRICE[GOOD_FUEL]) < 1e-5f);
        check("a short world prices it higher", goodPrice(GOOD_CONSUMER, 200, 50) > goodPrice(GOOD_CONSUMER, 50, 50));
        check("a glutted world prices it lower", goodPrice(GOOD_CONSUMER, 50, 200) < goodPrice(GOOD_CONSUMER, 50, 50));
        float price[ITEMS] = {};
        bool factoryPrice = true, beatsFloor = true;
        for (int r = 0; r < RAW_COUNT; ++r) {
            factoryPrice = factoryPrice && buyPrice(r, price) == RAW_FLOOR_PRICE[r] * RAW_MARKET_MARKUP;
            beatsFloor = beatsFloor && sellPrice(r, price) > RAW_FLOOR_PRICE[r];
        }
        check("raw bought costs what a factory pays to buy it in", factoryPrice);
        check("raw sold by hand beats the auto-sale's floor", beatsFloor);
        check("fuel on the market is cheaper than fuel bought in a panic",
              buyPrice(itemOfGood(GOOD_FUEL), [] { static float p[ITEMS]; p[itemOfGood(GOOD_FUEL)] =
                  goodPrice(GOOD_FUEL, 1, 1); return p; }()) < FUEL_SHORTFALL_PRICE);
        check("nothing outside the eight items has a price",
              buyPrice(-1, price) == 0.0f && buyPrice(ITEMS, price) == 0.0f && goodPrice(GOOD_COUNT, 1, 1) == 0.0f);
    }

    std::printf("=== shortages ===\n");
    {
        check("a full munitions reserve costs nothing", munitionsMul(1.0f) == 1.0f && munitionsMul(5.0f) == 1.0f);
        check("an empty one fights at the stated floor", munitionsMul(0.0f) == MUNITIONS_EMPTY_MUL && munitionsMul(-1.0f) == MUNITIONS_EMPTY_MUL);
        check("a fuelled army attacks at full strength", fuelAttackMul(0.0f) == 1.0f);
        check("an unfuelled one at the stated floor", fuelAttackMul(1.0f) == UNFUELLED_ATTACK_MUL && fuelAttackMul(3.0f) == UNFUELLED_ATTACK_MUL);
        bool between = true;
        for (int i = 0; i <= 100; ++i) {
            const float t = i / 100.0f;
            between = between && munitionsMul(t) >= MUNITIONS_EMPTY_MUL && munitionsMul(t) <= 1.0f &&
                      fuelAttackMul(t) >= UNFUELLED_ATTACK_MUL && fuelAttackMul(t) <= 1.0f;
        }
        check("in between, both stay inside their bounds", between);
    }

    std::printf("=== keys and icons ===\n");
    {
        bool roundTrip = true;
        for (int i = 0; i < ITEMS; ++i) roundTrip = roundTrip && itemFromKey(itemKey(i)) == i;
        check("every item key round-trips", roundTrip);
        check("an unknown key is refused", itemFromKey("gold") == -1 && itemFromKey("") == -1);
        bool goodsMap = true, rawMap = true;
        for (int g = 0; g < GOOD_COUNT; ++g) goodsMap = goodsMap && std::string(odicons::key(odicons::forGood(g))) == goodKey(g);
        for (int r = 0; r < RAW_COUNT; ++r) rawMap = rawMap && std::string(odicons::key(odicons::forRaw(r))) == rawKey(r);
        check("each good's icon is that good's", goodsMap);
        check("each raw material's icon is that material's", rawMap);
        check("out of range maps to no icon", odicons::forGood(GOOD_COUNT) == odicons::COUNT && odicons::forRaw(-1) == odicons::COUNT);
        bool drawn = true;
        for (int i = 0; i < odicons::COUNT; ++i) {
            const auto a = odicons::alpha((odicons::Id)i, 32);
            long sum = 0;
            int edge = 0;
            for (unsigned char v : a) { sum += v; edge += (v > 0 && v < 255); }
            const double fill = sum / (255.0 * a.size());
            // Something drawn, not a solid square, and smoothed at the edges.
            drawn = drawn && fill > 0.08 && fill < 0.75 && edge > 0;
        }
        check("every icon is a shape with smooth edges", drawn);
    }

    std::printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
