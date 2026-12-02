// Politics as a sheet: the doctrines as one list beside the one you are
// reading, the country's analysis, its peoples, and its districts. The old
// panels are in Game_Policies.cpp, which keeps the rules.

#include "Game.h"
#include "Sheet.h"
#include "Theme.h"   // force-included in the client, not the server
#include "GameInternals.h"
#include "Audio.h"
#include "Nationalisation.h"
#include "Palette.h"
#include "i18n/Locale.h"

#include <algorithm>
#include <cmath>
#include <map>

using namespace odSheet;

namespace {
const Color kTrack{34, 41, 52, 255}, kWarn{226, 176, 92, 255}, kFaint{130, 140, 156, 255};
const char* kFolders[] = {"Left", "Right", "Authoritarian", "Libertarian", "Military", "Miscellaneous"};

std::string folderOf(const Policy& p) { return p.folder.empty() ? "Miscellaneous" : p.folder; }
Color alignColor(float a) {
    return odPalette::of(a < 30 ? odPalette::Role::Bad : a < 60 ? odPalette::Role::Warning : odPalette::Role::Good);
}
void fitted(const std::string& s, float x, float y, float w, int fs, Color c, int least = 11) {
    const std::string t = odText::fitToWidth(s, (int)w, fs, least);
    DrawText(t.c_str(), (int)x, (int)y, fs, c);
}
void head(const char* s, float x, float y, float w) {
    fitted(s, x, y, w, 22, WHITE, 13);
    DrawRectangleRec({x, y + 34, w, 2}, kEdge);
}
}  // namespace

void Game::closePolitics() {
    m_inPolitics = false;
    m_activeSidebarTab = 0;
    m_policyTab = 0;
    m_policyScroll = 0;
    m_selectedPolicyIdx = -1;
    m_policySearchFocus = false;
    m_draggingPacification = false;
    m_districtShareDrag = -1;
    m_districtPainting = m_districtMapDragging = false;
}

void Game::drawPoliticsSheet() {
    const GameSheet s = drawGameSheet("Politics", {"Available", "Implementing", "Active", "Analysis", "Ethnic", "Districts"}, m_policyTab);
    if (s.closed) { Audio::get().playSfx("back"); closePolitics(); return; }
    if (s.tab >= 0) {
        m_policyTab = s.tab;
        m_policyScroll = 0;
        m_selectedPolicyIdx = -1;
        m_policySearchFocus = false;
        for (int& k : m_sheetScroll) k = 0;
        return;
    }
    if (!m_countries.getCountry(m_playerCountryId)) return;
    if (m_policyTab == 3) drawAnalysisSheet(s.content);
    else if (m_policyTab == 4) drawPeoplesSheet(s.content);
    else if (m_policyTab == 5) {
        const float w = s.content.x * 2 + s.content.width, top = s.content.y - 27;
        drawDistrictsSheet({0, top, w, m_screenH - top});
    } else drawDoctrinesSheet(s.content);
}

// The compass, larger and plainer than the old one. With a doctrine it also
// shows where that doctrine can be enacted from, and where it would take you.
void Game::drawSheetCompass(Rectangle r, const Policy* p) {
    const Color accent = hexToColor(m_config.accent());
    const float cx = r.x + r.width / 2, cy = r.y + r.height / 2, k = (r.width / 2 - 6) / 100.0f;
    auto at = [&](float e, float s) {
        return Vector2{cx + std::clamp(e, -100.0f, 100.0f) * k, cy + std::clamp(s, -100.0f, 100.0f) * k};
    };
    DrawRectangleRec(r, kBand);
    if (p && (p->minEcon > -100 || p->maxEcon < 100 || p->minSoc > -100 || p->maxSoc < 100)) {
        const Vector2 a = at(p->minEcon, p->minSoc), b = at(p->maxEcon, p->maxSoc);
        DrawRectangleRec({a.x, a.y, b.x - a.x, b.y - a.y}, mix(kBand, accent, 0.22f));
    }
    DrawRectangleRec({r.x, cy, r.width, 1}, kEdge);
    DrawRectangleRec({cx, r.y, 1, r.height}, kEdge);
    DrawRectangleLinesEx(r, 1, kEdge);
    DrawText(T("LEFT"), (int)r.x + 6, (int)cy - 16, 12, kDim);
    right(T("RIGHT"), r.x + r.width - 6, cy - 16, 12, kDim);
    DrawText(T("AUTH"), (int)cx + 6, (int)r.y + 5, 12, kDim);
    DrawText(T("LIB"), (int)cx + 6, (int)(r.y + r.height) - 18, 12, kDim);
    // Where the people are.
    float e = 0, s = 0;
    int n = 0;
    for (const auto& [pid, pr] : m_provinces.getAllProvinces()) {
        if (pr.countryId != m_playerCountryId) continue;
        if (auto f = m_provinceCompass.find(pid); f != m_provinceCompass.end()) { e += f->second.x; s += f->second.y; ++n; }
    }
    if (n) {
        const Vector2 a = at(e / n, s / n);
        DrawRectangleRec({a.x - 7, a.y - 1, 14, 3}, WHITE);
        DrawRectangleRec({a.x - 1, a.y - 7, 3, 14}, WHITE);
    }
    const auto me = m_countryCompass.find(m_playerCountryId);
    if (me == m_countryCompass.end()) return;
    const Vector2 a = at(me->second.economic, me->second.social);
    if (p && (p->econShift || p->socShift)) {
        const Vector2 b = at(me->second.economic + p->econShift, me->second.social + p->socShift);
        DrawLineEx(a, b, 3, accent);
        DrawCircleLines((int)b.x, (int)b.y, 7, accent);
    }
    DrawCircleV(a, 7, accent);
    DrawCircleV(a, 3, kGround);
}

