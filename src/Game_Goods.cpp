// The goods economy's market, production priority and shortages, and the
// screens for them: Economy > Goods, Market and Factories, the goods map
// view, and the shortage chip under the player banner.
//
// The numbers live in GoodsMarket.h, where tests/goods_market_test.cpp holds
// them to their word; this file is where they meet the world. Every rule here
// returns at once outside a goods world, so a money-economy game is untouched.

#include "Game.h"
#include "GoodsIcons.h"
#include "GoodsMarket.h"
#include "Sheet.h"
#include "Palette.h"
#include "Theme.h"   // force-included in the client, not the server
#include "Audio.h"
#include "i18n/Locale.h"
#include "renderer/MapRenderer.h"

#include <algorithm>
#include <cmath>
#include <numeric>

using namespace odSheet;

namespace {

constexpr float kStockEps = 1e-4f;

float& heldRef(CountryStockpile& sp, int item) {
    return odmarket::isRaw(item) ? sp.raw[item] : sp.goods[odmarket::goodOf(item)];
}
float heldOf(const CountryStockpile& sp, int item) {
    return odmarket::isRaw(item) ? sp.raw[item] : sp.goods[odmarket::goodOf(item)];
}

const char* itemName(int item) {
    return odmarket::isRaw(item) ? rawName(item) : goodName(odmarket::goodOf(item));
}
int itemIcon(int item) {
    return odmarket::isRaw(item) ? (int)odicons::forRaw(item) : (int)odicons::forGood(odmarket::goodOf(item));
}
Color iconColour(int icon) {
    const odicons::Rgb t = odicons::tint((odicons::Id)icon);
    return Color{t.r, t.g, t.b, 255};
}

/// "1.2k", "34", "0.5": a stock or a flow in the width a table cell has.
std::string qty(float v) {
    const float a = std::fabs(v);
    if (a >= 100000.0f) return TextFormat("%.0fk", v / 1000.0f);
    if (a >= 10000.0f)  return TextFormat("%.1fk", v / 1000.0f);
    if (a >= 100.0f)    return TextFormat("%.0f", v);
    return TextFormat("%.1f", v);
}

}  // namespace

// ─── Prices ──────────────────────────────────────────────────────────────

void Game::updateGoodsMarket() {
    if (!m_goodsEconomy) return;
    // World want against world have, summed in country-id order so the same
    // world prices the same way on every machine: a float sum taken in hash
    // order is not.
    std::vector<int> cids;
    cids.reserve(m_countryProduction.size());
    for (const auto& [cid, pr] : m_countryProduction)
        if (m_countries.getCountry(cid)) cids.push_back(cid);
    std::sort(cids.begin(), cids.end());
    float want[GOOD_COUNT] = {0, 0, 0, 0}, have[GOOD_COUNT] = {0, 0, 0, 0};
    for (int cid : cids) {
        const CountryProduction& pr = m_countryProduction.at(cid);
        // Flows against flows: what was wanted this turn, what was made.
        want[GOOD_CONSUMER] += pr.demand[GOOD_CONSUMER];
        have[GOOD_CONSUMER] += pr.produced[GOOD_CONSUMER];
        want[GOOD_FUEL]     += pr.demand[GOOD_FUEL];
        have[GOOD_FUEL]     += pr.produced[GOOD_FUEL];
        // Reserves against stocks: what countries want on hand, what they hold.
        want[GOOD_MACHINERY] += pr.demand[GOOD_MACHINERY];
        want[GOOD_MUNITIONS] += pr.demand[GOOD_MUNITIONS];
        auto sp = m_countryStockpiles.find(cid);
        if (sp != m_countryStockpiles.end()) {
            have[GOOD_MACHINERY] += sp->second.goods[GOOD_MACHINERY];
            have[GOOD_MUNITIONS] += sp->second.goods[GOOD_MUNITIONS];
        }
    }
    for (int r = 0; r < RAW_COUNT; ++r)
        m_goodsPrice[r] = RAW_FLOOR_PRICE[r] * 1.5f;   // shown as a mid; raw trades at fixed prices
    for (int g = 0; g < GOOD_COUNT; ++g)
        m_goodsPrice[odmarket::itemOfGood(g)] = odmarket::goodPrice(g, want[g], have[g]);
    m_goodsPriceSet = true;

    std::array<float, 8> row{};
    for (int i = 0; i < odmarket::ITEMS; ++i) row[(size_t)i] = m_goodsPrice[i];
    m_goodsPriceHist.push_back(row);
    if (m_goodsPriceHist.size() > kGoodsHistTurns)
        m_goodsPriceHist.erase(m_goodsPriceHist.begin());
    for (int cid : cids) {
        auto sp = m_countryStockpiles.find(cid);
        if (sp == m_countryStockpiles.end()) continue;
        auto& h = m_goodsStockHist[cid];
        h.push_back({sp->second.goods[0], sp->second.goods[1], sp->second.goods[2], sp->second.goods[3]});
        if (h.size() > kGoodsHistTurns) h.erase(h.begin());
    }
    if (m_resourceTableIdx >= 5) m_resourceTableIdx = -1;   // the goods map view redraws
    // Every order queued for this turn has now settled (processProduction ran
    // for every country before this). Standing auto-buys stay.
    m_marketOrders.clear();
}

void Game::ensureGoodsPrices() {
    if (m_goodsPriceSet || !m_goodsEconomy) return;
    // No turn has priced the market yet in this session: price it from what
    // the world made last, without recording history or touching orders.
    const auto keepHist = m_goodsPriceHist;
    const auto keepStock = m_goodsStockHist;
    const auto keepOrders = m_marketOrders;
    updateGoodsMarket();
    m_goodsPriceHist = keepHist;
    m_goodsStockHist = keepStock;
    m_marketOrders = keepOrders;
}

float Game::marketUnitPrice(int item, bool buying) const {
    if (!odmarket::isRaw(item) && !odmarket::isGood(item)) return 0.0f;
    float p[odmarket::ITEMS];
    for (int i = 0; i < odmarket::ITEMS; ++i)
        p[i] = m_goodsPriceSet ? m_goodsPrice[i]
                               : (odmarket::isGood(i) ? odmarket::GOOD_BASE_PRICE[odmarket::goodOf(i)]
                                                      : RAW_FLOOR_PRICE[i] * 1.5f);
    return buying ? odmarket::buyPrice(item, p) : odmarket::sellPrice(item, p);
}

// ─── Orders ──────────────────────────────────────────────────────────────

bool Game::queueMarketOrder(int cid, int item, float q) {
    if (!m_goodsEconomy || cid <= 0 || !m_countries.getCountry(cid)) return false;
    if (!odmarket::isRaw(item) && !odmarket::isGood(item)) return false;
    if (!std::isfinite(q) || std::fabs(q) > odmarket::ORDER_MAX) return false;
    for (auto it = m_marketOrders.begin(); it != m_marketOrders.end(); ++it) {
        if (it->countryId != cid || it->item != item) continue;
        it->qty = std::clamp(it->qty + q, -odmarket::ORDER_MAX, odmarket::ORDER_MAX);
        if (std::fabs(it->qty) < kStockEps) m_marketOrders.erase(it);
        return true;
    }
    if (std::fabs(q) >= kStockEps) m_marketOrders.push_back({cid, item, q});
    return true;
}

