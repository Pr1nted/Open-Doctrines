// A country's profile as a sheet: who it is and how it has done, how it is
// divided, what it publishes, and in a fog world what our agents can learn.
// The old page is drawCountryProfile (Game_Policies.cpp).

#include "Game.h"
#include "Sheet.h"
#include "Theme.h"   // force-included in the client, not the server
#include "GameInternals.h"
#include "Access.h"
#include "Audio.h"
#include "Palette.h"
#include "i18n/Locale.h"
#include "renderer/FlagRenderer.h"

#include <algorithm>
#include <cmath>

using namespace odSheet;

void Game::closeCountryProfile() {
    m_inCountryProfile = false;
    m_profileScroll = 0;
    releaseProfileFlags();               // the textures go with the screen
    if (m_renderer) m_renderer->setPaused(false);
}

void Game::drawProfileSheet() {
    const Country* c = m_countries.getCountry(m_profileCountryId);
    if (!c) { closeCountryProfile(); return; }
    std::vector<const char*> tabs = {T("Overview"), T("Districts"), T("Published figures")};
    if (m_fogOfWar && fogCountry(m_playerCountryId)) tabs.push_back(T("Intelligence"));
    if (m_profileTab >= (int)tabs.size()) m_profileTab = 0;
    const std::string name = od::i18n::properName(c->name);
    const GameSheet s = drawGameSheet(name.c_str(), tabs, m_profileTab);
    if (s.closed) { Audio::get().playSfx("panel_close", 0.45f); closeCountryProfile(); return; }
    if (s.tab >= 0) { m_profileTab = s.tab; for (int& k : m_sheetScroll) k = 0; return; }
    if (m_profileTab == 0) drawProfileOverview(s.content);
    else if (m_profileTab == 1) drawProfileDistricts({0, s.content.y - 27, s.content.x * 2 + s.content.width, m_screenH - s.content.y + 27});
    else if (m_profileTab == 2) drawProfilePublished(s.content);
    else {
        const float was = odAccess::g_themeTextScale;
        odAccess::g_themeTextScale = was * 1.2f;
        drawSpySection(m_profileCountryId, (int)s.content.x, (int)s.content.y, (int)std::min(900.0f, s.content.width));
        odAccess::g_themeTextScale = was;
    }
}

