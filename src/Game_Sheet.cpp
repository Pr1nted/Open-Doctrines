// The in-game screens as full sheets (New Doctrine's "lists": "ledger").
//
// The old panels float their text over a dimmed map, each with its own title,
// tabs and close button. A sheet is solid: one header for every screen, and
// the sidebar left uncovered beside it, so another screen is one click away.
// Economy is the first; the others move here one at a time. A theme without
// ledger lists, or a window too small for a sheet, keeps the old panel.

#include "Game.h"
#include "Sheet.h"
#include "Access.h"
#include "Theme.h"   // force-included in the client, not the server
#include "GameInternals.h"
#include "Audio.h"
#include "Palette.h"
#include "i18n/Locale.h"

#include <algorithm>
#include <cmath>

using namespace odSheet;

bool Game::sheetsOn() const {
    return odTheme::g_chrome.on && odTheme::g_chrome.ledger && m_screenW >= 1000 && m_screenH >= 640;
}

// A click on the sidebar while a sheet is open: it is not covered, so it has
// to answer. The caller closes its own screen and lets the click through.
bool Game::sidebarClickedPastSheet() {
    if (!sheetsOn() || m_paused || !IsMouseButtonReleased(MOUSE_BUTTON_LEFT)) return false;
    const Vector2 m = getMouse();
    if (tutorialBlocksInput(m)) return false;
    for (int i = 0; i < kSidebarTabCount; ++i)
        if (CheckCollisionPointRec(m, sidebarTabRect(i))) return true;
    return false;
}

Game::GameSheet Game::drawGameSheet(const char* title, const std::vector<const char*>& tabs, int active) {
    GameSheet s;
    const Vector2 mouse = getMouse();
    const bool click = !m_paused && clickReleasedHere();
    const Color accent = hexToColor(m_config.accent());
    const float w = (float)sidebarLeftX() - 14.0f, h = (float)m_screenH;
    DrawRectangleRec({0, 0, w, h}, kGround);
    DrawRectangleRec({w, 0, 2, h}, kEdge);

    DrawText(T(title), 40, 26, 34, kInk);

    const Rectangle x{w - 40 - 40, 24, 40, 40};
    const bool xHov = CheckCollisionPointRec(mouse, x);
    DrawRectangleLinesEx(x, 2, xHov ? kInk : kEdge);
    const Color xc = xHov ? kInk : kDim;
    DrawLineEx({x.x + 13, x.y + 13}, {x.x + 27, x.y + 27}, 3, xc);
    DrawLineEx({x.x + 27, x.y + 13}, {x.x + 13, x.y + 27}, 3, xc);
    s.closed = xHov && click;

    // Whose books these are, what is in the treasury, and when.
    if (const Country* c = m_countries.getCountry(m_playerCountryId); c && m_playerCountryId != SPC_CID) {
        const float rx = x.x - 22;
        right(od::i18n::properName(c->name).c_str(), rx, 24, 20, kInk);
        const std::string date = shownMapDate();
        const std::string money = "$" + formatBalance(c->treasury);
        right(money.c_str(), rx, 48, 17, accent);
        right(date.c_str(), rx - MeasureText(money.c_str(), 17) - 18, 48, 17, kDim);
    }

    // The tabs, joined along one rule.
    const float ty = 88, th = 42;
    DrawRectangleRec({0, ty + th, w, 1}, kRule);
    int fs = 19;
    float total = 0;
    do {
        total = 0;
        for (const char* t : tabs) total += MeasureText(T(t), fs) + 44.0f;
    } while (total > w - 80 && --fs > 12);
    float tx = 40;
    for (int i = 0; i < (int)tabs.size(); ++i) {
        const float tw = MeasureText(T(tabs[i]), fs) + 44.0f;
        const Rectangle r{tx, ty, tw, th};
        const bool on = i == active, hov = CheckCollisionPointRec(mouse, r);
        if (on) DrawRectangleRec(r, accent);
        else if (hov) DrawRectangleRec(r, Color{30, 37, 47, 255});
        DrawRectangleLinesEx({r.x, r.y, r.width + 1, r.height + 1}, 1, on ? accent : kRule);
        DrawText(T(tabs[i]), (int)tx + 22, (int)(ty + (th - fs) / 2), fs, on ? inkOn(accent) : hov ? WHITE : kInk);
        if (hov && click && !on) { s.tab = i; Audio::get().playSfx("tab_switch"); }
        tx += tw;
    }
    s.content = {40, ty + th + 28, w - 80, h - (ty + th + 28) - 28};
    return s;
}