// ─── Doctrines ──────────────────────────────────────────────────────────────
//
// Three tabs, one page: which folder, which doctrine, and everything about it.
void Game::drawDoctrinesSheet(Rectangle c) {
    const int cid = m_playerCountryId, mode = m_policyTab;   // 0 available, 1 implementing, 2 in force
    const Color accent = hexToColor(m_config.accent()), bad = odPalette::of(odPalette::Role::Bad), good = odPalette::of(odPalette::Role::Good);
    const Vector2 mouse = getMouse();
    const bool click = !m_paused && clickReleasedHere();

    // What this country already runs: doctrine -> its row in m_activePolicies.
    std::unordered_map<std::string, int> running;
    for (int i = 0; i < (int)m_activePolicies.size(); ++i)
        if (m_activePolicies[i].countryId == cid && m_activePolicies[i].turnsRemaining != -1) running[m_activePolicies[i].policyId] = i;
    auto turnsOf = [&](const Policy& p) {
        auto f = running.find(p.id);
        return f == running.end() ? -1 : m_activePolicies[f->second].turnsRemaining;
    };
    std::map<std::string, std::vector<int>> found;
    int total = 0;
    for (int i = 0; i < (int)m_allPolicies.size(); ++i) {
        const Policy& p = m_allPolicies[i];
        const int t = turnsOf(p);
        if (mode == 1 && t <= 0) continue;
        if (mode == 2 && !(running.count(p.id) && t <= 0)) continue;
        if (!policyMatchesSearch(p)) continue;
        found[folderOf(p)].push_back(i);
        ++total;
    }

    const float gutter = 56, fw = std::floor(c.width * 0.17f), dw = std::floor(c.width * 0.39f);
    const float lx = c.x + fw + gutter / 2, lw = c.width - fw - dw - gutter * 1.5f, dx = c.x + c.width - dw;
    DrawRectangleRec({dx - gutter / 2, c.y, 1, c.height}, kRule);

    // ── Folders ──
    if (m_doctrineFolder < 0 || m_doctrineFolder > 6) m_doctrineFolder = 0;
    float y = c.y;
    for (int i = 0; i < 7; ++i) {
        const int n = i ? (int)found[kFolders[i - 1]].size() : total;
        const Rectangle r{c.x, y, fw, 42};
        const bool on = i == m_doctrineFolder, hov = !m_paused && CheckCollisionPointRec(mouse, r);
        if (on || hov) DrawRectangleRec(r, on ? accent : kBand);
        DrawRectangleRec({r.x, r.y + 41, fw, 1}, kRule);
        const Color ink = on ? inkOn(accent) : n ? kInk : kFaint;
        right(TextFormat("%d", n), r.x + fw - 10, y + 13, 16, on ? ink : kDim);
        fitted(T(i ? kFolders[i - 1] : "All"), r.x + 10, y + 12, fw - 50, 18, ink);
        if (hov && click && !on) { m_doctrineFolder = i; m_sheetScroll[0] = 0; Audio::get().playSfx("tab_switch"); }
        y += 42;
    }
    const int left = 3 - m_policiesEnactedThisTurn;
    if (mode == 0)
        odText::drawWrapped(TextFormat(T("Political actions: %d/3 remaining"), left), (int)c.x, (int)y + 22, (int)fw, 16, left > 0 ? kInk : bad);

    // ── The list ──
    const Rectangle box{lx, c.y, lw, 34};
    const bool boxHov = !m_paused && CheckCollisionPointRec(mouse, box);
    if (!m_paused && IsMouseButtonReleased(MOUSE_BUTTON_LEFT)) m_policySearchFocus = boxHov;
    DrawRectangleRec(box, kBand);
    DrawRectangleLinesEx(box, 1, m_policySearchFocus ? accent : boxHov ? kInk : kEdge);
    if (m_policySearch.empty() && !m_policySearchFocus) fitted(T("Search doctrines..."), lx + 12, c.y + 9, lw - 24, 16, kDim);
    else {
        DrawText(m_policySearch.c_str(), (int)lx + 12, (int)c.y + 9, 16, WHITE);
        if (m_policySearchFocus && (int)(GetTime() * 2) % 2 == 0)
            DrawRectangleRec({lx + 14 + MeasureText(m_policySearch.c_str(), 16), c.y + 8, 2, 18}, WHITE);
    }
    if (!m_policySearch.empty()) {
        const Rectangle x{lx + lw - 30, c.y + 2, 28, 30};
        const bool xh = !m_paused && CheckCollisionPointRec(mouse, x);
        DrawLineEx({x.x + 9, x.y + 10}, {x.x + 19, x.y + 20}, 2, xh ? WHITE : kDim);
        DrawLineEx({x.x + 19, x.y + 10}, {x.x + 9, x.y + 20}, 2, xh ? WHITE : kDim);
        if (xh && click) { m_policySearch.clear(); m_sheetScroll[0] = 0; }
    }
    if (policySearchTyping()) m_sheetScroll[0] = 0;

    const float hy = c.y + 48, rowH = 42, groupH = 38;
    DrawText(T("Doctrine"), (int)lx, (int)hy, 14, kDim);
    const float xc = lx + lw * 0.80f, xt = lx + lw - 24;
    right(T("Per turn"), xc, hy, 14, kDim);
    right(T("Turns"), xt, hy, 14, kDim);
    DrawRectangleRec({lx, hy + 22, lw, 2}, kEdge);
    const Rectangle list{lx, hy + 24, lw, c.y + c.height - hy - 24};
    std::vector<int> order;                    // -1-k is folder k's heading
    for (int k = 0; k < 6; ++k) {
        if (m_doctrineFolder && m_doctrineFolder != k + 1) continue;
        const auto& v = found[kFolders[k]];
        if (v.empty()) continue;
        if (!m_doctrineFolder) order.push_back(-1 - k);
        order.insert(order.end(), v.begin(), v.end());
    }
    if (order.empty()) {
        m_selectedPolicyIdx = -1;
        const char* none = !m_policySearch.empty() ? TextFormat(T("No doctrine matches \"%s\""), m_policySearch.c_str())
                         : mode == 1 ? T("No policies currently implementing") : mode == 2 ? T("No active policies") : "-";
        odText::drawWrapped(none, (int)lx, (int)list.y + 14, (int)lw, 17, kDim);
        return;
    }
    // Something is always open on the right.
    if (std::find(order.begin(), order.end(), m_selectedPolicyIdx) == order.end() || m_selectedPolicyIdx < 0)
        for (int i : order) if (i >= 0) { m_selectedPolicyIdx = i; break; }
    float contentH = 0;
    for (int i : order) contentH += i < 0 ? groupH : rowH;
    sheetScroll(list, contentH, m_sheetScroll[0], rowH * 2);
    const float inW = lw - 14;
    BeginScissorMode((int)list.x, (int)list.y, (int)list.width, (int)list.height);
    y = list.y - m_sheetScroll[0];
    for (int i : order) {
        const float h = i < 0 ? groupH : rowH;
        if (y + h < list.y || y > list.y + list.height) { y += h; continue; }
        if (i < 0) {
            DrawText(T(kFolders[-1 - i]), (int)lx, (int)y + 14, 16, accent);
            DrawRectangleRec({lx, y + h - 1, inW, 1}, kEdge);
            y += h;
            continue;
        }
        const Policy& p = m_allPolicies[i];
        const Rectangle r{lx, y, inW, h};
        const bool sel = i == m_selectedPolicyIdx;
        const bool hov = !m_paused && CheckCollisionPointRec(mouse, list) && CheckCollisionPointRec(mouse, r);
        const int t = turnsOf(p);
        const bool runs = running.count(p.id), open = !runs && canCountryEnactPolicy(cid, p);
        if (sel || hov) DrawRectangleRec(r, sel ? Color{38, 47, 60, 255} : kBand);
        if (sel) DrawRectangleLinesEx(r, 1, accent);
        else DrawRectangleRec({lx, y + h - 1, inW, 1}, kRule);
        const Color ink = runs ? (t > 0 ? kWarn : good) : open ? kInk : kFaint;
        fitted(T(p.name), lx + 10, y + 12, lw * 0.80f - 70, 18, ink);
        right(TextFormat("%d", p.costPerTurn), xc, y + 12, 17, open || runs ? kInk : kFaint);
        if (runs && t <= 0 && t >= -1) {       // in force for good: a tick
            DrawLineEx({xt - 16, y + 21}, {xt - 11, y + 26}, 2.5f, good);
            DrawLineEx({xt - 11, y + 26}, {xt - 1, y + 14}, 2.5f, good);
        } else right(TextFormat("%d", t > 0 ? t : t < -1 ? -(t + 1) : p.implementationTurns), xt, y + 12, 17, ink);
        if (hov && click && !sel) { m_selectedPolicyIdx = i; Audio::get().playSfx("click_light"); }
        y += h;
    }
    EndScissorMode();
    if (m_selectedPolicyIdx < 0) return;

    // ── The doctrine ──
    const Policy p = m_allPolicies[m_selectedPolicyIdx];
    const int t = turnsOf(p);
    const bool runs = running.count(p.id);
    const bool tight = c.height < 600;
    y = c.y;
    fitted(T(p.name), dx, y, dw, 26, WHITE, 14);
    y += 36;
    std::string tag = T(folderOf(p).c_str());
    if (p.propagandaDuration > 0) tag += std::string("   ") + TextFormat(T("Campaign: %d turns"), p.propagandaDuration);
    fitted(tag, dx, y, dw, 16, accent);
    y += 28;
    y += odText::drawWrapped(T(p.description), (int)dx, (int)y, (int)dw, 17, kInk) + (tight ? 10 : 18);

    // What it gives and what it takes, side by side.
    const float half = (dw - 28) / 2;
    auto side = [&](const char* name, const std::vector<std::string>& v, float x, Color col) {
        DrawText(T(name), (int)x, (int)y, 14, kDim);
        DrawRectangleRec({x, y + 21, half, 2}, col);
        float yy = y + 30;
        for (const std::string& l : v)
            yy += odText::drawWrapped(doctrineEffectLine(l).c_str(), (int)x, (int)yy, (int)half, 16, kInk) + (tight ? 3 : 6);
        return yy;
    };
    const float ya = side("GAINS", p.tradeoffs.gains, dx, good), yb = side("COSTS", p.tradeoffs.costs, dx + half + 28, bad);
    y = std::max(ya, yb) + (tight ? 6 : 14);

    const float by = c.y + c.height - 46;
    // Where it stands: the reason it is refused, or what it would rule out.
    std::string say;
    Color sayC = kDim;
    const std::string why = runs ? "" : policyBlockReason(cid, p);
    if (runs && t > 0) { say = TextFormat(T("Under way: %d turns left"), t); sayC = kWarn; }
    else if (runs) { say = t < -1 ? std::string(TextFormat(T("%d turns left"), -(t + 1))) : std::string(T("Already in force.")); sayC = good; }
    else if (!why.empty()) { say = why; sayC = bad; }
    else if (const auto clash = conflictingPolicyNames(p); !clash.empty()) {
        std::string names;
        for (const std::string& n : clash) { if (!names.empty()) names += ", "; names += T(n); }
        say = TextFormat(T("Cannot be combined with: %s"), names.c_str());
    }
    const float sayH = say.empty() ? 0 : (float)odText::measureWrapped(say.c_str(), (int)dw, 16);
    if (!say.empty()) odText::drawWrapped(say.c_str(), (int)dx, (int)(by - sayH - 14), (int)dw, 16, sayC);

    // The compass takes what room is left between.
    const float room = by - sayH - 28 - y, size = std::min({room, half, 230.0f});
    if (size >= 100) {
        drawSheetCompass({dx, y, size, size}, &p);
        const float fx = dx + size + 24, fwid = dw - size - 24;
        float fy = y;
        auto fact = [&](const char* name, const std::string& v) {
            if (fy + 44 > y + size + 6) return;
            fitted(name, fx, fy, fwid, 14, kDim, 10);
            fitted(v, fx, fy + 18, fwid, 20, WHITE, 12);
            fy += std::max(48.0f, size / 3.6f);
        };
        fact(T("Per turn"), TextFormat("%d", p.costPerTurn));
        fact(T("Time to set up"), TextFormat(T("%d turns"), p.implementationTurns));
        fact(T("Moves the compass"), TextFormat("%+.0f, %+.0f", p.econShift, p.socShift));
    }

    const Rectangle b{dx, by, dw, 46};
    if (runs) {
        if (sheetButton(b, t > 0 ? T("Cancel") : T("Repeal"), true, false, 20)) {
            Audio::get().playSfx(t > 0 ? "back" : "toggle_off");
            cancelPolicy(running[p.id]);
        }
    } else {
        const bool can = why.empty() && left > 0;
        if (sheetButton(b, left <= 0 ? T("No actions") : can ? T("Enact") : T("Locked"), can, can, 20)) {
            enactPolicy(cid, p.id);
            m_policiesEnactedThisTurn++;
            Audio::get().playSfx("confirm");
        } else if (!can && click && CheckCollisionPointRec(mouse, b)) Audio::get().playSfx("deny");
    }
}