float Game::pendingMarketQty(int cid, int item) const {
    for (const MarketOrder& o : m_marketOrders)
        if (o.countryId == cid && o.item == item) return o.qty;
    return 0.0f;
}

float Game::pendingMarketCost(int cid) const {
    float cost = 0.0f;
    for (const MarketOrder& o : m_marketOrders) {
        if (o.countryId != cid) continue;
        cost += o.qty > 0.0f ? o.qty * marketUnitPrice(o.item, true)
                             : o.qty * marketUnitPrice(o.item, false);
    }
    return cost;
}

int Game::goodsPriority(int cid) const {
    auto it = m_goodsPriority.find(cid);
    return it == m_goodsPriority.end() ? odmarket::PRIORITY_DEFAULT : it->second;
}

void Game::setGoodsPriority(int cid, int priority) {
    const int p = std::clamp(priority, 0, 100);
    if (p == odmarket::PRIORITY_DEFAULT) m_goodsPriority.erase(cid);
    else m_goodsPriority[cid] = p;
}

bool Game::marketAutoFill(int cid, int good) const {
    auto it = m_marketAutoFill.find(cid);
    return good >= 0 && good < GOOD_COUNT && it != m_marketAutoFill.end() && (it->second >> good) & 1;
}

void Game::setMarketAutoFill(int cid, int good, bool on) {
    if (good < 0 || good >= GOOD_COUNT) return;
    int& mask = m_marketAutoFill[cid];
    mask = on ? (mask | (1 << good)) : (mask & ~(1 << good));
    if (mask == 0) m_marketAutoFill.erase(cid);
}

void Game::settleMarketOrders(int cid, CountryStockpile& pool, CountryProduction& prod) {
    if (!m_goodsEconomy) return;
    const bool anyOrder = std::any_of(m_marketOrders.begin(), m_marketOrders.end(),
                                      [&](const MarketOrder& o) { return o.countryId == cid; });
    const int mask = [&] { auto it = m_marketAutoFill.find(cid); return it == m_marketAutoFill.end() ? 0 : it->second; }();
    if (!anyOrder && mask == 0) return;
    auto cIt = m_countries.getAll().find(cid);
    if (cIt == m_countries.getAll().end()) return;
    double& treasury = cIt->second.treasury;
    ensureGoodsPrices();

    auto buy = [&](int item, float want) {
        if (want <= kStockEps) return;
        const float unit = marketUnitPrice(item, true);
        if (unit <= 0.0f || treasury <= 0.0) return;
        const float q = (float)std::min((double)want, treasury / unit);
        if (q <= kStockEps) return;
        float& held = heldRef(pool, item);
        held = std::min(STOCKPILE_CAP, held + q);
        treasury -= (double)q * unit;
        prod.marketSpent += q * unit;
    };
    // Sales first, so the money they raise can pay for the buys.
    for (const MarketOrder& o : m_marketOrders) {
        if (o.countryId != cid || o.qty >= 0.0f) continue;
        float& held = heldRef(pool, o.item);
        const float q = std::min(-o.qty, held);
        if (q <= kStockEps) continue;
        held -= q;
        const float got = q * marketUnitPrice(o.item, false);
        treasury += (double)got;
        prod.marketEarned += got;
    }
    for (const MarketOrder& o : m_marketOrders)
        if (o.countryId == cid && o.qty > 0.0f) buy(o.item, o.qty);

    // STANDING AUTO-BUYS: up to what the country needs on hand this turn.
    // Consumer goods against this turn's demand (they are eaten next); the
    // rest against last turn's record, the same lag autoAssignOutputs uses.
    if (mask != 0) {
        auto last = m_countryProduction.find(cid);
        for (int g = 0; g < GOOD_COUNT; ++g) {
            if (!((mask >> g) & 1)) continue;
            float need = 0.0f;
            if (g == GOOD_CONSUMER) need = countryGoodsDemand(cid, GOOD_CONSUMER);
            else if (last != m_countryProduction.end()) need = last->second.demand[g];
            buy(odmarket::itemOfGood(g), need - pool.goods[g]);
        }
    }
}

// ─── Shortages ───────────────────────────────────────────────────────────

void Game::goodsShortageState(int cid, float& munitionsCover, float& unfuelled) const {
    munitionsCover = 1.0f;
    unfuelled = 0.0f;
    if (!m_goodsEconomy) return;
    auto pr = m_countryProduction.find(cid);
    if (pr == m_countryProduction.end()) return;
    const float reserve = pr->second.demand[GOOD_MUNITIONS];
    if (reserve > kStockEps) {
        auto sp = m_countryStockpiles.find(cid);
        const float held = sp == m_countryStockpiles.end() ? 0.0f : sp->second.goods[GOOD_MUNITIONS];
        munitionsCover = std::clamp(held / reserve, 0.0f, 1.0f);
    }
    const float fuel = pr->second.demand[GOOD_FUEL];
    if (fuel > kStockEps) unfuelled = std::clamp(pr->second.fuelUnpaid / fuel, 0.0f, 1.0f);
}

double Game::goodsShortageCombatMul(int cid, bool attacking) const {
    if (!m_goodsEconomy) return 1.0;
    float cover, unfuelled;
    goodsShortageState(cid, cover, unfuelled);
    double m = odmarket::munitionsMul(cover);
    if (attacking) m *= odmarket::fuelAttackMul(unfuelled);
    return m;
}

std::vector<std::string> Game::goodsShortageEffects(int cid) const {
    std::vector<std::string> out;
    if (!m_goodsEconomy) return out;
    auto pr = m_countryProduction.find(cid);
    if (pr == m_countryProduction.end()) return out;
    const CountryProduction& p = pr->second;
    if (p.livingStandards < 0.995f)
        out.push_back(TextFormat(T("Consumer goods: living standards at %d%%. Unrest rises and the population grows more slowly."),
                                 (int)std::lround(p.livingStandards * 100.0f)));
    float cover, unfuelled;
    goodsShortageState(cid, cover, unfuelled);
    if (cover < 0.995f)
        out.push_back(TextFormat(T("Munitions: the reserve is %d%% full. Your armies attack and defend at %d%% strength."),
                                 (int)std::lround(cover * 100.0f),
                                 (int)std::lround(odmarket::munitionsMul(cover) * 100.0f)));
    if (unfuelled > 0.005f)
        out.push_back(TextFormat(T("Fuel: %d%% of the army went without, the treasury could not buy it. Attacks at %d%% strength."),
                                 (int)std::lround(unfuelled * 100.0f),
                                 (int)std::lround(odmarket::fuelAttackMul(unfuelled) * 100.0f)));
    auto sp = m_countryStockpiles.find(cid);
    const float mach = sp == m_countryStockpiles.end() ? 0.0f : sp->second.goods[GOOD_MACHINERY];
    if (p.demand[GOOD_MACHINERY] > kStockEps && mach < p.demand[GOOD_MACHINERY] * 0.995f)
        out.push_back(T("Machinery: below the reserve. Industry, forts and ports that need it wait until it is made or bought."));
    return out;
}