// The wheel over a list, its bounds, and the bar beside it.
void Game::sheetScroll(Rectangle list, float contentH, int& scroll, float step) {
    const float most = std::max(0.0f, contentH - list.height);
    if (!m_paused && most > 0 && CheckCollisionPointRec(getMouse(), list)) scroll -= (int)(odMouseWheel() * step);
    scroll = std::clamp(scroll, 0, (int)most);
    if (most <= 0) return;
    const float bh = std::max(30.0f, list.height * list.height / contentH);
    DrawRectangleRec({list.x + list.width - 6, list.y, 6, list.height}, kBand);
    DrawRectangleRec({list.x + list.width - 6, list.y + (list.height - bh) * scroll / most, 6, bh}, kEdge);
}

// A square button. `on` is the chosen one of a set; a disabled one never answers.
bool Game::sheetButton(Rectangle r, const char* label, bool enabled, bool on, int fs, const Rectangle* within) {
    const Color accent = hexToColor(m_config.accent());
    const bool hov = enabled && !m_paused && CheckCollisionPointRec(getMouse(), r) &&
                     (!within || CheckCollisionPointRec(getMouse(), *within));
    DrawRectangleRec(r, on ? accent : hov ? Color{40, 49, 62, 255} : enabled ? kBand : kGround);
    DrawRectangleLinesEx(r, 1, on || hov ? accent : enabled ? kEdge : kRule);
    const std::string t = odText::fitToWidth(label, (int)r.width - 12, fs, 10);
    DrawText(t.c_str(), (int)(r.x + (r.width - MeasureText(t.c_str(), fs)) / 2), (int)(r.y + (r.height - fs) / 2), fs,
             on ? inkOn(accent) : !enabled ? Color{92, 100, 114, 255} : hov ? WHITE : kInk);
    return hov && clickReleasedHere();
}

// ─── Economy ────────────────────────────────────────────────────────────────

void Game::closeEconomy() {
    m_inEconomy = false;
    m_activeSidebarTab = 0;
    m_economyTab = 0;
    m_economyShowWorst = false;
    m_economyScroll = m_economyExpScroll = m_economyGrossScroll = 0;
}

void Game::drawEconomySheet() {
    std::vector<const char*> tabs = {"Global Economy", "Local Economy", "Sector Taxes"};
    if (m_goodsEconomy) tabs.push_back("Goods");
    if (m_economyTab >= (int)tabs.size()) m_economyTab = 0;
    const GameSheet s = drawGameSheet("Economy", tabs, m_economyTab);
    if (s.closed) { Audio::get().playSfx("back"); closeEconomy(); return; }
    if (s.tab >= 0) { m_economyTab = s.tab; m_economyScroll = 0; return; }
    const Rectangle c = s.content;
    if (m_economyTab == 0) { drawEconomyRanking(c); return; }
    if (m_economyTab == 1) { drawEconomyBooks(c); return; }
    // These two are the old panel's own drawing, with the sheet's width to
    // spread over and, where there is the room, larger type.
    const int wide = std::min(1400, (int)c.width);
    const float was = odAccess::g_themeTextScale;
    if (wide >= 1250) odAccess::g_themeTextScale = was * 1.15f;
    if (m_economyTab == 2) drawEconomySectors((int)c.x + wide / 2, (int)c.y + 30, wide);
    else drawEconomyGoods((int)c.x + wide / 2, (int)c.y + 30, wide);
    odAccess::g_themeTextScale = was;
}