// ─── Analysis ───────────────────────────────────────────────────────────────

// The pacification budget: one slider, on two screens. Returns its height.
float Game::sheetPacification(float x, float y, float w) {
    const Color accent = hexToColor(m_config.accent());
    const CountryIncomeSnapshot cs = computeCountryIncome(m_playerCountryId);
    const float most = pacificationAllocationCap(cs, m_researchAllocation);
    if (m_pacificationAllocation > most) m_pacificationAllocation = most;
    fitted(T("Pacification Budget"), x, y, w - 70, 17, kInk);
    right(TextFormat("%d%%", (int)std::lround(m_pacificationAllocation * 100)), x + w, y - 2, 20, WHITE);
    const Rectangle bar{x, y + 30, w, 12};
    DrawRectangleRec(bar, kTrack);
    DrawRectangleRec({x, bar.y, w * most, 12}, mix(kGround, accent, 0.25f));
    DrawRectangleRec({x, bar.y, w * m_pacificationAllocation, 12}, accent);
    DrawRectangleRec({x + w * m_pacificationAllocation - 3, bar.y - 5, 6, 22}, WHITE);
    float t = m_pacificationAllocation;
    if (!m_paused && m_districtShareDrag < 0 && sliderInteract(bar, 0, t, m_draggingPacification))
        m_pacificationAllocation = std::clamp(t, 0.0f, most);
    return 54;
}