void Game::drawProfileOverview(Rectangle c) {
    const int cid = m_profileCountryId, me = m_playerCountryId;
    const Country* country = m_countries.getCountry(cid);
    const Color accent = hexToColor(m_config.accent()), bad = odPalette::of(odPalette::Role::Bad), good = odPalette::of(odPalette::Role::Good);
    const bool blind = !fogKnowsCountry(cid);
    const bool popKnown = !blind || discloses(cid, DISCLOSE_POPULATION), incKnown = !blind || discloses(cid, DISCLOSE_INCOME);
    const float gutter = 64, lw = std::floor(c.width * 0.34f), rx = c.x + lw + gutter, rw = c.width - lw - gutter;
    DrawRectangleRec({rx - gutter / 2, c.y, 1, c.height}, kRule);

    // ── Who they are ──
    const float fh = std::min(120.0f, c.height * 0.2f), fw = fh * 2;
    if (auto f = m_countryFlags.find(cid); f != m_countryFlags.end() && f->second.id)
        DrawTexturePro(f->second, {0, 0, (float)f->second.width, (float)f->second.height}, {c.x, c.y, fw, fh}, {0, 0}, 0, WHITE);
    const float ax = c.x + fw + 20, aw = lw - fw - 20;
    float ay = c.y + 2;
    if (aw > 90) {
        ay += odText::drawWrapped(countryAgeText(cid).c_str(), (int)ax, (int)ay, (int)aw, 15, kDim) + 8;
        if (cid != me && me > 0 && me != SPC_CID) {
            const Country* us = m_countries.getCountry(me);
            const CountryRelation* r = nullptr;
            if (us) if (auto a = m_relations.find(us->isoA3); a != m_relations.end())
                if (auto b = a->second.find(country->isoA3); b != a->second.end()) r = &b->second;
            const char* say = !r ? nullptr : r->war ? T("At war") : r->alliance ? T("Alliance") : r->guarantee ? T("Guarantee") : r->nonAggression ? T("Non-aggr") : nullptr;
            if (say) fitted(say, ax, ay, aw, 17, r->war ? bad : good, 11);
        }
    }
    float y = c.y + fh + 18;
    const bool write = cid != me && mailAvailable() && mail::mayWrite(mailRules(), mailIsBot(cid), mailLockOf(cid)) == mail::Refusal::None;
    const float floorY = c.y + c.height - (write ? 60 : 0);
    DrawRectangleRec({c.x, y, lw, 1}, kEdge);
    auto row = [&](const char* n, const std::string& v, Color col = kInk) { if (y + 36 <= floorY) y = sheetFact(n, v, c.x, y, lw, col); };
    const std::string unknown = T("unknown");
    const auto hist = m_incomeHistory.find(cid);
    const CountryIncomeSnapshot* last = hist != m_incomeHistory.end() && !hist->second.empty() ? &hist->second.back() : nullptr;
    if (!blind) row(T("Provinces"), TextFormat("%d", (int)provincesOf(cid).size()));
    row(T("Population"), popKnown && last ? formatPop(last->population) : unknown, popKnown && last ? kInk : kDim);
    row(T("Gross Income"), incKnown && last ? std::string(TextFormat("%.1f", last->total)) : unknown, incKnown && last ? kInk : kDim);
    const bool armyKnown = !blind || discloses(cid, DISCLOSE_ARMY);
    row(T("Men under arms"), armyKnown ? formatTroops(countryTroops(cid)) : unknown, armyKnown ? kInk : kDim);
    const float size = std::min({floorY - y - 20, lw * 0.6f, 230.0f});
    if (size >= 110) {
        drawSheetCompass({c.x, y + 16, size, size}, nullptr, cid);
        const float kx = c.x + size + 20, ky = y + 16 + size - 42;
        DrawCircleV({kx + 7, ky + 8}, 6, accent);
        fitted(T("Government"), kx + 22, ky, lw - size - 42, 15, kDim);
        DrawRectangleRec({kx + 1, ky + 31, 13, 3}, WHITE);
        DrawRectangleRec({kx + 6, ky + 26, 3, 13}, WHITE);
        fitted(T("Population"), kx + 22, ky + 24, lw - size - 42, 15, kDim);
    }
    if (write && sheetButton({c.x, c.y + c.height - 46, lw, 46}, T("Write to them"), true, true, 19)) {
        closeCountryProfile();
        openMail();
        m_mailThread = cid;              // straight into the correspondence with them
        m_mailPicking = false;
        m_mailComposeFocus = true;
        return;
    }

    // ── How they have done ──
    std::vector<float> pop, in, out;
    if (hist != m_incomeHistory.end())
        for (const auto& h : hist->second) { pop.push_back((float)h.population); in.push_back(h.total); out.push_back(h.expenses); }
    const bool flags = !country->flagHistory.empty();
    const float gh = (c.height - (flags ? 116 : 0) - 34) / 2;
    auto graph = [&](float gy, const char* title, bool known, const std::vector<std::string>& now, const std::vector<std::pair<const std::vector<float>*, Color>>& series) {
        const Rectangle r{rx, gy + 30, rw, gh - 30};
        fitted(title, rx, gy, rw * 0.5f, 18, WHITE, 11);
        if (!known || series[0].first->size() < 2) {
            DrawRectangleRec({rx, gy + 26, rw, 1}, kRule);
            fitted(known ? T("(not enough turns yet)") : T("Unknown -- no intelligence"), rx, gy + 38, rw, 16, kDim);
            return;
        }
        float nx = rx + rw;              // each figure in the colour of its line
        for (size_t i = std::min(now.size(), series.size()); i-- > 0; nx -= MeasureText(now[i].c_str(), 18) + 18) right(now[i].c_str(), nx, gy, 18, series[i].second);
        sheetPlot(r, series, series.size() > 1);
    };
    graph(c.y, T("Population"), popKnown, {last ? formatPop(last->population) : ""}, {{&pop, accent}});
    const float g2 = c.y + gh + 34;
    const Color cIn = SKYBLUE, cOut{220, 90, 90, 255};
    graph(g2, T("Income vs Expenses"), incKnown, {last ? std::string(TextFormat("%.1f", last->total)) : "", last ? std::string(TextFormat("%.1f", last->expenses)) : ""}, {{&in, cIn}, {&out, cOut}});
    if (!flags) return;

    // ── What they have flown ── drawn once, when the profile opens on them.
    if (m_profileFlagCid != cid) {
        releaseProfileFlags();
        m_profileFlagCid = cid;
        for (const auto& era : country->flagHistory)
            m_profileFlagTex.push_back(FlagRenderer::render(showsActualFlags() ? era.flag : era.censored, 128, 64, m_dataDir, &m_odmJsonData));
    }
    const float ty = c.y + c.height - 88;
    DrawText(T("Flags"), (int)rx, (int)ty - 4, 15, kDim);
    float fx = rx;
    for (size_t i = 0; i < country->flagHistory.size() && i < m_profileFlagTex.size() && fx + 96 <= rx + rw; ++i, fx += 112) {
        const Texture2D& t = m_profileFlagTex[i];
        if (t.id) DrawTexturePro(t, {0, 0, (float)t.width, (float)t.height}, {fx, ty + 18, 96, 48}, {0, 0}, 0, WHITE);
        DrawText(TextFormat(T("turn %d"), country->flagHistory[i].turn), (int)fx, (int)ty + 72, 13, kDim);
    }
}