// ─── Multiplayer: what a client sends the host ───────────────────────────

void Game::mpWriteGoodsOrders(int cid, nlohmann::json& j) const {
    if (!m_goodsEconomy || cid <= 0) return;
    nlohmann::json g = nlohmann::json::object();
    g["orders"] = nlohmann::json::array();
    for (const MarketOrder& o : m_marketOrders)
        if (o.countryId == cid) g["orders"].push_back({{"item", odmarket::itemKey(o.item)}, {"qty", o.qty}});
    g["autofill"] = nlohmann::json::array();
    for (int k = 0; k < GOOD_COUNT; ++k)
        if (marketAutoFill(cid, k)) g["autofill"].push_back(goodKey(k));
    g["priority"] = goodsPriority(cid);
    // THE FACTORIES THIS GOVERNMENT DIRECTS, the whole set. A client's
    // "direct this factory" never reached the host before this: the output
    // came back in the delta as whatever the host's allocator chose. Sent as
    // a set, so one that was handed back to the economy is cleared too.
    g["factories"] = nlohmann::json::array();
    for (int pid : provincesOf(cid)) {
        auto ind = m_provinceIndustry.find(pid);
        if (ind != m_provinceIndustry.end() && ind->second.directed && ind->second.output >= 0)
            g["factories"].push_back({{"province", pid}, {"good", ind->second.output}});
    }
    j["goods"] = g;
}

void Game::mpReadGoodsOrders(int cid, const nlohmann::json& j) {
    if (!m_goodsEconomy || cid <= 0 || !j.contains("goods") || !j["goods"].is_object()) return;
    const nlohmann::json& g = j["goods"];
    // Orders replace this country's orders rather than adding to them: a
    // client resubmits the whole turn, and the host must not count it twice.
    m_marketOrders.erase(std::remove_if(m_marketOrders.begin(), m_marketOrders.end(),
                                        [&](const MarketOrder& o) { return o.countryId == cid; }),
                         m_marketOrders.end());
    if (g.contains("orders") && g["orders"].is_array()) {
        int n = 0;
        for (const auto& e : g["orders"]) {
            if (++n > odmarket::ITEMS * 2) break;
            if (!e.is_object() || !e.contains("item") || !e["item"].is_string() ||
                !e.contains("qty") || !e["qty"].is_number()) continue;
            const int item = odmarket::itemFromKey(e["item"].get<std::string>());
            queueMarketOrder(cid, item, e["qty"].get<float>());   // validates range and size
        }
    }
    if (g.contains("autofill") && g["autofill"].is_array()) {
        m_marketAutoFill.erase(cid);
        for (const auto& e : g["autofill"]) {
            if (!e.is_string()) continue;
            const int item = odmarket::itemFromKey(e.get<std::string>());
            if (odmarket::isGood(item)) setMarketAutoFill(cid, odmarket::goodOf(item), true);
        }
    }
    if (g.contains("priority") && g["priority"].is_number_integer())
        setGoodsPriority(cid, g["priority"].get<int>());
    if (g.contains("factories") && g["factories"].is_array()) {
        std::unordered_map<int, int> want;
        for (const auto& e : g["factories"]) {
            if (want.size() >= provincesOf(cid).size()) break;
            if (!e.is_object() || !e.contains("province") || !e["province"].is_number_integer() ||
                !e.contains("good") || !e["good"].is_number_integer()) continue;
            want[e["province"].get<int>()] = e["good"].get<int>();
        }
        // Hand back what is no longer listed first, so the directing limit
        // has room for what is; setProvinceOutput checks ownership and limit.
        const std::vector<int> mine = provincesOf(cid);
        for (int pid : mine) {
            auto ind = m_provinceIndustry.find(pid);
            if (ind != m_provinceIndustry.end() && ind->second.directed && !want.count(pid))
                setProvinceOutput(pid, -1, cid);
        }
        for (int pid : mine)
            if (auto w = want.find(pid); w != want.end()) setProvinceOutput(pid, w->second, cid);
    }
}

// ─── Saves (and the state a multiplayer client is sent) ──────────────────

void Game::saveGoodsState(nlohmann::json& j) const {
    if (!m_goodsEconomy) return;
    for (const auto& [cid, p] : m_goodsPriority) j["goodsPriority"][std::to_string(cid)] = p;
    for (const auto& [cid, mask] : m_marketAutoFill) {
        auto& a = j["marketAutoFill"][std::to_string(cid)];
        a = nlohmann::json::array();
        for (int g = 0; g < GOOD_COUNT; ++g) if ((mask >> g) & 1) a.push_back(goodKey(g));
    }
    if (m_goodsPriceSet) {
        for (int i = 0; i < odmarket::ITEMS; ++i) j["goodsPrices"][odmarket::itemKey(i)] = m_goodsPrice[i];
    }
    // Last turn's production, so a loaded game and a multiplayer client show
    // the Goods tab at once instead of "end a turn to see goods flow".
    for (const auto& [cid, p] : m_countryProduction) {
        auto& n = j["goodsProduction"][std::to_string(cid)];
        for (int g = 0; g < GOOD_COUNT; ++g) {
            n["produced"][goodKey(g)] = p.produced[g];
            n["consumed"][goodKey(g)] = p.consumed[g];
            n["demand"][goodKey(g)]   = p.demand[g];
        }
        for (int r = 0; r < RAW_COUNT; ++r) n["extracted"][rawKey(r)] = p.extracted[r];
        n["rawSold"] = p.rawSold;
        n["fuelBought"] = p.fuelBought;
        n["fuelUnpaid"] = p.fuelUnpaid;
        n["rawBought"] = p.rawBought;
        n["rawBoughtCost"] = p.rawBoughtCost;
        n["marketSpent"] = p.marketSpent;
        n["marketEarned"] = p.marketEarned;
        n["livingStandards"] = p.livingStandards;
        n["factoriesIdle"] = p.factoriesIdle;
        n["factoriesTotal"] = p.factoriesTotal;
    }
}