void Game::drawAnalysisSheet(Rectangle c) {
    const int cid = m_playerCountryId;
    const Color accent = hexToColor(m_config.accent()), bad = odPalette::of(odPalette::Role::Bad), warn = odPalette::of(odPalette::Role::Warning);
    const Vector2 mouse = getMouse();
    const bool click = !m_paused && clickReleasedHere();
    const float gutter = 64, rw = std::floor(c.width * 0.31f), lw = c.width - rw - gutter, rx = c.x + lw + gutter;
    DrawRectangleRec({rx - gutter / 2, c.y, 1, c.height}, kRule);

    // ── Where trouble is ──
    float unrest = 0;
    const std::vector<PoliticalHotspot> spots = politicalHotspots(unrest);
    const float rowH = 38;
    // Half the page at most, and no more than there is trouble to list.
    const float halfH = std::min(std::floor((c.height - 34) / 2), 36 + std::max<size_t>(1, spots.size()) * rowH + 8);
    head(T("Political Hotspots"), c.x, c.y, lw);
    Rectangle list{c.x, c.y + 36, lw, halfH - 36};
    if (spots.empty()) DrawText(T("No significant hotspots detected"), (int)c.x, (int)list.y + 14, 17, kDim);
    sheetScroll(list, spots.size() * rowH, m_sheetScroll[0]);
    BeginScissorMode((int)list.x, (int)list.y, (int)list.width, (int)list.height);
    for (size_t i = 0; i < spots.size(); ++i) {
        const PoliticalHotspot& h = spots[i];
        const float y = list.y + i * rowH - m_sheetScroll[0];
        if (y + rowH < list.y || y > list.y + list.height) continue;
        const Province* p = m_provinces.getProvinceById(h.pid);
        const Color col = h.chance > 30 ? bad : h.chance > 15 ? warn : kInk;
        fitted(p && !p->name.empty() ? od::i18n::properName(p->name) : std::string(TextFormat(T("province %d"), h.pid)), c.x, y + 10, lw * 0.34f, 18, kInk);
        fitted(h.ethnic ? T("Ethnic") : h.political ? T("Political") : T("Economic"), c.x + lw * 0.36f, y + 11, lw * 0.14f, 16, kDim);
        const float bx = c.x + lw * 0.52f, bw = lw * 0.24f;
        DrawRectangleRec({bx, y + 14, bw, 10}, kTrack);
        DrawRectangleRec({bx, y + 14, bw * std::min(1.0f, h.chance / 100), 10}, col);
        right(TextFormat("%.0f%%", h.chance), c.x + lw * 0.84f, y + 10, 18, col);
        if (sheetButton({c.x + lw - 14 - 76, y + 4, 76, 29}, T("Go"), true, false, 16, &list)) m_analysisGoTo = h.pid;
        DrawRectangleRec({c.x, y + rowH - 1, lw - 14, 1}, kRule);
    }
    EndScissorMode();

    // ── The peoples ──
    const float my = c.y + halfH + 34;
    const std::vector<PeopleRow> peoples = playerPeoples();
    head(T("Minority Analysis"), c.x, my, lw);
    list = {c.x, my + 36, lw, c.y + c.height - my - 36};
    if (peoples.empty()) DrawText(T("No minority data available"), (int)c.x, (int)list.y + 14, 17, kDim);
    sheetScroll(list, peoples.size() * rowH, m_sheetScroll[1]);
    std::string open;
    BeginScissorMode((int)list.x, (int)list.y, (int)list.width, (int)list.height);
    for (size_t i = 0; i < peoples.size(); ++i) {
        const PeopleRow& e = peoples[i];
        const Rectangle r{c.x, list.y + i * rowH - m_sheetScroll[1], lw - 14, rowH};
        if (r.y + rowH < list.y || r.y > list.y + list.height) continue;
        const bool hov = !m_paused && CheckCollisionPointRec(mouse, list) && CheckCollisionPointRec(mouse, r);
        if (hov) DrawRectangleRec(r, kBand);
        const float a = getMinorityAlignment(cid, e.name), d = minorityDriftPerTurn(cid, e.name);
        DrawRectangleRec({c.x, r.y + 12, 14, 14}, e.color);
        fitted(od::i18n::properName(e.name), c.x + 26, r.y + 10, lw * 0.30f - 26, 18, kInk);
        right(formatPop(e.pop).c_str(), c.x + lw * 0.46f, r.y + 11, 16, kDim);
        const float bx = c.x + lw * 0.52f, bw = lw * 0.18f;
        DrawRectangleRec({bx, r.y + 14, bw, 10}, kTrack);
        DrawRectangleRec({bx, r.y + 14, bw * std::clamp(a / 100, 0.0f, 1.0f), 10}, alignColor(a));
        right(TextFormat("%.0f%%", a), c.x + lw * 0.77f, r.y + 10, 18, alignColor(a));
        right(std::fabs(d) < 0.05f ? "0" : TextFormat("%+.1f", d), c.x + lw * 0.85f, r.y + 11, 16, d < -0.05f ? bad : kDim);
        right(a < 25 ? T("Hostile") : a < 50 ? T("Unhappy") : a < 75 ? T("Neutral") : T("Loyal"), r.x + r.width, r.y + 11, 16, kDim);
        DrawRectangleRec({c.x, r.y + rowH - 1, lw - 14, 1}, kRule);
        if (hov && click) open = e.name;
    }
    EndScissorMode();

    // ── The country ──
    const float size = std::min(rw * 0.52f, c.height < 600 ? 160.0f : 220.0f);
    drawSheetCompass({rx, c.y, size, size}, nullptr);
    const float ux = rx + size + 22, uw = rw - size - 22;
    const Color uc = unrest < 20 ? odPalette::of(odPalette::Role::Good) : unrest < 40 ? warn : bad;
    float y = c.y;
    fitted(TextFormat(T("Unrest: %.1f%%"), unrest), ux, y, uw, 22, uc, 12);
    DrawRectangleRec({ux, y + 32, uw, 10}, kTrack);
    DrawRectangleRec({ux, y + 32, uw * std::min(1.0f, unrest / 100), 10}, uc);
    y += 54;
    if (const float wear = warWearinessOf(cid); wear > 0.05f)
        y += odText::drawWrapped(TextFormat(T("of which war weariness: %.1f"), wear), (int)ux, (int)y, (int)uw, 15, wear < 2 ? warn : bad) + 12;
    const float ly = c.y + size - 42;
    if (y <= ly) {   // what the two marks are
        DrawCircleV({ux + 7, ly + 8}, 6, accent);
        fitted(T("Government"), ux + 22, ly, uw - 22, 15, kDim);
        DrawRectangleRec({ux + 1, ly + 31, 13, 3}, WHITE);
        DrawRectangleRec({ux + 6, ly + 26, 3, 13}, WHITE);
        fitted(T("Population"), ux + 22, ly + 24, uw - 22, 15, kDim);
    }
    y = c.y + size + 28;
    y += sheetPacification(rx, y, rw);
    DrawText(TextFormat(T("Suppression: %.1f%%"), m_pacificationAllocation * 50), (int)rx, (int)y, 16, kDim);
    y += 44;

    if (nationalisationOn()) {
        // Every row shows the ramp, because the ramp is the mechanic: a sector
        // just taken over has not changed yet. See Nationalisation.h.
        const int cap = nationalisationCap(cid);
        std::map<std::string, const odnat::Holding*> holds;
        int held = 0;
        if (auto f = m_nationalised.find(cid); f != m_nationalised.end())
            for (const odnat::Holding& h : f->second) { holds[h.resource] = &h; held += h.held; }
        std::map<std::string, int> sites;
        for (int pid : provincesOf(cid))
            if (auto f = m_provinceIndustry.find(pid); f != m_provinceIndustry.end() && !f->second.specialization.empty()) ++sites[f->second.specialization];
        fitted(T("State Industry"), rx, y, rw, 20, WHITE);
        y += 28;
        fitted(TextFormat(T("%d of %d allowed by your economy"), held, cap), rx, y, rw, 15, cap > 0 ? kDim : bad);
        DrawRectangleRec({rx, y + 24, rw, 2}, kEdge);
        y += 26;
        std::string toggle;
        bool release = false;
        for (const char* res : SPEC_RESOURCES) {
            const float ramp = nationalisationRamp(cid, res);
            const bool isHeld = holds.count(res) && holds[res]->held;
            if (!sites.count(res) && ramp <= 0) continue;
            const Rectangle r{rx, y, rw, ramp > 0 ? 58.0f : 42.0f};
            if (r.y + r.height > c.y + c.height + 10) break;
            const bool hov = !m_paused && CheckCollisionPointRec(mouse, r);
            if (hov) DrawRectangleRec(r, kBand);
            DrawRectangleLinesEx({rx, y + 13, 16, 16}, 1, isHeld || hov ? accent : kEdge);
            if (isHeld) DrawRectangleRec({rx + 4, y + 17, 8, 8}, accent);
            fitted(T(res), rx + 28, y + 12, rw * 0.34f, 18, kInk);
            const float bx = rx + rw * 0.46f, bw = rw * 0.36f;
            DrawRectangleRec({bx, y + 16, bw, 10}, kTrack);
            DrawRectangleRec({bx, y + 16, bw * ramp, 10}, isHeld ? accent : warn);
            right(TextFormat("%.0f%%", ramp * 100), rx + rw, y + 12, 17, ramp > 0 ? WHITE : kFaint);
            if (ramp > 0)
                fitted(TextFormat(T("out +%.0f%%  build +%.0f%%  upkeep +%.0f%%"), (odnat::outputMul(ramp) - 1) * 100,
                                  (odnat::buildCostMul(ramp) - 1) * 100, (odnat::upkeepMul(ramp) - 1) * 100), rx + 28, y + 34, rw - 28, 14, kDim);
            DrawRectangleRec({rx, y + r.height - 1, rw, 1}, kRule);
            if (hov) m_uiHint = isHeld ? T("Release. The output falls away over twenty turns, not at once.")
                              : held >= cap ? T("Your economy is too liberal to take another.")
                              : T("Take into state hands: dearer to build and run, more out of the ground, twenty turns to either.");
            if (hov && click) { toggle = res; release = isHeld; }
            y += r.height;
        }
        if (!toggle.empty()) {
            if (release) releaseNationalised(cid, toggle);
            else { nationalise(cid, toggle); achNote("nationalised"); }
            Audio::get().playSfx("click_soft");
        }
    }
    if (!open.empty()) { m_policyTab = 4; m_peopleSel = open; for (int& k : m_sheetScroll) k = 0; Audio::get().playSfx("tab_switch"); }
}

