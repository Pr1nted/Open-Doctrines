// What the province panel says, in the ledger look: one page for each view of
// the map. The buttons under it, and the old layout, are in drawCountryPanel
// (Game_Render.cpp); the air and monument pages are in Game_SheetGround.cpp.

#include "Game.h"
#include "GoodsIcons.h"
#include "Sheet.h"
#include "Theme.h"   // force-included in the client, not the server
#include "GameInternals.h"
#include "Audio.h"
#include "BuildCosts.h"
#include "Nationalisation.h"
#include "Palette.h"
#include "i18n/Locale.h"

#include <algorithm>
#include <cmath>
#include <map>

using namespace odSheet;

void Game::drawProvinceFacts(Rectangle b, int pid, int cid) {
    const float x = b.x + 20, w = b.width - 40, floorY = b.y + b.height;
    const Color accent = hexToColor(m_config.accent()), good = odPalette::of(odPalette::Role::Good), bad = odPalette::of(odPalette::Role::Bad);
    const bool mine = cid == m_playerCountryId;
    const Country* country = m_countries.getCountry(cid);
    if (!country) return;
    float y = b.y + 14;
    auto head = [&](const char* name, const std::string& v = "", Color c = kInk) {
        if (y + 34 > floorY) return false;
        right(v.c_str(), x + w, y + 2, 17, c);
        fitted(name, x, y, w - MeasureText(v.c_str(), 17) - 12, 19, WHITE, 12);
        DrawRectangleRec({x, y + 28, w, 1}, kEdge);
        y += 29;
        return true;
    };
    auto row = [&](const char* name, const std::string& v, Color c = kInk) { if (y + 35 <= floorY) y = sheetFact(name, v, x, y, w, c); };
    auto bar = [&](float share, Color c) {
        if (y + 22 > floorY) return;
        DrawRectangleRec({x, y + 10, w, 8}, kTrack);
        DrawRectangleRec({x, y + 10, w * std::clamp(share, 0.0f, 1.0f), 8}, c);
        y += 26;
    };
    auto popAt = [&]() -> long long { auto f = m_provincePopulations.find(pid); return f == m_provincePopulations.end() ? 0 : (long long)f->second; };
    auto claims = [&] {
        const auto it = m_claimsByProvince.find(pid);
        if (it == m_claimsByProvince.end() || it->second.empty() || y + 64 > floorY) return;
        y += 10;
        head(T("Claimed by"), "", kWarn);
        for (const std::string& iso : it->second) {
            if (y + 30 > floorY) return;
            const Country* c = m_countries.getCountryByCode(iso);
            if (auto f = c ? m_countryFlags.find(c->id) : m_countryFlags.end(); f != m_countryFlags.end() && f->second.id)
                DrawTexturePro(f->second, {0, 0, (float)f->second.width, (float)f->second.height}, {x, y + 7, 32, 16}, {0, 0}, 0, WHITE);
            fitted(diploDisplayName(iso), x + 44, y + 7, w - 44, 16, kInk, 10);
            y += 30;
        }
    };
    const ProvinceIndustry none{};
    const auto indIt = m_provinceIndustry.find(pid);
    const ProvinceIndustry& ind = indIt != m_provinceIndustry.end() ? indIt->second : none;
    static const char* kRoman[] = {"0", "I", "II", "III", "IV", "V", "VI", "VII", "VIII", "IX", "X"};
    auto roman = [&](int v) { return kRoman[std::clamp(v, 0, 10)]; };
    const float unrest = getProvinceRebellionChance(pid);
    const Color unrestC = unrest < 20 ? good : unrest < 50 ? kWarn : bad;

    switch (m_activeViewTab) {
    case 1: {   // ── The people ──
        const float share = m_cachedCountryPop > 0 ? 100.0f * popAt() / m_cachedCountryPop : 0;
        head(T("Population"), formatPop(popAt()));
        row(T("Of the country"), TextFormat("%.1f%%", share));
        row(T("Unrest"), TextFormat("%.1f%%", unrest), unrestC);

        // Its politics against the country's average, and the two numbers.
        const auto groups = m_provinceMinorities.find(pid);
        const bool peoples = groups != m_provinceMinorities.end() && !groups->second.empty();
        const float size = std::min(150.0f, floorY - y - (peoples ? 130 : 20));
        if (const auto pc = m_provinceCompass.find(pid); pc != m_provinceCompass.end() && size >= 90) {
            y += 14;
            const Rectangle r{x, y, size, size};
            const float cx = r.x + size / 2, cy = r.y + size / 2, k = (size / 2 - 6) / 100;
            auto at = [&](float e, float s) { return Vector2{cx + std::clamp(e, -100.0f, 100.0f) * k, cy + std::clamp(s, -100.0f, 100.0f) * k}; };
            DrawRectangleRec(r, kBand);
            DrawRectangleRec({r.x, cy, size, 1}, kEdge);
            DrawRectangleRec({cx, r.y, 1, size}, kEdge);
            DrawRectangleLinesEx(r, 1, kEdge);
            const Vector2 avg = at(m_cachedAvgCompass.x, m_cachedAvgCompass.y), p = at(pc->second.x, pc->second.y);
            DrawRectangleRec({avg.x - 6, avg.y - 1, 12, 3}, kDim);
            DrawRectangleRec({avg.x - 1, avg.y - 6, 3, 12}, kDim);
            DrawCircleV(p, 6, accent);
            const float tx = x + size + 18, tw = w - size - 18;
            auto side = [&](float ty, const char* a, const char* c, float v) {
                fitted(v < 0 ? a : c, tx, ty, tw, 16, kInk, 10);
                right(TextFormat("%.0f", std::fabs(v)), x + w, ty + 22, 20, WHITE);
                DrawRectangleRec({tx, ty + 48, tw, 1}, kRule);
            };
            side(y + 2, T("Left"), T("Right"), pc->second.x);
            side(y + 62, T("Authoritarian"), T("Liberal"), pc->second.y);
            y += size + 4;
        }
        if (!peoples) break;
        y += 12;
        if (!head(T("Ethnic Groups"))) break;
        // What the government does about them: Game_Population.cpp.
        if (mine && y + 40 <= floorY) {
            if (sheetButton({x, y + 4, w, 30}, T("Population actions"), true, false, 15)) {
                m_popActionsPid = pid;
                m_popActionsGroup.clear();
                m_popActionsKind = 0;
                m_popActionsScroll = 0;
            }
            y += 42;
        }
        auto colour = [&](const std::string& n) { auto c = m_minorityColors.find(n); return c != m_minorityColors.end() ? c->second : GRAY; };
        std::vector<MinorityGroup> gs(groups->second.begin(), groups->second.end());
        std::sort(gs.begin(), gs.end(), [](const auto& a, const auto& c) { return a.pct != c.pct ? a.pct > c.pct : a.name < c.name; });
        if (y + 26 <= floorY) {               // all of them, as one bar
            float at = x;
            for (const auto& g : gs) {
                const float gw = std::min(w * g.pct / 100, x + w - at);
                DrawRectangleRec({at, y + 10, gw, 10}, colour(g.name));
                at += gw;
            }
            y += 30;
        }
        for (const auto& g : gs) {
            if (y + 24 > floorY) break;
            DrawRectangleRec({x, y + 5, 12, 12}, colour(g.name));
            fitted(od::i18n::properName(g.name), x + 22, y + 3, w - 90, 15, kInk, 10);
            right(TextFormat("%.1f%%", g.pct), x + w, y + 3, 15, kDim);
            y += 24;
        }
        break;
    }
    case 2: {   // ── The factories ──
        const int cap = provinceIndustryCapacity(pid);
        head(T("Industry"), TextFormat(T("%s of %s"), roman(ind.level), roman(cap)), ind.level >= cap ? kWarn : kInk);
        // Every level this land could carry, and what stands above it (kept
        // from before the limit).
        if (y + 26 <= floorY) {
            const int n = std::max({cap, ind.level, 1});
            const float gap = 4, cw = (w - gap * (n - 1)) / n;
            for (int i = 0; i < n; ++i) DrawRectangleRec({x + i * (cw + gap), y + 10, cw, 8}, i < ind.level ? (i < cap ? accent : kWarn) : kTrack);
            y += 26;
        }
        row(T("Income"), TextFormat("%.1f", ind.income));
        const float eff = provinceResourceIncome(pid);
        row(T("Resource income"), eff > ind.resourceIncome + 0.05f ? TextFormat(T("%.1f (base %.1f)"), eff, ind.resourceIncome) : TextFormat("%.1f", ind.resourceIncome));
        row(T("Population bonus"), TextFormat("%+.0f%%", (ind.popModifier - 1) * 100));
        if (m_goodsEconomy && ind.level > 0) {
            const bool out = ind.output >= 0 && ind.output < GOOD_COUNT;
            row(T("Making"), out ? std::string(goodName(ind.output)) : std::string(T("nothing")), out ? kInk : kWarn);
        }
        if (!ind.specialization.empty()) {
            row(T("Speciality"), od::i18n::tr(ind.specialization));
            if (const auto r = m_provinceResources.find(pid); r != m_provinceResources.end()) {
                const auto& p = r->second;
                const ProvinceResource* all[5] = {&p.oil, &p.gold, &p.rubber, &p.gemstones, &p.metal};
                static const char* names[5] = {"Oil", "Gold", "Rubber", "Gemstones", "Metal"};
                for (int i = 0; i < 5; ++i)
                    if (ind.specialization == names[i] && all[i]->boost > 0) row(T("From the speciality"), TextFormat("+%.1f%%", all[i]->boost), good);
            }
        }
        if (const float ramp = provinceNationalisationRamp(pid); ramp > 0)
            row(T("State-owned"), TextFormat("%.0f%%", ramp * 100), accent);
        break;
    }
    case 3: {   // ── The walls ──
        const int lv = ind.fortification, most = std::max(5, lv);
        head(T("Fortification"), TextFormat(T("%d of %d"), lv, most));
        if (y + 26 <= floorY) {
            const float gap = 4, cw = (w - gap * (most - 1)) / most;
            for (int i = 0; i < most; ++i) DrawRectangleRec({x + i * (cw + gap), y + 10, cw, 8}, i < lv ? accent : kTrack);
            y += 26;
        }
        row(T("Defenders fight"), TextFormat("+%d%%", lv * 10), lv ? good : kDim);
        break;
    }
    case 4: {   // ── Where they stand with everyone ──
        claims();
        struct Stand { int order; std::string name; int cid; };
        std::vector<Stand> all;
        auto add = [&](const std::string& iso, const auto& r) {
            const int o = r.war ? 0 : r.alliance ? 1 : r.guarantee ? 2 : r.nonAggression ? 3 : -1;
            const Country* c = o < 0 ? nullptr : m_countries.getCountryByCode(iso);
            if (c) all.push_back({o, od::i18n::properName(c->name), c->id});
        };
        if (const auto f = m_relations.find(country->isoA3); f != m_relations.end() && !f->second.empty())
            for (const auto& [iso, r] : f->second) add(iso, r);
        else                                   // only what others say of them
            for (const auto& [iso, t] : m_relations)
                if (auto r = t.find(country->isoA3); r != t.end()) add(iso, r->second);
        std::sort(all.begin(), all.end(), [](const Stand& a, const Stand& c) { return a.order != c.order ? a.order < c.order : a.name < c.name; });
        if (y > b.y + 20) y += 12;
        if (all.empty()) { if (y + 24 < floorY) DrawText(T("No wars and no pacts"), (int)x, (int)y + 4, 17, kDim); break; }
        const char* names[4] = {T("At war with"), T("Allied with"), T("Guaranteed with"), T("Non-aggression with")};
        const Color cols[4] = {odPalette::relation(odPalette::Rel::War), odPalette::relation(odPalette::Rel::Alliance),
                               odPalette::relation(odPalette::Rel::Guarantee), odPalette::relation(odPalette::Rel::NonAggression)};
        int counts[4] = {}, kinds = 0;
        for (const Stand& s : all) ++counts[s.order];
        for (int c : counts) kinds += c > 0;
        const float rowH = 28, headH = 36;
        const Rectangle list{b.x, y, b.width - 4, floorY - y};
        sheetScroll(list, all.size() * rowH + kinds * headH, m_provinceListScroll, 48);
        BeginScissorMode((int)list.x, (int)list.y, (int)list.width, (int)list.height);
        float ry = y - m_provinceListScroll;
        int at = -1;
        for (const Stand& s : all) {
            if (s.order != at) {
                at = s.order;
                DrawRectangleRec({x, ry + 12, 10, 10}, cols[at]);
                fitted(names[at], x + 20, ry + 8, w - 60, 16, WHITE, 10);
                right(TextFormat("%d", counts[at]), x + w, ry + 8, 16, kDim);
                DrawRectangleRec({x, ry + headH - 4, w, 1}, kEdge);
                ry += headH;
            }
            if (ry + rowH > list.y && ry < list.y + list.height) {
                if (auto f = m_countryFlags.find(s.cid); f != m_countryFlags.end() && f->second.id)
                    DrawTexturePro(f->second, {0, 0, (float)f->second.width, (float)f->second.height}, {x, ry + 6, 32, 16}, {0, 0}, 0, WHITE);
                fitted(s.name, x + 44, ry + 6, w - 52, 15, kInk, 10);
            }
            ry += rowH;
        }
        EndScissorMode();
        break;
    }
    case 5: drawProvinceGarrison({x, y, w, floorY - y}, pid); break;
    case 6: {   // ── The harbour ──
        const auto port = m_provincePorts.find(pid);
        const int lv = port != m_provincePorts.end() ? port->second.level : 0;
        head(T("Port|the harbour a ship is built in"), lv ? std::string(TextFormat(T("%d of %d"), lv, 3)) : std::string(T("none")), lv ? kInk : kDim);
        if (y + 26 <= floorY) {
            const float gap = 4, cw = (w - gap * 2) / 3;
            for (int i = 0; i < 3; ++i) DrawRectangleRec({x + i * (cw + gap), y + 10, cw, 8}, i < lv ? accent : kTrack);
            y += 26;
        }
        if (mine || fogKnowsCountry(cid)) {
            std::map<std::string, int> fleet;
            int n = 0;
            for (const NavyShip& s : m_ships) if (s.countryId == cid) { ++fleet[s.type]; ++n; }
            y += 8;
            head(T("The whole navy"), TextFormat("%d", n));
            for (const auto& [type, k] : fleet)
                row(type == "carrier" ? T("Carriers") : type == "destroyer" ? T("Destroyers") : type == "boat" ? T("Boats") : T(type.c_str()), TextFormat("%d", k));
        }
        break;
    }
    case 7: {   // ── What is in the ground ──
        if (!head(T("Resources"))) break;
        const auto f = m_provinceResources.find(pid);
        if (f == m_provinceResources.end()) { DrawText(T("Nothing worth mining"), (int)x, (int)y + 10, 16, kDim); break; }
        const auto& p = f->second;
        const ProvinceResource* all[5] = {&p.oil, &p.gold, &p.rubber, &p.gemstones, &p.metal};
        for (int i = 0; i < 5 && y + 35 <= floorY; ++i) {
            const bool on = i == m_activeResourceIdx;
            if (on) DrawRectangleRec({b.x, y, b.width - 2, 35}, kBand);
            const bool some = all[i]->amount > 0.05f;
            right(TextFormat("+%.1f%%", all[i]->boost), x + w, y + 9, 16, some ? good : kDim);
            right(TextFormat("%.1f", all[i]->amount), x + w - 84, y + 9, 16, some ? kInk : kDim);
            // The deposit's icon (GoodsIcons.h), in RESOURCE_NAMES order.
            static const int kResIcon[5] = {odicons::ICON_OIL, odicons::ICON_GOLD, odicons::ICON_RUBBER,
                                            odicons::ICON_GEMSTONES, odicons::ICON_METAL};
            const odicons::Rgb t = odicons::tint((odicons::Id)kResIcon[i]);
            drawGoodsIcon(kResIcon[i], x, y + 7, 20, Color{t.r, t.g, t.b, (unsigned char)(some ? 255 : 110)});
            fitted(T(RESOURCE_NAMES[i]), x + 26, y + 9, w - 176, 16, on ? accent : some ? kInk : kDim, 10);
            DrawRectangleRec({x, y + 35, w, 1}, kRule);
            y += 36;
        }
        if (y + 40 <= floorY)
            odText::drawWrapped(T("How much is there, and what it adds to the income of a factory that specialises in it."), (int)x, (int)y + 10, (int)w, 14, kDim);
        break;
    }
    default: {  // ── The province, and the country it is in ──
        head(T("Province"));
        row(T("Population"), formatPop(popAt()));
        row(T("Industry"), roman(ind.level));
        if (ind.fortification) row(T("Fortification"), TextFormat("%d", ind.fortification));
        if (pid > 0) row(T("Unrest"), TextFormat("%.1f%%", unrest), unrestC);
        y += 12;
        if (head(T("Country"))) {
            row(T("Income"), m_cachedCountryIncome < 0 ? std::string(T("unknown")) : std::string(TextFormat("%.1f", m_cachedCountryIncome)), m_cachedCountryIncome < 0 ? kDim : accent);
            row(T("Population"), formatPop(m_cachedCountryPop));
            row(T("Industrial provinces"), TextFormat("%d", m_cachedIndustryCount));
        }
        if (m_showClaims) claims();
    }
    }
}