// Every country in one table, ordered by the column you click. It was three
// bar charts of ten and three lists of everyone, which made you find a country
// three times to compare its own three numbers.
void Game::drawEconomyRanking(Rectangle c) {
    struct Row { int cid; float v[3]; };
    std::vector<Row> rows;
    float most[3] = {1, 1, 1};
    for (auto& [cid, country] : m_countries.getAll()) {
        if (cid == UNC_CID || cid == BLC_CID || cid == SPC_CID) continue;
        const CountryIncomeSnapshot cs = computeCountryIncome(cid);
        Row r{cid, {cs.total, cs.expenses, cs.net}};
        for (int k = 0; k < 3; ++k) most[k] = std::max(most[k], std::fabs(r.v[k]));
        rows.push_back(r);
    }
    const int key = std::clamp(m_economySort, 0, 2);
    std::sort(rows.begin(), rows.end(), [&](const Row& a, const Row& b) {
        if (a.v[key] != b.v[key]) return m_economyShowWorst ? a.v[key] < b.v[key] : a.v[key] > b.v[key];
        return a.cid < b.cid;
    });

    const Color accent = hexToColor(m_config.accent());
    const Color bad = odPalette::of(odPalette::Role::Bad);
    const Vector2 mouse = getMouse();
    const bool click = !m_paused && clickReleasedHere();
    const float colW = std::floor(c.width * 0.19f), gap = 26;
    const float colX0 = c.x + c.width - 3 * colW - 14;
    const char* heads[3] = {T("Gross Income"), T("Expenses"), T("Net Income")};
    const float headH = 38;
    DrawText(T("Country"), (int)c.x + 60, (int)c.y + 10, 17, kDim);
    for (int k = 0; k < 3; ++k) {
        const Rectangle hr{colX0 + k * colW, c.y, colW, headH};
        const bool on = k == key, hov = CheckCollisionPointRec(mouse, hr);
        const float rx = hr.x + hr.width;
        right(heads[k], rx - (on ? 18 : 0), c.y + 10, 17, on ? accent : hov ? WHITE : kDim);
        if (on) {   // which way it is ordered
            const float ax = rx - 6, ay = c.y + 19;
            if (m_economyShowWorst) DrawTriangle({ax, ay - 5}, {ax - 6, ay + 4}, {ax + 6, ay + 4}, accent);
            else DrawTriangle({ax - 6, ay - 4}, {ax, ay + 5}, {ax + 6, ay - 4}, accent);
        }
        if (hov && click) {
            if (on) m_economyShowWorst = !m_economyShowWorst;
            else { m_economySort = k; m_economyShowWorst = false; }
            m_economyScroll = 0;
            Audio::get().playSfx("click_light");
        }
    }
    DrawRectangleRec({c.x, c.y + headH, c.width, 2}, kEdge);

    const float rowH = 38;
    Rectangle list{c.x, c.y + headH + 2, c.width, c.height - headH - 2};
    int mine = -1;
    for (int i = 0; i < (int)rows.size(); ++i) if (rows[i].cid == m_playerCountryId) mine = i;

    auto drawRow = [&](int i, float y, bool pinned) {
        const Row& r = rows[i];
        const bool me = r.cid == m_playerCountryId;
        const Rectangle box{c.x, y, c.width - 14, rowH};
        if (me || pinned) DrawRectangleRec(box, kBand);
        DrawRectangleRec({c.x, y + rowH - 1, c.width - 14, 1}, kRule);
        const int ty = (int)y + 10;
        right(TextFormat("%d", i + 1), c.x + 44, ty, 17, me ? accent : kDim);
        if (auto f = m_countryFlags.find(r.cid); f != m_countryFlags.end() && f->second.id)
            DrawTexturePro(f->second, {0, 0, (float)f->second.width, (float)f->second.height},
                           {c.x + 60, y + 9, 40, 20}, {0, 0}, 0, WHITE);
        if (const Country* country = m_countries.getCountry(r.cid)) {
            int fs = 18;
            const std::string n = odText::fitToWidth(od::i18n::properName(country->name), (int)(colX0 - c.x - 116), fs, 13);
            DrawText(n.c_str(), (int)c.x + 114, ty, fs, me ? accent : kInk);
        }
        for (int k = 0; k < 3; ++k) {
            const float v = std::fabs(r.v[k]) < 0.05f ? 0.0f : r.v[k];
            const float rx = colX0 + (k + 1) * colW;
            right(TextFormat("%.1f", v), rx, ty, 18, v < 0 ? bad : k == key ? (me ? accent : WHITE) : kDim);
            // How it stands against the largest: on the ordered column only.
            if (k == key) {
                const float bw = (colW - gap) * 0.55f, len = bw * std::fabs(v) / most[k];
                const float bx = colX0 + k * colW + gap;
                const Country* country = m_countries.getCountry(r.cid);
                DrawRectangleRec({bx, y + 14, std::max(v != 0 ? 1.0f : 0.0f, len), 10},
                                 v < 0 ? bad : country ? country->color : kDim);
            }
        }
    };

    const float contentH = rows.size() * rowH;
    // Your own row stays in sight, at whichever end it has scrolled past.
    const float maxScroll = std::max(0.0f, contentH - list.height);
    if (CheckCollisionPointRec(mouse, list) && !m_paused) m_economyScroll -= (int)(odMouseWheel() * rowH * 2);
    m_economyScroll = std::clamp(m_economyScroll, 0, (int)maxScroll);
    BeginScissorMode((int)list.x, (int)list.y, (int)list.width, (int)list.height);
    for (int i = std::max(0, (int)(m_economyScroll / rowH)); i < (int)rows.size(); ++i) {
        const float y = list.y + i * rowH - m_economyScroll;
        if (y > list.y + list.height) break;
        drawRow(i, y, false);
    }
    if (mine >= 0) {
        const float y = list.y + mine * rowH - m_economyScroll;
        if (y + rowH > list.y + list.height) {
            drawRow(mine, list.y + list.height - rowH, true);
            DrawRectangleRec({c.x, list.y + list.height - rowH, c.width - 14, 2}, accent);
        } else if (y < list.y) {
            drawRow(mine, list.y, true);
            DrawRectangleRec({c.x, list.y + rowH - 2, c.width - 14, 2}, accent);
        }
    }
    EndScissorMode();
    if (maxScroll > 0) {
        const float bh = std::max(30.0f, list.height * list.height / contentH);
        DrawRectangleRec({c.x + c.width - 6, list.y, 6, list.height}, kBand);
        DrawRectangleRec({c.x + c.width - 6, list.y + (list.height - bh) * m_economyScroll / maxScroll, 6, bh}, kEdge);
    }
}