// ─── Peoples ────────────────────────────────────────────────────────────────
void Game::drawPeoplesSheet(Rectangle c) {
    const int cid = m_playerCountryId;
    const Color accent = hexToColor(m_config.accent()), bad = odPalette::of(odPalette::Role::Bad);
    const Vector2 mouse = getMouse();
    const bool click = !m_paused && clickReleasedHere();
    const std::vector<PeopleRow> peoples = playerPeoples();
    if (peoples.empty()) { DrawText(T("No minority data available"), (int)c.x, (int)c.y, 20, kDim); return; }
    auto cur = std::find_if(peoples.begin(), peoples.end(), [&](const PeopleRow& e) { return e.name == m_peopleSel; });
    if (cur == peoples.end()) { cur = peoples.begin(); m_peopleSel = cur->name; }

    const float gutter = 64, lw = std::floor(c.width * 0.38f), rx = c.x + lw + gutter, rw = c.width - lw - gutter;
    DrawRectangleRec({rx - gutter / 2, c.y, 1, c.height}, kRule);
    const float rowH = 42;
    DrawText(T("Minority"), (int)c.x, (int)c.y + 12, 14, kDim);
    right(T("Population"), c.x + lw * 0.70f, c.y + 12, 14, kDim);
    right(T("Alignment"), c.x + lw - 14, c.y + 12, 14, kDim);
    DrawRectangleRec({c.x, c.y + 34, lw, 2}, kEdge);
    const Rectangle list{c.x, c.y + 36, lw, c.height - 36};
    sheetScroll(list, peoples.size() * rowH, m_sheetScroll[0]);
    BeginScissorMode((int)list.x, (int)list.y, (int)list.width, (int)list.height);
    for (size_t i = 0; i < peoples.size(); ++i) {
        const PeopleRow& e = peoples[i];
        const Rectangle r{c.x, list.y + i * rowH - m_sheetScroll[0], lw - 14, rowH};
        if (r.y + rowH < list.y || r.y > list.y + list.height) continue;
        const bool sel = e.name == m_peopleSel, hov = !m_paused && CheckCollisionPointRec(mouse, list) && CheckCollisionPointRec(mouse, r);
        if (sel || hov) DrawRectangleRec(r, sel ? Color{38, 47, 60, 255} : kBand);
        if (sel) DrawRectangleLinesEx(r, 1, accent);
        else DrawRectangleRec({c.x, r.y + rowH - 1, r.width, 1}, kRule);
        DrawRectangleRec({c.x + 10, r.y + 14, 14, 14}, e.color);
        fitted(od::i18n::properName(e.name), c.x + 36, r.y + 12, lw * 0.48f - 36, 18, kInk);
        right(formatPop(e.pop).c_str(), c.x + lw * 0.70f, r.y + 13, 16, kDim);
        const float a = getMinorityAlignment(cid, e.name);
        right(TextFormat("%.0f%%", a), r.x + r.width - 8, r.y + 12, 18, alignColor(a));
        if (hov && click && !sel) { m_peopleSel = e.name; Audio::get().playSfx("click_light"); }
    }
    EndScissorMode();

    // ── What the state does about them ──
    const std::string who = cur->name;
    const float a = getMinorityAlignment(cid, who), d = minorityDriftPerTurn(cid, who);
    DrawRectangleRec({rx, c.y + 4, 18, 18}, cur->color);
    fitted(od::i18n::properName(who), rx + 30, c.y, rw * 0.5f, 24, WHITE, 14);
    const std::string now = TextFormat(T("Alignment: %.0f%%"), a);
    const std::string per = std::string(TextFormat("%+.1f", std::fabs(d) < 0.05f ? 0.0f : d)) + " " + T("a turn");
    right(per.c_str(), rx + rw, c.y + 5, 17, d < -0.05f ? bad : kDim);
    right(now.c_str(), rx + rw - MeasureText(per.c_str(), 17) - 20, c.y + 4, 19, alignColor(a));
    DrawRectangleRec({rx, c.y + 34, rw, 2}, kEdge);
    const size_t n = std::max<size_t>(1, m_ethnicPolicyCategories.size());
    const float step = std::clamp((c.height - 48) / (float)n, 78.0f, 112.0f);
    float y = c.y + 48;
    for (size_t ci = 0; ci < m_ethnicPolicyCategories.size(); ++ci, y += step) {
        const EthnicPolicyCategory& cat = m_ethnicPolicyCategories[ci];
        const int chosen = ethnicPolicyOption(cid, who, ci);
        fitted(T(cat.displayName), rx, y, rw, 17, kInk);
        const int k = std::max(1, (int)cat.options.size());
        const float bw = (rw - (k - 1) * 8) / k, bh = step < 90 ? 28 : 34;
        int show = chosen;
        for (int o = 0; o < (int)cat.options.size(); ++o) {
            const Rectangle b{rx + o * (bw + 8), y + 23, bw, bh};
            if (!m_paused && CheckCollisionPointRec(mouse, b)) show = o;
            if (sheetButton(b, T(cat.options[o].name), true, o == chosen, 16) && o != chosen) {
                achNote("ethnic_policy_changes");
                setEthnicPolicyOption(cid, who, ci, o);
                Audio::get().playSfx("click_soft");
            }
        }
        if (show >= 0 && show < (int)cat.options.size())
            fitted(T(cat.options[show].desc), rx, y + 23 + bh + 6, rw, 15, show == chosen ? kDim : kInk, 10);
    }
}