void Game::loadGoodsState(const nlohmann::json& j) {
    auto cidOf = [](const std::string& k) {
        char* end = nullptr;
        const long v = std::strtol(k.c_str(), &end, 10);
        return (end && *end == '\0' && v > 0 && v < 1000000) ? (int)v : 0;
    };
    auto num = [](const nlohmann::json& n, const char* k) {
        return (n.is_object() && n.contains(k) && n[k].is_number()) ? n[k].get<float>() : 0.0f;
    };
    if (j.contains("goodsPriority") && j["goodsPriority"].is_object()) {
        m_goodsPriority.clear();
        for (auto& [k, v] : j["goodsPriority"].items())
            if (const int cid = cidOf(k); cid && v.is_number_integer()) setGoodsPriority(cid, v.get<int>());
    }
    if (j.contains("marketAutoFill") && j["marketAutoFill"].is_object()) {
        m_marketAutoFill.clear();
        for (auto& [k, v] : j["marketAutoFill"].items()) {
            const int cid = cidOf(k);
            if (!cid || !v.is_array()) continue;
            for (const auto& e : v) {
                if (!e.is_string()) continue;
                const int item = odmarket::itemFromKey(e.get<std::string>());
                if (odmarket::isGood(item)) setMarketAutoFill(cid, odmarket::goodOf(item), true);
            }
        }
    }
    if (j.contains("goodsPrices") && j["goodsPrices"].is_object()) {
        for (int i = 0; i < odmarket::ITEMS; ++i) {
            const float v = num(j["goodsPrices"], odmarket::itemKey(i));
            if (std::isfinite(v) && v > 0.0f) m_goodsPrice[i] = v;
        }
        m_goodsPriceSet = true;
    }
    if (j.contains("goodsProduction") && j["goodsProduction"].is_object()) {
        for (auto& [k, n] : j["goodsProduction"].items()) {
            const int cid = cidOf(k);
            if (!cid || !n.is_object()) continue;
            CountryProduction p;
            for (int g = 0; g < GOOD_COUNT; ++g) {
                if (n.contains("produced")) p.produced[g] = num(n["produced"], goodKey(g));
                if (n.contains("consumed")) p.consumed[g] = num(n["consumed"], goodKey(g));
                if (n.contains("demand"))   p.demand[g]   = num(n["demand"], goodKey(g));
            }
            for (int r = 0; r < RAW_COUNT; ++r)
                if (n.contains("extracted")) p.extracted[r] = num(n["extracted"], rawKey(r));
            p.rawSold = num(n, "rawSold");
            p.fuelBought = num(n, "fuelBought");
            p.fuelUnpaid = num(n, "fuelUnpaid");
            p.rawBought = num(n, "rawBought");
            p.rawBoughtCost = num(n, "rawBoughtCost");
            p.marketSpent = num(n, "marketSpent");
            p.marketEarned = num(n, "marketEarned");
            p.livingStandards = n.contains("livingStandards") ? num(n, "livingStandards") : 1.0f;
            p.factoriesIdle = (int)num(n, "factoriesIdle");
            p.factoriesTotal = (int)num(n, "factoriesTotal");
            m_countryProduction[cid] = p;
        }
        if (m_resourceTableIdx >= 5) m_resourceTableIdx = -1;
    }
}

// ─── Icons ───────────────────────────────────────────────────────────────

void Game::drawGoodsIcon(int icon, float x, float y, float size, Color tint) {
    if (icon < 0 || icon >= odicons::COUNT) return;
    Texture2D& tex = m_goodsIconTex[icon];
    if (tex.id == 0) {
        // 128 px with mipmaps: drawn anywhere from 14 to 64 px, and a single
        // 64 px level aliases badly on the way down.
        constexpr int kSize = 128;
        const std::vector<unsigned char> a = odicons::alpha((odicons::Id)icon, kSize);
        Image img = GenImageColor(kSize, kSize, Color{255, 255, 255, 0});
        if (img.data) {
            auto* px = (Color*)img.data;
            for (int i = 0; i < kSize * kSize; ++i) px[i] = Color{255, 255, 255, a[(size_t)i]};
            tex = LoadTextureFromImage(img);
            UnloadImage(img);
            if (tex.id) {
                GenTextureMipmaps(&tex);
                SetTextureFilter(tex, TEXTURE_FILTER_TRILINEAR);
            }
        }
        if (tex.id == 0) return;
    }
    DrawTexturePro(tex, Rectangle{0, 0, (float)tex.width, (float)tex.height},
                   Rectangle{x, y, size, size}, Vector2{0, 0}, 0.0f, tint);
}

void Game::unloadGoodsIcons() {
    for (Texture2D& t : m_goodsIconTex)
        if (t.id) { UnloadTexture(t); t = {}; }
}

// ─── The goods map view ──────────────────────────────────────────────────
//
// Resources view, the four goods buttons after the five deposits: every
// province shaded by how its owner stands on one good. Red is short, grey is
// just covered, green is a surplus. Cover in turns for consumer goods and
// fuel, the reserve's fill for machinery and munitions -- the same two kinds
// of number the Goods tab shows.
void Game::generateGoodsMapTable(int good) {
    m_resourceTable.assign(MapRenderer::kOverlayEntries, Color{60, 60, 60, 255});
    m_resourceTable[0] = Color{0, 0, 0, 255};
    if (!m_goodsEconomy || good < 0 || good >= GOOD_COUNT) return;
    std::unordered_map<int, Color> byCountry;
    auto colourFor = [&](int cid) -> Color {
        auto hit = byCountry.find(cid);
        if (hit != byCountry.end()) return hit->second;
        Color col{70, 70, 70, 255};
        auto pr = m_countryProduction.find(cid);
        auto sp = m_countryStockpiles.find(cid);
        if (pr != m_countryProduction.end() && sp != m_countryStockpiles.end()) {
            const float held = sp->second.goods[good];
            const float dem = pr->second.demand[good];
            // 0 = empty, 1 = exactly covered, 2 = double or more.
            float t = 1.0f;
            if (good == GOOD_CONSUMER) t = std::min(2.0f, pr->second.livingStandards + held / std::max(dem, 0.01f));
            else if (dem > kStockEps) t = std::min(2.0f, held / dem);
            else t = held > kStockEps ? 2.0f : 1.0f;
            const Color red{210, 60, 50, 255}, grey{120, 120, 125, 255}, green{70, 190, 90, 255};
            col = t < 1.0f ? mix(red, grey, t) : mix(grey, green, t - 1.0f);
        }
        byCountry[cid] = col;
        return col;
    };
    const int n = std::min<int>(MapRenderer::kOverlayEntries, (int)m_provinceCountryLookup.size());
    for (int pid = 1; pid < n; ++pid) {
        const int cid = m_provinceCountryLookup[(size_t)pid];
        if (cid <= 0 || cid == UNC_CID || cid == BLC_CID) continue;
        if (m_fogOfWar && fogHides(pid)) continue;
        m_resourceTable[(size_t)pid] = colourFor(cid);
    }
}