// Who is standing here. Ours by kind, then everybody else's by country; a click
// on one of ours aims the next order at that kind alone. The numbers are the
// resolver's own: see the notes over the old layout in Game_Render.cpp.
void Game::drawProvinceGarrison(Rectangle b, int pid) {
    const Color accent = hexToColor(m_config.accent()), good = odPalette::of(odPalette::Role::Good), bad = odPalette::of(odPalette::Role::Bad);
    const float x = b.x, w = b.width, floorY = b.y + b.height;
    float y = b.y;
    m_armyRowHits.clear();
    struct Row { std::string label; long long men; Color col; int type; bool ours; int cid; };
    std::vector<Row> rows;
    ForceComposition force;
    long long ours = 0, byType[TROOP_TYPE_COUNT] = {};
    if (const auto it = m_provinceArmies.find(pid); it != m_provinceArmies.end()) {
        std::map<int, long long> others;
        for (const ArmyUnit& u : it->second) {
            if (u.count <= 0) continue;
            if (u.countryId == m_playerCountryId) { byType[(int)u.type] += u.count; ours += u.count; force.add(u.type, u.count); }
            else others[u.countryId] += u.count;
        }
        if (ours > 0) rows.push_back({T("All our troops"), ours, WHITE, -1, true, 0});
        for (int t = 0; t < (int)TROOP_TYPE_COUNT; ++t)
            if (byType[t] > 0) rows.push_back({T(TROOP_TYPES[t].name), byType[t], kInk, t, true, 0});
        for (const auto& [c, n] : others) {
            const Country* o = m_countries.getCountry(c);
            rows.push_back({o ? od::i18n::properName(o->name) : std::string(T("Unknown")), n, kDim, -1, false, c});
        }
    }
    DrawText(T("Garrison"), (int)x, (int)y, 19, WHITE);
    if (ours > 0) right(formatTroops(ours).c_str(), x + w, y + 2, 17, kInk);
    DrawRectangleRec({x, y + 28, w, 1}, kEdge);
    y += 36;

    // How wide the front is, and how much of it is filled: past that, more men
    // are a reserve.
    const long long width = combatWidth(pid);
    const double needed = force.frontageNeeded();
    if (floorY - y > 110) {
        const bool full = width > 0 && needed >= (double)width && needed > 0;
        const std::string say = needed <= 0 ? std::string(T("nobody on it"))
                              : full ? std::string(TextFormat(T("full - %s in reserve"), formatTroops((long long)(needed - (double)width)).c_str()))
                                     : std::string(TextFormat(T("%.0f%% filled"), width > 0 ? needed / width * 100 : 0.0));
        int fs = 14;
        const std::string r = odText::fitToWidth(say, (int)(w * 0.52f), fs, 10);
        right(r.c_str(), x + w, y, fs, full ? kWarn : kDim);
        fitted(TextFormat(T("Front %s wide"), formatTroops(width).c_str()), x, y, w * 0.46f, 14, kDim, 10);
        DrawRectangleRec({x, y + 21, w, 6}, kTrack);
        DrawRectangleRec({x, y + 21, width > 0 ? w * (float)std::min(1.0, needed / (double)width) : 0, 6}, full ? kWarn : accent);
        y += 38;
    }
    // What happened here last turn, from the reader's side.
    if (const BattleRecord* r = battleAt(pid); r && floorY - y > 100) {
        const bool attacking = r->attackerCid == m_playerCountryId, won = r->walkIn || r->atkPower > r->defPower;
        const char* line = r->walkIn ? (attacking ? T("Walked in unopposed") : T("Lost without a fight"))
                         : attacking ? (won ? T("Your assault carried") : T("Your assault was repulsed"))
                                     : (won ? T("You were driven out") : T("You held"));
        fitted(line, x, y, w, 16, attacking == won ? good : bad, 11);
        y += 22;
        if (!r->walkIn) {
            y += odText::drawWrapped(TextFormat(T("%s sent, %s lost, against %s"), formatTroops(r->sent).c_str(), formatTroops(std::max(0LL, (long long)(r->sent - r->survivors))).c_str(),
                                                formatTroops(r->defenders).c_str()), (int)x, (int)y, (int)w, 13, kDim) + 2;
            if (r->sent > 0 && r->engaged < r->sent)
                y += odText::drawWrapped(TextFormat(T("only %s of them could reach the line"), formatTroops(r->engaged).c_str()), (int)x, (int)y, (int)w, 13, kWarn);
        }
        y += 8;
    }
    if (rows.empty()) { DrawText(T("No garrison"), (int)x, (int)y + 4, 16, kDim); return; }
    const float rowH = 28;
    const Rectangle list{x - 8, y, w + 20, std::max(rowH, std::min(floorY - y, rows.size() * rowH))};
    int scroll = (int)m_armyListScroll;
    sheetScroll(list, rows.size() * rowH, scroll, 28);
    m_armyListScroll = (float)scroll;
    BeginScissorMode((int)list.x, (int)list.y, (int)list.width, (int)list.height);
    for (size_t i = 0; i < rows.size(); ++i) {
        const Row& r = rows[i];
        const Rectangle box{list.x, y + i * rowH - scroll, list.width - 8, rowH - 1};
        if (box.y + rowH < list.y || box.y > list.y + list.height) continue;
        const bool hov = !m_paused && r.ours && CheckCollisionPointRec(getMouse(), list) && CheckCollisionPointRec(getMouse(), box);
        const bool sel = r.ours && m_armyTypeFilter == r.type && (r.type >= 0);
        if (sel || hov) DrawRectangleRec(box, sel ? Color{38, 47, 60, 255} : kBand);
        if (sel) DrawRectangleLinesEx(box, 1, accent);
        const float in = r.type >= 0 ? 14 : 0;
        if (!r.ours)
            if (auto f = m_countryFlags.find(r.cid); f != m_countryFlags.end() && f->second.id)
                DrawTexturePro(f->second, {0, 0, (float)f->second.width, (float)f->second.height}, {x, box.y + 6, 32, 16}, {0, 0}, 0, WHITE);
        fitted(r.label, x + (r.ours ? in : 42), box.y + 6, w - 90 - in, 15, r.col, 10);
        right(formatTroops(r.men).c_str(), x + w, box.y + 6, 15, r.col);
        if (hov && clickReleasedHere()) {
            m_armyTypeFilter = m_armyTypeFilter == r.type ? -1 : r.type;
            Audio::get().playSfx("click_soft");
        }
        m_armyRowHits.push_back({box, r.type});
    }
    EndScissorMode();
}