// ─── Districts ──────────────────────────────────────────────────────────────
//
// The map, the districts painted on it, and the law in the chosen one.
void Game::drawDistrictsSheet(Rectangle area) {
    const int cid = m_playerCountryId;
    ensureDefaultDistrict(cid);
    auto& ds = m_districts[cid];
    if (ds.empty()) return;
    m_districtSel = std::clamp(m_districtSel, 0, (int)ds.size() - 1);
    const Color accent = hexToColor(m_config.accent()), bad = odPalette::of(odPalette::Role::Bad), good = odPalette::of(odPalette::Role::Good);
    const Vector2 mouse = getMouse();
    const bool live = !m_paused, click = live && clickReleasedHere();
    const float rail = std::clamp(std::floor(area.width * 0.235f), 290.0f, 370.0f);
    const Rectangle map{area.x, area.y, area.width - 2 * rail, area.height};
    if (!IsMouseButtonDown(MOUSE_BUTTON_LEFT)) { m_districtShareDrag = -1; m_districtPainting = false; }

    // ── The map, to scale ──
    const float tw = (float)m_provinces.getWidth(), th = (float)m_provinces.getHeight();
    if (tw > 0 && th > 0 && m_politicalTex.id > 0) {
        rebuildDistrictOverlay(cid, (int)tw, (int)th);
        const float unit = map.width / tw;     // zoom 1 is the width of the world
        if (const int key = cid * 10000 + (int)map.width; key != m_districtFitKey) {
            m_districtFitKey = key;            // open on the country
            m_districtMapZoom = 1;
            m_districtMapSrcX = m_districtMapSrcY = 0;
            int bx0, by0, bx1, by1;
            if (boundsOfProvinces(provincesOf(cid), bx0, by0, bx1, by1)) {
                const float bw = bx1 - bx0 + 1.0f, bh = by1 - by0 + 1.0f;
                m_districtMapZoom = std::clamp(std::min(map.width / bw, map.height / bh) * 0.88f / unit, 1.0f, 16.0f);
                const float s = unit * m_districtMapZoom;
                m_districtMapSrcX = (bx0 + bx1) / 2.0f - map.width / s / 2;
                m_districtMapSrcY = (by0 + by1) / 2.0f - map.height / s / 2;
            }
        }
        const bool over = live && CheckCollisionPointRec(mouse, map);
        if (const float wheel = over ? odMouseWheel() : 0.0f; wheel != 0) {
            const float was = unit * m_districtMapZoom;
            m_districtMapZoom = std::clamp(m_districtMapZoom * (wheel > 0 ? 1.2f : 1 / 1.2f), 1.0f, 16.0f);
            const float now = unit * m_districtMapZoom;
            m_districtMapSrcX += (mouse.x - map.x) * (1 / was - 1 / now);
            m_districtMapSrcY += (mouse.y - map.y) * (1 / was - 1 / now);
        }
        const float s = unit * m_districtMapZoom;
        if (over && IsMouseButtonPressed(MOUSE_BUTTON_RIGHT)) { m_districtMapDragging = true; m_districtMapDragFrom = mouse; }
        if (!IsMouseButtonDown(MOUSE_BUTTON_RIGHT)) m_districtMapDragging = false;
        if (m_districtMapDragging) {
            m_districtMapSrcX -= (mouse.x - m_districtMapDragFrom.x) / s;
            m_districtMapSrcY -= (mouse.y - m_districtMapDragFrom.y) / s;
            m_districtMapDragFrom = mouse;
        }
        auto hold = [](float at, float seen, float all) { return seen >= all ? (all - seen) / 2 : std::clamp(at, 0.0f, all - seen); };
        m_districtMapSrcX = hold(m_districtMapSrcX, map.width / s, tw);
        m_districtMapSrcY = hold(m_districtMapSrcY, map.height / s, th);
        const Rectangle dst{map.x - m_districtMapSrcX * s, map.y - m_districtMapSrcY * s, tw * s, th * s};
        BeginScissorMode((int)map.x, (int)map.y, (int)map.width, (int)map.height);
        DrawTexturePro(m_politicalTex, polSrc({0, 0, tw, th}), dst, {0, 0}, 0, WHITE);
        DrawRectangleRec(map, Fade(kGround, 0.5f));   // everyone else steps back
        DrawTexturePro(m_districtOverlayTex, {0, 0, (float)m_districtOverlayTex.width, (float)m_districtOverlayTex.height}, dst, {0, 0}, 0, WHITE);
        EndScissorMode();

        // Held, not clicked: a district is a shape, and it is painted.
        if (over && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) m_districtPainting = true;
        const Province* under = nullptr;
        if (over) {
            const int px = (int)(m_districtMapSrcX + (mouse.x - map.x) / s), py = (int)(m_districtMapSrcY + (mouse.y - map.y) / s);
            if (px >= 0 && py >= 0 && px < (int)tw && py < (int)th) under = m_provinces.getProvince(px, py);
            if (under && (under->id <= 0 || under->countryId != cid)) under = nullptr;
        }
        if (under && m_districtPainting && !m_districtMapDragging) paintDistrict(under->id);
        const Rectangle strip{map.x, map.y + map.height - 34, map.width, 34};
        DrawRectangleRec(strip, Fade(kGround, 0.88f));
        std::string tell = T("Hold left mouse to paint into the selected district | right-drag to pan");
        if (under)
            if (const int at = districtIndexOf(cid, under->id); at >= 0)
                tell = (under->name.empty() ? "" : od::i18n::properName(under->name) + "  -  ") + districtDisplayName(ds[(size_t)at]);
        fitted(tell, map.x + 40, strip.y + 9, map.width - 60, 15, under ? kInk : kDim, 10);
    }

    // ── The districts ──
    const Color ground{16, 20, 27, 255};
    const float ax = map.x + map.width, x = ax + 22, w = rail - 44;
    DrawRectangleRec({ax, area.y, 2 * rail, area.height}, ground);
    DrawRectangleRec({ax, area.y, 1, area.height}, kEdge);
    DrawRectangleRec({ax + rail, area.y, 1, area.height}, kRule);
    float y = area.y + 22;
    y += sheetPacification(x, y, w);
    y += odText::drawWrapped(T("Every district draws its share of this."), (int)x, (int)y, (int)w, 14, kDim) + 14;
    if (sheetButton({x, y, w, 34}, T("+ New district"))) { addDistrict(); m_sheetScroll[0] = 1 << 20; Audio::get().playSfx("click_soft"); }
    y += 42;
    const float bw = (w - 8) / 2;
    const Rectangle eq{x, y, bw, 30}, sz{x + bw + 8, y, bw, 30};
    if (sheetButton(eq, T("Split equally"), true, false, 15)) { splitDistrictSharesEqually(cid); Audio::get().playSfx("click_soft"); }
    if (sheetButton(sz, T("Split by size"), true, false, 15)) { splitDistrictSharesBySize(cid); Audio::get().playSfx("click_soft"); }
    if (live && CheckCollisionPointRec(mouse, eq)) m_uiHint = T("Every district gets the same money, whatever it holds");
    if (live && CheckCollisionPointRec(mouse, sz)) m_uiHint = T("Money follows the ground: the same suppression everywhere");
    y += 44;

    const float rowH = 92;
    Rectangle list{ax + 1, y, rail - 1, area.y + area.height - y};
    DrawRectangleRec({ax + 1, y - 1, rail - 1, 1}, kEdge);
    sheetScroll(list, ds.size() * rowH, m_sheetScroll[0]);
    const double held = (double)provincesOf(cid).size();
    int remove = -1;
    BeginScissorMode((int)list.x, (int)list.y, (int)list.width, (int)list.height);
    for (size_t i = 0; i < ds.size(); ++i) {
        District& d = ds[i];
        const Rectangle r{list.x, y + i * rowH - m_sheetScroll[0], list.width, rowH};
        if (r.y + rowH < list.y || r.y > list.y + list.height) continue;
        const bool sel = (int)i == m_districtSel, in = live && CheckCollisionPointRec(mouse, list), hov = in && CheckCollisionPointRec(mouse, r);
        if (sel || hov) DrawRectangleRec(r, sel ? Color{38, 47, 60, 255} : kBand);
        DrawRectangleRec({r.x, r.y + rowH - 1, r.width, 1}, kRule);
        // Its colour is the map's legend, and a click picks another.
        const Rectangle sw{x, r.y + 14, 22, 22};
        const bool sh = in && CheckCollisionPointRec(mouse, sw);
        DrawRectangleRec(sw, Color{d.r, d.g, d.b, 255});
        if (sh) DrawRectangleLinesEx(sw, 2, WHITE);
        const Rectangle del{x + w - 26, r.y + 12, 26, 26};
        const bool dh = in && ds.size() > 1 && CheckCollisionPointRec(mouse, del);
        if (ds.size() > 1) {
            DrawLineEx({del.x + 8, del.y + 8}, {del.x + 18, del.y + 18}, 2, dh ? bad : kDim);
            DrawLineEx({del.x + 18, del.y + 8}, {del.x + 8, del.y + 18}, 2, dh ? bad : kDim);
            if (dh) m_uiHint = T("Remove this district; its provinces join the nearest one");
        }
        fitted(districtDisplayName(d), x + 34, r.y + 16, w - 66, 18, sel ? WHITE : kInk);
        std::string what = TextFormat(T("%d province(s)"), (int)d.provinces.size());
        fitted(what, x, r.y + 44, w * 0.5f, 14, kDim, 9);
        if (held > 0 && !d.provinces.empty()) {
            const double f = std::min(6.0, d.sharePct / 100.0 / (d.provinces.size() / held));
            int fs = 14;
            const std::string t = odText::fitToWidth(TextFormat(T("suppression x%.2f"), f), (int)(w * 0.5f) - 6, fs, 9);
            right(t.c_str(), x + w, r.y + 44, fs, kDim);
        }
        const Rectangle bar{x, r.y + 70, w - 52, 8}, grab{x - 8, r.y + 62, w - 36, 24};
        DrawRectangleRec(bar, kTrack);
        DrawRectangleRec({bar.x, bar.y, bar.width * d.sharePct / 100.0f, 8}, mix(kGround, accent, 0.6f));
        DrawRectangleRec({bar.x + bar.width * d.sharePct / 100.0f - 2, bar.y - 4, 5, 16}, kInk);
        right(TextFormat("%d%%", d.sharePct), x + w, r.y + 66, 15, kInk);
        const bool onBar = in && CheckCollisionPointRec(mouse, grab);
        if (onBar && !m_draggingPacification && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) m_districtShareDrag = (int)i;
        if (m_districtShareDrag == (int)i) {
            d.sharePct = std::clamp((int)std::lround((mouse.x - bar.x) / bar.width * 100), 0, 100);
            normaliseDistrictShares(cid, (int)i);
        }
        if (click && dh) remove = (int)i;
        else if (click && sh) {
            const Color c = ColorFromHSV((float)(GetRandomValue(0, 35) * 10), 0.55f, 0.85f);
            d.r = c.r; d.g = c.g; d.b = c.b;
            m_districtOverlayDirty = true;
            Audio::get().playSfx("click_soft");
        } else if (hov && click && !onBar && !sel) {
            m_districtSel = (int)i;
            m_districtOverlayDirty = true;
            m_sheetScroll[1] = 0;
            Audio::get().playSfx("tab_switch");
        }
    }
    EndScissorMode();
    if (remove >= 0) { removeDistrict(remove); Audio::get().playSfx("click_soft"); }

    // ── The law there ──
    District& sel = ds[(size_t)m_districtSel];
    const float lx = ax + rail + 22;
    y = area.y + 22;
    DrawRectangleRec({lx, y + 2, 18, 18}, Color{sel.r, sel.g, sel.b, 255});
    fitted(TextFormat(T("Regional law in %s"), districtDisplayName(sel).c_str()), lx + 30, y, w - 30, 20, WHITE, 12);
    fitted(TextFormat(T("%d province(s) to administer"), (int)sel.provinces.size()), lx, y + 34, w, 15, kDim);
    y += 66;
    DrawRectangleRec({ax + rail + 1, y - 1, rail - 1, 1}, kEdge);
    list = {ax + rail + 1, y, rail - 1, area.y + area.height - y};
    std::vector<float> tall;
    float all = 0;
    for (const auto& law : m_districtLaws) {
        tall.push_back(66.0f + odText::measureWrapped(T(law.description), (int)w - 34, 14));
        all += tall.back();
    }
    sheetScroll(list, all, m_sheetScroll[1]);
    BeginScissorMode((int)list.x, (int)list.y, (int)list.width, (int)list.height);
    y -= m_sheetScroll[1];
    for (size_t i = 0; i < m_districtLaws.size(); ++i) {
        const auto& law = m_districtLaws[i];
        const Rectangle r{list.x, y, list.width, tall[i]};
        y += tall[i];
        if (r.y + r.height < list.y || r.y > list.y + list.height) continue;
        const auto has = std::find(sel.policies.begin(), sel.policies.end(), law.id);
        const bool on = has != sel.policies.end(), hov = live && CheckCollisionPointRec(mouse, list) && CheckCollisionPointRec(mouse, r);
        if (on || hov) DrawRectangleRec(r, on ? mix(ground, accent, 0.14f) : kBand);
        DrawRectangleRec({r.x, r.y + r.height - 1, r.width, 1}, kRule);
        DrawRectangleLinesEx({lx, r.y + 13, 18, 18}, 1, on || hov ? accent : kEdge);
        if (on) DrawRectangleRec({lx + 4, r.y + 17, 10, 10}, accent);
        // Priced by the province: the same law is another bill elsewhere.
        const std::string bill = TextFormat("-%.1f", law.costPerTurn * (float)sel.provinces.size());
        right(bill.c_str(), lx + w, r.y + 14, 16, kWarn);
        fitted(T(law.name), lx + 30, r.y + 13, w - 42 - MeasureText(bill.c_str(), 16), 17, on ? WHITE : kInk);
        const int h = odText::drawWrapped(T(law.description), (int)lx + 30, (int)r.y + 36, (int)w - 34, 14, kDim);
        float ex = lx + 30;
        auto term = [&](float v, const char* name, bool up) {
            if (std::fabs(v) < 0.05f) return;
            const std::string t = std::string(TextFormat("%+.0f%%", v)) + name;
            DrawText(t.c_str(), (int)ex, (int)r.y + 42 + h, 14, (v > 0) == up ? good : bad);
            ex += MeasureText(t.c_str(), 14) + 12;
        };
        term(law.unrestPct, T(" unrest"), false);
        term(law.incomePct, T(" income"), true);
        term(law.growthPct, T(" growth"), true);
        if (hov && click) {
            if (on) sel.policies.erase(has);
            else sel.policies.push_back(law.id);
            Audio::get().playSfx("click_soft");
        }
    }
    EndScissorMode();
}