// Your own books, as an account: what came in on the left page, what went out
// on the right, each line ruled off with its share of the page, and the two
// totals level with each other over the net.
void Game::drawEconomyBooks(Rectangle c) {
    const int cid = m_playerCountryId;
    if (cid <= 0 || cid == SPC_CID || !m_countries.getCountry(cid)) {
        DrawText(T("Select a country to view local economy"), (int)c.x, (int)c.y + 20, 20, kDim);
        return;
    }
    const CountryIncomeSnapshot cs = computeCountryIncome(cid);
    struct Line { std::string name; float v; Color col; };
    std::vector<Line> in, out;
    in.push_back({T("Industry Income (base)"), cs.gross, SKYBLUE});
    in.push_back({T("Resource Bonus"), cs.resource, odPalette::of(odPalette::Role::Good)});
    in.push_back({T("Population Bonus"), cs.pop, ORANGE});
    if (const float p = getTotalEffect("passiveIncome", cid); std::fabs(p) >= 0.05f)
        in.push_back({T("Passive Income"), p, Color{180, 150, 220, 255}});
    if (cs.specTax > 0.05f) in.push_back({T("Sector Taxes"), cs.specTax, Color{230, 200, 90, 255}});

    if (cs.industryLevels > 0)
        out.push_back({TextFormat(T("Industry Upkeep (%.0f%% of %d lvl)"),
                                  cs.gross > 0 ? cs.industryUpkeep / cs.gross * 100.0f : 0.0f, cs.industryLevels),
                       cs.industryUpkeep, Color{245, 170, 100, 255}});
    const float upk = getTotalEffect("maintenanceCostPct", cid);
    out.push_back({std::fabs(upk) >= 0.5f ? std::string(TextFormat(T("Army Cost (%+.0f%% upkeep)"), -upk))
                                          : std::string(T("Army Cost")), cs.armyExpenses, Color{220, 90, 90, 255}});
    auto cost = [&](const char* name, float v, Color col) { if (v > 0) out.push_back({T(name), v, col}); };
    cost("Navy Cost", cs.navyExpenses, Color{150, 90, 200, 255});
    cost("Air Force Cost", cs.airExpenses, Color{130, 190, 250, 255});
    cost("Doctrine Costs", cs.policyCosts, Color{90, 130, 220, 255});
    cost("Minority Programmes", cs.minorityCosts, Color{240, 160, 130, 255});
    cost("Research Allocation", cs.researchCost, Color{90, 200, 120, 255});
    cost("Pacification Budget", cs.pacificationCost, Color{150, 150, 240, 255});
    cost("Monuments", cs.monumentUpkeep, Color{200, 170, 100, 255});
    cost("Sector Subsidies", cs.specSubsidy, Color{150, 200, 120, 255});

    const float gutter = 64, pageW = (c.width - gutter) / 2;
    const int most = (int)std::max(in.size(), out.size());
    // The graphs get what the pages leave, and the pages tighten to leave it.
    const float rowH = std::clamp((c.height - 40 - 52 - 84 - 150) / (float)most, 26.0f, 42.0f);
    const float totalY = c.y + 40 + most * rowH + 4;
    auto page = [&](float x, const char* head, const std::vector<Line>& lines, float total, const char* totalName) {
        DrawText(T(head), (int)x, (int)c.y, 22, kInk);
        DrawRectangleRec({x, c.y + 34, pageW, 2}, kEdge);
        float y = c.y + 40;
        const int fs = rowH < 32 ? 16 : 18;
        for (const Line& l : lines) {
            int nf = fs;
            const std::string n = odText::fitToWidth(l.name, (int)(pageW - 190), nf, 12);
            const float ty = y + (rowH - fs) / 2 - 1;
            DrawText(n.c_str(), (int)x, (int)ty, nf, kInk);
            right(TextFormat("%.1f", l.v), x + pageW, ty, fs, WHITE);
            const float share = total > 0 ? std::clamp(l.v / total, 0.0f, 1.0f) : 0.0f;
            right(TextFormat("%.0f%%", share * 100.0f), x + pageW - 104, ty, 15, kDim);
            DrawRectangleRec({x, y + rowH - 2, pageW, 1}, kRule);
            if (share > 0) DrawRectangleRec({x, y + rowH - 4, std::max(2.0f, pageW * share), 4}, l.col);
            y += rowH;
        }
        DrawRectangleRec({x, totalY, pageW, 2}, kEdge);
        DrawText(T(totalName), (int)x, (int)totalY + 14, 20, kInk);
        right(TextFormat("%.1f", total), x + pageW, totalY + 12, 24, WHITE);
    };
    page(c.x, "Income", in, cs.total, "Gross Income");
    page(c.x + pageW + gutter, "Expenses", out, cs.expenses, "Expenses");
    DrawRectangleRec({c.x + pageW + gutter / 2, c.y, 1, totalY + 42 - c.y}, kRule);

    const float net = std::fabs(cs.net) < 0.05f ? 0.0f : cs.net;
    const Color netC = net >= 0 ? hexToColor(m_config.accent()) : odPalette::of(odPalette::Role::Bad);
    const Rectangle band{c.x, totalY + 56, c.width, 60};
    DrawRectangleRec(band, kBand);
    DrawRectangleRec({band.x, band.y, band.width, 2}, netC);
    DrawText(T("Net Income"), (int)band.x + 20, (int)band.y + 20, 22, kInk);
    right(TextFormat("%+.1f", net), band.x + band.width - 20, band.y + 14, 34, netC);

    // ── Over time ──
    float gy = band.y + band.height + 28;
    const float room = c.y + c.height - gy;
    auto hist = m_incomeHistory.find(cid);
    if (hist == m_incomeHistory.end() || hist->second.size() < 2) {
        DrawText(T("(No historical data yet — play more turns)"), (int)c.x, (int)gy, 16, kDim);
        return;
    }
    if (room < 90) return;
    std::vector<float> inc, exp, nets, val, head;
    for (const auto& h : hist->second) {
        inc.push_back(h.total); exp.push_back(h.expenses); nets.push_back(h.net);
        val.push_back(h.nationalValue);
        head.push_back(h.population > 0 ? h.nationalValue / ((float)h.population / 1e6f) : 0.0f);
    }
    using Series = std::vector<std::pair<const std::vector<float>*, Color>>;
    const float gw = (c.width - 2 * 40) / 3, gh = std::min(room - 30, 220.0f);
    auto plot = [&](int col, const char* title, const std::string& now, Color nowC, const Series& series) {
        const float x = c.x + col * (gw + 40), y = gy + 30;
        DrawText(T(title), (int)x, (int)gy, 17, kInk);
        if (!now.empty()) right(now.c_str(), x + gw, gy, 17, nowC);
        float lo = 0, hi = 0;
        for (const auto& [v, cc] : series) for (float f : *v) { lo = std::min(lo, f); hi = std::max(hi, f); }
        if (hi <= lo) hi = lo + 1;
        hi += (hi - lo) * 0.06f;
        auto Y = [&](float f) { return y + gh - (f - lo) / (hi - lo) * gh; };
        DrawRectangleRec({x, Y(0), gw, 1}, kEdge);
        for (const auto& [v, cc] : series)
            for (size_t i = 1; i < v->size(); ++i)
                DrawLineEx({x + gw * (i - 1) / (v->size() - 1), Y((*v)[i - 1])},
                           {x + gw * i / (v->size() - 1), Y((*v)[i])}, 2.5f, cc);
    };
    const Color cIn = SKYBLUE, cOut{220, 90, 90, 255}, cNet = odPalette::of(odPalette::Role::Good);
    plot(0, "Income vs Expenses", "", kInk, {{&inc, cIn}, {&exp, cOut}, {&nets, cNet}});
    float lx = c.x + gw;
    for (const auto& [name, cc] : {std::pair<const char*, Color>{"net", cNet}, {"expenses", cOut}, {"income", cIn}}) {
        right(T(name), lx, gy + 2, 14, cc);
        lx -= MeasureText(T(name), 14) + 12;
    }
    const Color cVal = hexToColor(m_config.accent()), cHead{200, 180, 120, 255};
    plot(1, "National Value", "$" + formatBalance(val.back()), cVal, {{&val, cVal}});
    plot(2, "Value per 1M people", "$" + formatBalance(head.back()), cHead, {{&head, cHead}});
}