void Game::drawProfileDistricts(Rectangle area) {
    const int cid = m_profileCountryId;
    if (!fogKnowsCountry(cid)) {         // it is drawn on land we cannot see
        odText::drawWrapped(T("Out of sight -- no intelligence on how it is divided."), 40, (int)area.y + 30, (int)area.width - 80, 18, kDim);
        return;
    }
    ensureDefaultDistrict(cid);
    const auto& ds = m_districts[cid];
    if (ds.empty()) return;
    const float rail = std::clamp(std::floor(area.width * 0.3f), 320.0f, 460.0f);
    const Rectangle map{0, area.y, area.width - rail, area.height - 38};
    rebuildDistrictOverlay(cid, m_provinces.getWidth(), m_provinces.getHeight());
    const SheetMapHit hit = sheetMapInput(map, m_profileMap, cid, provincesOf(cid), 0.85f, true);
    sheetMapDraw(map, m_profileMap, 0.5f);
    std::string tell = T("Drag to pan | Scroll to zoom");
    const bool on = hit.under && hit.under->countryId == cid;
    if (on) {
        const int at = districtIndexOf(cid, hit.under->id);
        tell = hit.under->name.empty() ? std::string(TextFormat(T("province %d"), hit.under->id)) : od::i18n::properName(hit.under->name);
        if (at >= 0) tell += "  -  " + districtDisplayName(ds[(size_t)at]);
    }
    DrawRectangleRec({0, map.y + map.height, map.width, 1}, kRule);
    fitted(tell, 40, map.y + map.height + 10, map.width - 60, 16, on ? kInk : kDim, 10);

    // ── Each one, its share of the budget, and its laws if they are public ──
    const Color railC{16, 20, 27, 255};
    const float x = map.width + 24, w = rail - 48;
    DrawRectangleRec({map.width, area.y, rail, area.height}, railC);
    DrawRectangleRec({map.width, area.y, 1, area.height}, kEdge);
    const bool laws = cid == m_playerCountryId || discloses(cid, DISCLOSE_DISTRICT_LAWS);
    fitted(TextFormat(T("Districts (%d)"), (int)ds.size()), x, area.y + 22, w, 22, WHITE, 13);
    float y = area.y + 58;
    if (!laws) y += odText::drawWrapped(T("This country does not publish how its districts are governed."), (int)x, (int)y, (int)w, 14, kDim) + 10;
    DrawRectangleRec({map.width + 1, y, rail - 1, 1}, kEdge);
    const Rectangle list{map.width + 1, y + 1, rail - 1, area.y + area.height - y - 1};
    int total = 0;
    float all = 0;
    auto tall = [&](const District& d) { return 72.0f + (laws ? std::max<size_t>(1, d.policies.size()) * 20.0f : 0); };
    for (const District& d : ds) { total += std::max(0, d.sharePct); all += tall(d); }
    sheetScroll(list, all, m_sheetScroll[0]);
    BeginScissorMode((int)list.x, (int)list.y, (int)list.width, (int)list.height);
    y = list.y - m_sheetScroll[0];
    for (const District& d : ds) {
        const float h = tall(d), share = total > 0 ? (float)std::max(0, d.sharePct) / total : 0;
        if (y + h >= list.y && y <= list.y + list.height) {
            const Color col{d.r, d.g, d.b, 255};
            DrawRectangleRec({x, y + 15, 16, 16}, col);
            right(TextFormat("%.0f%%", share * 100), x + w - 10, y + 14, 17, kInk);
            fitted(districtDisplayName(d), x + 28, y + 13, w - 96, 18, WHITE, 11);
            DrawRectangleRec({x, y + 40, w - 10, 6}, kTrack);
            DrawRectangleRec({x, y + 40, (w - 10) * share, 6}, col);
            fitted(TextFormat(T("%d province(s)"), (int)d.provinces.size()), x, y + 51, w, 14, kDim);
            float ly = y + 70;
            if (laws && d.policies.empty()) fitted(T("no regional law"), x + 16, ly, w - 26, 14, kDim);
            if (laws) for (const std::string& id : d.policies) {
                const DistrictLaw* l = districtLawById(id);
                fitted(l ? T(l->name) : id.c_str(), x + 16, ly, w - 26, 15, kInk);
                ly += 20;
            }
            DrawRectangleRec({x, y + h - 1, w, 1}, kRule);
        }
        y += h;
    }
    EndScissorMode();
}