// ─── The shortage chip ───────────────────────────────────────────────────
//
// Under the player banner, while anything is short: an icon per shortage, and
// a click opens Economy > Goods, where the effects are spelled out. Nothing at
// all when the country is covered, so it is never noise.
void Game::drawGoodsShortageChip() {
    if (!m_goodsEconomy || m_playerCountryId <= 0 || m_playerCountryId == SPC_CID || sheetOpen()) return;
    auto pr = m_countryProduction.find(m_playerCountryId);
    if (pr == m_countryProduction.end()) return;
    float cover, unfuelled;
    goodsShortageState(m_playerCountryId, cover, unfuelled);
    std::vector<int> icons;
    if (pr->second.livingStandards < 0.995f) icons.push_back(odicons::ICON_CONSUMER);
    if (cover < 0.995f) icons.push_back(odicons::ICON_MUNITIONS);
    if (unfuelled > 0.005f) icons.push_back(odicons::ICON_FUEL);
    auto sp = m_countryStockpiles.find(m_playerCountryId);
    if (sp != m_countryStockpiles.end() && pr->second.demand[GOOD_MACHINERY] > kStockEps &&
        sp->second.goods[GOOD_MACHINERY] < pr->second.demand[GOOD_MACHINERY] * 0.995f)
        icons.push_back(odicons::ICON_MACHINERY);
    if (icons.empty()) return;

    const int fs = 14, ic = 18;
    const char* label = T("Shortages");
    const int tw = MeasureText(label, fs);
    const float w = 12 + tw + 8 + icons.size() * (ic + 4) + 6;
    // Right of the banner, where nothing else sits; under it on a phone,
    // where the banner is the full width.
    const Rectangle r = compactHud() ? Rectangle{12, 70, w, 28} : Rectangle{372, 8, w, 28};
    const bool hov = !m_paused && CheckCollisionPointRec(getMouse(), r);
    const Color bad = odPalette::of(odPalette::Role::Bad);
    DrawRectangleRec(r, hov ? Color{70, 24, 24, 235} : Color{45, 16, 16, 220});
    DrawRectangleLinesEx(r, 1, bad);
    DrawText(label, (int)r.x + 10, (int)(r.y + (r.height - fs) / 2), fs, WHITE);
    float x = r.x + 12 + tw + 8;
    for (int icon : icons) {
        drawGoodsIcon(icon, x, r.y + (r.height - ic) / 2, (float)ic, iconColour(icon));
        x += ic + 4;
    }
    if (hov) m_uiHint = T("Some goods are short. Click for what it is costing you.");
    if (hov && clickReleasedHere()) {
        m_inClaims = m_inPolitics = m_inMonuments = false;
        m_inEconomy = true;
        m_activeSidebarTab = 2;
        m_economyTab = 3;
        Audio::get().playSfx("click");
    }
}

// ─── Shared drawing ──────────────────────────────────────────────────────

namespace {

/// A square sheet-style button with an icon in it.
bool iconButton(Game& g, Rectangle r, int icon, bool on, bool enabled, const Rectangle* within,
                Vector2 mouse, bool paused, bool clicked) {
    const bool hov = enabled && !paused && CheckCollisionPointRec(mouse, r) &&
                     (!within || CheckCollisionPointRec(mouse, *within));
    DrawRectangleRec(r, on ? Color{46, 58, 74, 255} : hov ? Color{40, 49, 62, 255} : kBand);
    DrawRectangleLinesEx(r, 1, on ? iconColour(icon) : hov ? kEdge : kRule);
    const float s = std::min(r.width, r.height) - 8;
    Color tint = iconColour(icon);
    if (!enabled) tint = ColorAlpha(tint, 0.35f);
    else if (!on && !hov) tint = ColorAlpha(tint, 0.6f);
    g.drawGoodsIcon(icon, r.x + (r.width - s) / 2, r.y + (r.height - s) / 2, s, tint);
    return hov && clicked;
}

void bar(Rectangle r, float frac, Color c, float mark = -1.0f) {
    DrawRectangleRec(r, kTrack);
    DrawRectangleRec({r.x, r.y, r.width * std::clamp(frac, 0.0f, 1.0f), r.height}, c);
    if (mark >= 0.0f && mark <= 1.0f)
        DrawRectangleRec({r.x + r.width * mark - 1, r.y - 2, 2, r.height + 4}, kDim);
}

}  // namespace

// ─── Economy > Market ────────────────────────────────────────────────────

void Game::drawEconomyMarket(Rectangle c) {
    const int cid = m_playerCountryId;
    Country* me = m_countries.getCountry(cid);
    if (!me) return;
    ensureGoodsPrices();
    const Color good = odPalette::of(odPalette::Role::Good);
    const Color bad  = odPalette::of(odPalette::Role::Bad);
    const Vector2 mouse = getMouse();
    const bool clicked = clickReleasedHere();
    const float x0 = c.x + 24, w = std::min(c.width - 48, 1320.0f);
    float y = c.y + 18;

    fitted(T("Buy and sell at world prices. Orders settle when you end the turn: after your factories run, before your people eat."),
           x0, y, w, 16, kInk);
    y += 24;
    fitted(T("Goods are priced by how short the world is of them. Auto-buy tops a good up to what you need each turn, while the money lasts."),
           x0, y, w, 15, kDim);
    y += 34;

    // The step the buttons trade in.
    DrawText(T("Trade in steps of"), (int)x0, (int)y + 6, 15, kDim);
    float sx = x0 + MeasureText(T("Trade in steps of"), 15) + 12;
    for (int step : {1, 10, 100, 1000}) {
        if (sheetButton({sx, y, 64, 28}, TextFormat("%d", step), true, m_goodsMarketQty == step, 15))
            m_goodsMarketQty = step;
        sx += 68;
    }
    y += 44;

    // Columns.
    const float cName = x0 + 40, cHeld = x0 + w * 0.22f, cBuy = x0 + w * 0.31f, cSell = x0 + w * 0.39f,
                cTrend = x0 + w * 0.47f, cOrder = x0 + w * 0.60f, cBtn = x0 + w * 0.72f;
    DrawText(T("Held"), (int)cHeld, (int)y, 14, kDim);
    DrawText(T("Buy at"), (int)cBuy, (int)y, 14, kDim);
    DrawText(T("Sell at"), (int)cSell, (int)y, 14, kDim);
    DrawText(T("Price, last turns"), (int)cTrend, (int)y, 14, kDim);
    DrawText(T("This turn"), (int)cOrder, (int)y, 14, kDim);
    y += 22;
    DrawRectangleRec({x0, y - 4, w, 1}, kRule);

    const CountryStockpile sp = m_countryStockpiles.count(cid) ? m_countryStockpiles.at(cid) : CountryStockpile{};
    const int order[odmarket::ITEMS] = {4, 5, 6, 7, 0, 1, 2, 3};   // goods first, then raw
    for (int k = 0; k < odmarket::ITEMS; ++k) {
        const int item = order[k];
        if (k == 4) {
            y += 8;
            DrawText(T("Raw materials"), (int)x0, (int)y, 15, kDim);
            y += 22;
        }
        const float rowH = 40;
        const int icon = itemIcon(item);
        drawGoodsIcon(icon, x0, y + 4, 30, iconColour(icon));
        fitted(itemName(item), cName, y + 11, cHeld - cName - 8, 17, kInk);
        DrawText(qty(heldOf(sp, item)).c_str(), (int)cHeld, (int)y + 11, 17, kInk);
        DrawText(TextFormat("$%.2f", marketUnitPrice(item, true)), (int)cBuy, (int)y + 11, 16, kInk);
        DrawText(TextFormat("$%.2f", marketUnitPrice(item, false)), (int)cSell, (int)y + 11, 16, kInk);
        if (odmarket::isGood(item) && m_goodsPriceHist.size() >= 2) {
            std::vector<float> hist;
            for (const auto& row : m_goodsPriceHist) hist.push_back(row[(size_t)item]);
            sheetPlot({cTrend, y + 6, cOrder - cTrend - 24, rowH - 12}, {{&hist, iconColour(icon)}}, false);
        } else if (odmarket::isRaw(item)) {
            DrawText(T("fixed"), (int)cTrend, (int)y + 12, 14, kDim);
        }
        const float q = pendingMarketQty(cid, item);
        if (std::fabs(q) > kStockEps) {
            const float money = q > 0 ? -q * marketUnitPrice(item, true) : -q * marketUnitPrice(item, false);
            DrawText(TextFormat(q > 0 ? T("buy %s") : T("sell %s"), qty(std::fabs(q)).c_str()),
                     (int)cOrder, (int)y + 4, 15, q > 0 ? kWarn : good);
            DrawText(TextFormat("%s$%.0f", money < 0 ? "-" : "+", std::fabs(money)), (int)cOrder, (int)y + 21, 13,
                     money < 0 ? bad : good);
        }
        float bx = cBtn;
        const float step = (float)m_goodsMarketQty;
        if (sheetButton({bx, y + 5, 70, 30}, T("Buy"), true, false, 15)) { queueMarketOrder(cid, item, step); Audio::get().playSfx("click"); }
        bx += 74;
        const bool canSell = heldOf(sp, item) + std::min(0.0f, q) > kStockEps;
        if (sheetButton({bx, y + 5, 70, 30}, T("Sell"), canSell, false, 15)) {
            queueMarketOrder(cid, item, -std::min(step, heldOf(sp, item) + std::min(0.0f, q)));
            Audio::get().playSfx("click");
        }
        bx += 74;
        if (sheetButton({bx, y + 5, 64, 30}, T("Clear"), std::fabs(q) > kStockEps, false, 14))
            queueMarketOrder(cid, item, -q);
        bx += 70;
        if (odmarket::isGood(item)) {
            const int gd = odmarket::goodOf(item);
            const bool on = marketAutoFill(cid, gd);
            if (sheetButton({bx, y + 5, std::max(90.0f, x0 + w - bx), 30}, T("Auto-buy"), true, on, 14)) {
                setMarketAutoFill(cid, gd, !on);
                Audio::get().playSfx("click");
            }
        }
        (void)mouse; (void)clicked;
        y += rowH + 4;
        DrawRectangleRec({x0, y - 3, w, 1}, kRule);
    }

    y += 14;
    const float cost = pendingMarketCost(cid);
    DrawText(TextFormat(T("This turn's orders: %s$%.0f"), cost > 0 ? "-" : "+", std::fabs(cost)), (int)x0, (int)y, 18,
             cost > 0 ? (cost > me->treasury ? bad : kWarn) : good);
    DrawText(TextFormat(T("Treasury: $%.0f"), me->treasury), (int)(x0 + w * 0.40f), (int)y, 18, kInk);
    if (cost > me->treasury)
        DrawText(T("More than the treasury holds: buys are filled until the money runs out."),
                 (int)x0, (int)y + 26, 15, bad);
    auto pr = m_countryProduction.find(cid);
    if (pr != m_countryProduction.end() && (pr->second.marketSpent > 0 || pr->second.marketEarned > 0))
        DrawText(TextFormat(T("Last turn: spent $%.0f, earned $%.0f on the market."),
                            pr->second.marketSpent, pr->second.marketEarned),
                 (int)x0, (int)y + 50, 15, kDim);
}

// ─── Economy > Factories ─────────────────────────────────────────────────

void Game::drawEconomyFactories(Rectangle c) {
    const int cid = m_playerCountryId;
    if (!m_countries.getCountry(cid)) return;
    const Vector2 mouse = getMouse();
    const bool clicked = clickReleasedHere();
    const float x0 = c.x + 24, w = std::min(c.width - 48, 1320.0f);
    float y = c.y + 18;

    std::vector<int> rows;
    for (int pid : provincesOf(cid)) {
        auto ind = m_provinceIndustry.find(pid);
        if (ind != m_provinceIndustry.end() && ind->second.level > 0) rows.push_back(pid);
    }
    std::stable_sort(rows.begin(), rows.end(), [&](int a, int b) {
        return m_provinceIndustry.at(a).level > m_provinceIndustry.at(b).level;
    });
    const int directed = directedFactories(cid), allowed = directableFactories(cid);

    fitted(T("Every province with factories, and what it makes. Direct one to pin it to a good; the rest follow your production priority."),
           x0, y, w, 16, kInk);
    y += 24;
    DrawText(TextFormat(T("Directed: %d of %d your economic system allows."), directed, allowed), (int)x0, (int)y, 16,
             directed >= allowed ? kWarn : kDim);
    y += 34;

    const float cName = x0, cLevel = x0 + w * 0.30f, cMaking = x0 + w * 0.38f, cOut = x0 + w * 0.56f, cHow = x0 + w * 0.64f,
                cBtn = x0 + w * 0.72f;
    DrawText(T("Province"), (int)cName, (int)y, 14, kDim);
    DrawText(T("Level"), (int)cLevel, (int)y, 14, kDim);
    DrawText(T("Making"), (int)cMaking, (int)y, 14, kDim);
    DrawText(T("Output"), (int)cOut, (int)y, 14, kDim);
    DrawText(T("Set by"), (int)cHow, (int)y, 14, kDim);
    y += 22;
    DrawRectangleRec({x0, y - 4, w, 1}, kRule);

    const float rowH = 38;
    const Rectangle list{x0, y, w + 8, c.y + c.height - y - 8};
    sheetScroll(list, rows.size() * rowH, m_goodsFactoryScroll, rowH * 3);
    if (rows.empty()) {
        DrawText(T("No factories yet. Build industry in a province to make goods."), (int)x0, (int)y + 10, 16, kDim);
        return;
    }
    BeginScissorMode((int)list.x, (int)list.y, (int)list.width - 8, (int)list.height);
    for (size_t i = 0; i < rows.size(); ++i) {
        const float ry = y + i * rowH - m_goodsFactoryScroll;
        if (ry + rowH < list.y || ry > list.y + list.height) continue;
        const int pid = rows[i];
        const ProvinceIndustry& ind = m_provinceIndustry.at(pid);
        const Province* p = m_provinces.getProvinceById(pid);
        if (i % 2) DrawRectangleRec({x0, ry, w, rowH}, Color{16, 20, 27, 255});
        // A generated map names few provinces; the population screen's
        // fallback is used for the rest.
        const std::string nm = p && !p->name.empty() ? od::i18n::properName(p->name)
                                                     : std::string(TextFormat(T("province %d"), pid));
        fitted(nm, cName + 6, ry + 10, cLevel - cName - 14, 16, kInk);
        DrawText(TextFormat("%d", ind.level), (int)cLevel, (int)ry + 10, 16, kInk);
        if (ind.output >= 0 && ind.output < GOOD_COUNT) {
            const int icon = odicons::forGood(ind.output);
            drawGoodsIcon(icon, cMaking, ry + 8, 22, iconColour(icon));
            fitted(goodName(ind.output), cMaking + 28, ry + 11, cOut - cMaking - 34, 15, kInk);
            DrawText(qty(provinceGoodOutput(pid)).c_str(), (int)cOut, (int)ry + 11, 15, kInk);
        } else {
            DrawText(T("Idle"), (int)cMaking + 28, (int)ry + 11, 15, kDim);
        }
        DrawText(ind.directed ? T("You") : T("Economy"), (int)cHow, (int)ry + 11, 15, ind.directed ? kWarn : kDim);
        // Economy, then one button a good.
        float bx = cBtn;
        const bool canDirect = ind.directed || directed < allowed;
        // Hands a directed factory back; greyed while the economy already has it.
        if (sheetButton({bx, ry + 4, 96, rowH - 8}, T("Economy"), ind.directed, false, 13, &list))
            setProvinceOutput(pid, -1, cid);
        bx += 100;
        for (int g = 0; g < GOOD_COUNT; ++g) {
            const bool on = ind.directed && ind.output == g;
            if (iconButton(*this, {bx, ry + 4, rowH - 8, rowH - 8}, odicons::forGood(g), on, canDirect, &list, mouse,
                           m_paused, clicked) && !on) {
                if (setProvinceOutput(pid, g, cid)) Audio::get().playSfx("click");
            }
            if (!m_paused && CheckCollisionPointRec(mouse, {bx, ry + 4, rowH - 8, rowH - 8}) &&
                CheckCollisionPointRec(mouse, list))
                m_uiHint = canDirect ? TextFormat(T("Direct to %s"), goodName(g))
                                     : T("Your economic system allows no more directed factories.");
            bx += rowH - 4;
        }
    }
    EndScissorMode();
}