void Game::drawProfilePublished(Rectangle c) {
    const int cid = m_profileCountryId;
    const bool mine = cid == m_playerCountryId;
    const Color accent = hexToColor(m_config.accent()), good = odPalette::of(odPalette::Role::Good);
    const Vector2 mouse = getMouse();
    const bool click = !m_paused && clickReleasedHere();
    const float gutter = 64, lw = std::floor(c.width * 0.52f), rx = c.x + lw + gutter, rw = c.width - lw - gutter;
    DrawRectangleRec({rx - gutter / 2, c.y, 1, c.height}, kRule);

    // ── What anybody may read ── ours to choose; theirs to see or not.
    float y = c.y;
    y += odText::drawWrapped(mine ? T("What you publish, anyone can read -- and good figures draw people to you.")
                                  : T("What this country lets anyone read."), (int)c.x, (int)y, (int)lw, 16, kDim) + 14;
    DrawRectangleRec({c.x, y, lw, 2}, kEdge);
    y += 2;
    for (const DisclosureRow& r : disclosureRows()) {
        const bool on = discloses(cid, r.bit);
        const Rectangle box{c.x, y, lw, 46};
        const bool hov = mine && !m_paused && CheckCollisionPointRec(mouse, box);
        if (hov) DrawRectangleRec(box, kBand);
        if (mine) {
            DrawRectangleLinesEx({c.x + 8, y + 14, 18, 18}, 1, on || hov ? accent : kEdge);
            if (on) DrawRectangleRec({c.x + 12, y + 18, 10, 10}, accent);
        }
        const float in = mine ? 40 : 0;
        const std::string v = on ? disclosureValue(cid, r.bit) : std::string(mine ? T("not published") : T("kept private"));
        int vf = 16;
        const std::string vt = odText::fitToWidth(v, (int)(lw * 0.45f), vf, 10);
        right(vt.c_str(), c.x + lw - 8, y + 15, vf, on ? WHITE : kDim);
        fitted(T(r.label), c.x + in, y + 14, lw - in - 24 - MeasureText(vt.c_str(), vf), 17, on ? kInk : kDim, 10);
        DrawRectangleRec({c.x, y + 45, lw, 1}, kRule);
        if (hov && click) { m_countryDisclosure[cid] ^= r.bit; Audio::get().playSfx("click_soft"); }
        y += 46;
    }
    if (mine) {
        const float appeal = disclosureAppeal(cid);
        fitted(TextFormat(T("Migrants drawn by what you publish: +%.0f%%"), appeal * 100), c.x, y + 18, lw, 17, appeal > 0 ? good : kDim, 11);
    }

    // ── And what the two long answers say ──
    y = c.y;
    auto head = [&](const char* n, const std::string& v) {
        right(v.c_str(), rx + rw, y + 2, 17, kInk);
        fitted(n, rx, y, rw - MeasureText(v.c_str(), 17) - 12, 20, WHITE, 12);
        DrawRectangleRec({rx, y + 30, rw, 2}, kEdge);
        y += 32;
    };
    const auto hist = m_incomeHistory.find(cid);
    if (discloses(cid, DISCLOSE_EXPENSES) && hist != m_incomeHistory.end() && !hist->second.empty() && hist->second.back().expenses > 0) {
        const CountryIncomeSnapshot& n = hist->second.back();
        head(T("Where the money goes"), TextFormat("%.1f", n.expenses));
        for (const ExpenseSlice& e : expenseSlices(n)) {
            if (e.value <= 0 || y + 34 > c.y + c.height) continue;
            const float share = std::clamp(e.value / n.expenses, 0.0f, 1.0f);
            right(TextFormat("%.0f%%", share * 100), rx + rw, y + 7, 16, kInk);
            fitted(e.label, rx, y + 7, rw - 60, 16, kInk, 10);
            DrawRectangleRec({rx, y + 32, rw, 1}, kRule);
            DrawRectangleRec({rx, y + 29, std::max(2.0f, rw * share), 4}, e.col);
            y += 34;
        }
        y += 22;
    }
    if (discloses(cid, DISCLOSE_DOCTRINES) && y + 60 < c.y + c.height) {
        std::vector<std::string> names = doctrinesInForce(cid);
        head(T("Doctrines in force"), TextFormat("%d", (int)names.size()));
        const Rectangle list{rx, y, rw, c.y + c.height - y};
        sheetScroll(list, names.size() * 30.0f, m_sheetScroll[1]);
        BeginScissorMode((int)list.x, (int)list.y, (int)list.width, (int)list.height);
        for (size_t i = 0; i < names.size(); ++i) {
            const float ny = y + i * 30.0f - m_sheetScroll[1];
            fitted(names[i], rx, ny + 6, rw - 16, 16, kInk, 10);
            DrawRectangleRec({rx, ny + 29, rw - 12, 1}, kRule);
        }
        EndScissorMode();
    }
    if (y == c.y) odText::drawWrapped(mine ? T("Publish your spending or your doctrines to see here what others will.") : T("They publish neither their spending nor their doctrines."),
                                      (int)rx, (int)y, (int)rw, 16, kDim);
}