// ─── Economy > Goods ─────────────────────────────────────────────────────
//
// The one screen that answers "am I keeping up, and on what?". Everything is
// read from the CountryProduction and CountryStockpile the turn writes, so
// what the player reads is what the economy did. Cover is the honest number:
// how many turns a pile lasts at the current draw, not a one-turn flow dressed
// up as a surplus.
void Game::drawEconomyGoods(int centerX, int startY, int maxW) {
    const int cid = m_playerCountryId;
    if (cid <= 0 || !m_countries.getCountry(cid)) return;
    const Color good = odPalette::of(odPalette::Role::Good);
    const Color bad  = odPalette::of(odPalette::Role::Bad);
    const int panelW = std::min(maxW, m_screenW - 40);
    const float x0 = (float)(centerX - panelW / 2), w = (float)panelW;
    float y = (float)startY - 12;

    auto prodIt = m_countryProduction.find(cid);
    auto spIt   = m_countryStockpiles.find(cid);
    if (prodIt == m_countryProduction.end() || spIt == m_countryStockpiles.end()) {
        DrawText(T("Deposits make raw materials; your factories turn them into goods. Goods feed your people and let you build."),
                 (int)x0, (int)y, 16, LIGHTGRAY);
        DrawText(T("No production recorded yet — end a turn to see goods flow."), (int)x0, (int)y + 34, 18, kDim);
        return;
    }
    const CountryProduction& pr = prodIt->second;
    const CountryStockpile&  sp = spIt->second;

    // ── Living standards: the consumer good, in one bar, because it is the one
    // good that is also a political fact.
    {
        const float fed = pr.livingStandards;
        const Color fedCol = fed >= 0.995f ? good : (fed >= 0.75f ? kWarn : bad);
        DrawText(T("Living standards"), (int)x0, (int)y, 18, kInk);
        const int lw = MeasureText(T("Living standards"), 18);
        bar({x0 + lw + 16, y + 3, w * 0.35f, 14}, fed, fedCol);
        DrawText(TextFormat("%d%%", (int)std::lround(fed * 100.0f)), (int)(x0 + lw + 24 + w * 0.35f), (int)y, 18, fedCol);
        fitted(T("consumer goods eaten against wanted: low feeds unrest, full feeds growth"),
               x0 + lw + 80 + w * 0.35f, y + 2, w - (lw + 80 + w * 0.35f), 14, kDim);
        y += 36;
    }

    // ── One card a good.
    const char* feeds[GOOD_COUNT] = {T("your population"), T("building industry, forts, ports"),
                                     T("moving ships and armies"), T("recruiting and firing artillery")};
    const auto histIt = m_goodsStockHist.find(cid);
    const float gap = 14, cardW = (w - gap * 3) / 4, cardH = 196;
    for (int g = 0; g < GOOD_COUNT; ++g) {
        const Rectangle r{x0 + g * (cardW + gap), y, cardW, cardH};
        const int icon = odicons::forGood(g);
        const Color tint = iconColour(icon);
        DrawRectangleRec(r, kBand);
        DrawRectangleRec({r.x, r.y, r.width, 3}, tint);
        drawGoodsIcon(icon, r.x + 12, r.y + 14, 36, tint);
        fitted(goodName(g), r.x + 56, r.y + 14, r.width - 64, 18, kInk);
        fitted(feeds[g], r.x + 56, r.y + 36, r.width - 64, 13, kDim);

        const float held = sp.goods[g];
        const float use  = pr.consumed[g] > 0.0f ? pr.consumed[g] : pr.demand[g];
        const float net  = pr.produced[g] - pr.consumed[g];
        const bool reserve = (g == GOOD_MACHINERY || g == GOOD_MUNITIONS);
        DrawText(qty(held).c_str(), (int)r.x + 12, (int)r.y + 62, 26, kInk);
        DrawText(T("held"), (int)r.x + 14 + MeasureText(qty(held).c_str(), 26), (int)r.y + 72, 13, kDim);
        const Color netCol = net >= 0.0f ? good : bad;
        right(TextFormat("%s%s/t", net >= 0 ? "+" : "", qty(net).c_str()), r.x + r.width - 12, r.y + 70, 16, netCol);

        // Cover: turns of use for the two flows, the reserve's fill for the
        // two stocks -- the same pair of questions the price asks.
        float frac, mark = -1.0f;
        std::string coverText;
        Color coverCol;
        if (reserve) {
            const float need = pr.demand[g];
            frac = need > kStockEps ? held / need : 1.0f;
            coverText = TextFormat(T("reserve %d%% full"), (int)std::lround(std::min(frac, 9.99f) * 100.0f));
            coverCol = frac >= 0.995f ? good : frac >= 0.5f ? kWarn : bad;
            frac = std::min(frac, 1.0f);
        } else {
            const float turns = use > kStockEps ? held / use : (held > 0 ? 99.0f : 0.0f);
            frac = std::min(turns / 10.0f, 1.0f);
            mark = 0.2f;   // two turns
            coverText = turns >= 99.0f ? std::string(T("no draw")) : TextFormat(T("%.1f turns of cover"), turns);
            coverCol = turns >= 2.0f ? good : turns > 0.05f ? kWarn : bad;
        }
        bar({r.x + 12, r.y + 102, r.width - 24, 8}, frac, coverCol, mark);
        fitted(coverText, r.x + 12, r.y + 116, r.width - 24, 14, coverCol);

        if (histIt != m_goodsStockHist.end() && histIt->second.size() >= 2) {
            std::vector<float> h;
            for (const auto& row : histIt->second) h.push_back(row[(size_t)g]);
            sheetPlot({r.x + 12, r.y + 140, r.width - 24, 30}, {{&h, tint}});
        } else {
            fitted(T("trend after two turns"), r.x + 12, r.y + 150, r.width - 24, 12, kDim);
        }
        fitted(TextFormat(T("made %s, used %s"), qty(pr.produced[g]).c_str(), qty(pr.consumed[g]).c_str()),
               r.x + 12, r.y + 176, r.width - 24, 12, kDim);
        if (marketAutoFill(cid, g)) right(T("auto-buy"), r.x + r.width - 12, r.y + 176, 12, kWarn);
    }
    y += cardH + 20;

    // ── Where it comes from: each deposit, what was dug, and what it becomes.
    const float leftW = w * 0.56f;
    {
        DrawText(T("Raw materials into goods"), (int)x0, (int)y, 16, kInk);
        float ry = y + 26;
        const float rowH = 30;
        const float cx1 = x0 + 160, cx2 = x0 + leftW - 150;
        for (int r = 0; r < RAW_COUNT; ++r) {
            const int icon = odicons::forRaw(r);
            drawGoodsIcon(icon, x0, ry, 24, iconColour(icon));
            fitted(rawName(r), x0 + 30, ry + 4, 80, 15, kInk);
            DrawText(TextFormat("+%s", qty(pr.extracted[r]).c_str()), (int)x0 + 112, (int)ry + 5, 14, kDim);
            ry += rowH;
        }
        // The goods, right, and a line from each fixed input to what it feeds.
        float gy = y + 26;
        for (int g = 0; g < GOOD_COUNT; ++g) {
            const int icon = odicons::forGood(g);
            const GoodRecipe rec = goodInputs(g);
            for (int r = 0; r < RAW_COUNT; ++r) {
                if (rec.fixed[r] <= 0.0f) continue;
                DrawLineEx({cx1, y + 26 + r * rowH + 12}, {cx2, gy + 12}, 2.0f, ColorAlpha(iconColour(odicons::forRaw(r)), 0.7f));
            }
            drawGoodsIcon(icon, cx2 + 6, gy, 24, iconColour(icon));
            fitted(goodName(g), cx2 + 36, gy + 4, x0 + leftW - cx2 - 40, 14, kInk);
            // A unit's recipe, beside it: the lines show where the fixed input
            // comes from, and "any raw" is written rather than drawn from all four.
            std::string recipe;
            for (int r = 0; r < RAW_COUNT; ++r)
                if (rec.fixed[r] > 0.0f)
                    recipe += TextFormat("%s%.1f %s", recipe.empty() ? "" : " + ", rec.fixed[r], rawName(r));
            if (rec.any > 0.0f)
                recipe += TextFormat("%s%.2f %s", recipe.empty() ? "" : " + ", rec.any, T("any raw"));
            DrawText(recipe.c_str(), (int)(cx2 - 8 - MeasureText(recipe.c_str(), 12)), (int)gy + 14, 12, kDim);
            gy += rowH;
        }
        DrawText(T("Each line is a fixed input. Consumer goods, and part of munitions, take any raw material."),
                 (int)x0, (int)(y + 26 + (float)RAW_COUNT * rowH + 4), 13, kDim);
        DrawText(TextFormat(T("Gold stays money. Surplus raw sold this turn: $%.0f"), pr.rawSold),
                 (int)x0, (int)(y + 26 + (float)RAW_COUNT * rowH + 22), 13, kDim);
    }

    // ── Right column: what shortages cost, and the priority dial.
    {
        const float rx = x0 + leftW + 24, rw = w - leftW - 24;
        float ry = y;
        DrawText(T("Shortages"), (int)rx, (int)ry, 16, kInk);
        ry += 24;
        const std::vector<std::string> effects = goodsShortageEffects(cid);
        if (effects.empty()) {
            DrawText(T("None. Every good is covered."), (int)rx, (int)ry, 15, good);
            ry += 24;
        }
        for (const std::string& e : effects) {
            ry += odText::drawWrapped(e.c_str(), (int)rx, (int)ry, (int)rw, 14, bad) + 6;
        }
        ry += 12;
        DrawText(T("Production priority"), (int)rx, (int)ry, 16, kInk);
        ry += 22;
        fitted(T("Steers the factories you have not directed. Balanced is the default."), rx, ry, rw, 13, kDim);
        ry += 22;
        const int pri = goodsPriority(cid);
        const int steps[5] = {0, 25, 50, 75, 100};
        const char* labels[5] = {T("Civilian"), T("Lean civilian"), T("Balanced"), T("Lean war"), T("War")};
        const float bw = (rw - 4 * 4) / 5;
        for (int i = 0; i < 5; ++i) {
            if (sheetButton({rx + i * (bw + 4), ry, bw, 30}, labels[i], true, pri == steps[i], 13)) {
                setGoodsPriority(cid, steps[i]);
                Audio::get().playSfx("click");
            }
        }
        ry += 38;
        const float civ = odmarket::priorityWeight(GOOD_CONSUMER, pri), war = odmarket::priorityWeight(GOOD_MUNITIONS, pri);
        fitted(TextFormat(T("Consumer goods weighted x%.2f, fuel and munitions x%.2f."), civ, war), rx, ry, rw, 13, kDim);
        ry += 26;
        // Bills a player can fix, named rather than left to a low number.
        if (pr.factoriesTotal > 0 && pr.factoriesIdle > 0) {
            fitted(TextFormat(T("%d of %d factories idle — give them a good to make, or supply their inputs."),
                              pr.factoriesIdle, pr.factoriesTotal), rx, ry, rw, 13, kWarn);
            ry += 20;
        }
        if (pr.fuelBought > 0.005f) {
            fitted(TextFormat(T("Short of fuel: buying in %.1f/turn at a premium (-%.1f). Build refineries or take oil."),
                              pr.fuelBought, pr.fuelBought * FUEL_SHORTFALL_PRICE), rx, ry, rw, 13, kWarn);
            ry += 20;
        }
        ry += 6;
        // Trade surplus with allies: the opt-in, shown where a player reads
        // whether their surplus is leaving the country. Set in Experimental.
        DrawText(TextFormat(T("Trade surplus with allies: %s"), m_autoTradeSurplus ? T("ON") : T("OFF")),
                 (int)rx, (int)ry, 14, m_autoTradeSurplus ? good : kDim);
        ry += 20;
        fitted(m_autoTradeSurplus
                   ? T("On: spare goods go to an ally who is short — often none are, so it may sit idle. Set in Settings > Experimental.")
                   : T("Off: your goods stay home. Turn it on in Settings > Experimental to supply an ally who runs short."),
               rx, ry, rw, 13, kDim);
    }
}
