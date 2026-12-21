// Game_PopulationUI.cpp -- the population overlay and the Remembrance record.
//
// Opened from the province panel's population tab, in either theme. Modal:
// it is drawn in the ceasefire layer and answers its own clicks, and
// Game::update() lets nothing underneath move while it is open. The rules it
// shows are Game_Population.cpp's; nothing here decides what is allowed.

#include "Game.h"
#include "GameInternals.h"
#include "Audio.h"
#include "i18n/Locale.h"
#include <algorithm>
#include <cmath>
#include <map>

namespace {

const Color kPanel{22, 24, 32, 250}, kLine{90, 94, 115, 255}, kInk{225, 225, 232, 255},
            kDimInk{150, 152, 168, 255}, kWarnInk{225, 170, 120, 255}, kSel{60, 58, 44, 255};

// Word-wrapped text; returns the height used.
float wrapped(const std::string& text, float x, float y, float w, int fs, Color c, int maxLines = 99) {
    float at = y;
    int lines = 0;
    size_t pos = 0;
    while (pos < text.size() && lines < maxLines) {
        size_t end = text.size();
        while (end > pos && MeasureText(text.substr(pos, end - pos).c_str(), fs) > w) {
            const size_t sp = text.rfind(' ', end - 1);
            if (sp == std::string::npos || sp <= pos) break;
            end = sp;
        }
        DrawText(text.substr(pos, end - pos).c_str(), (int)x, (int)at, fs, c);
        at += fs + 5;
        ++lines;
        pos = end;
        while (pos < text.size() && text[pos] == ' ') ++pos;
    }
    return at - y;
}

bool button(Rectangle r, const char* label, Vector2 mouse, bool live, int fs = 15) {
    const bool hov = live && CheckCollisionPointRec(mouse, r);
    DrawRectangleRec(r, hov ? Color{70, 70, 92, 255} : Color{46, 48, 62, 255});
    DrawRectangleLinesEx(r, 1, hov ? Color{140, 140, 170, 255} : kLine);
    DrawText(label, (int)(r.x + (r.width - MeasureText(label, fs)) / 2), (int)(r.y + (r.height - fs) / 2), fs, WHITE);
    return hov && IsMouseButtonReleased(MOUSE_BUTTON_LEFT);
}

// i18n-begin
const char* const kActionText[] = {
    "",
    "Schools and incentives. Slowly brings them into the majority culture, and they warm to the government. Costs money each turn.",
    "Self-government for their province. They warm to the government quickly; a quarter of the province's income is given up each turn.",
    "Pays a fifth of them to move to another of your provinces, of their own will.",
    "Forces most of them from their homes to another of your provinces. Many die on the way.",
    "Drives most of them across the border, to their kin state if they have one. Some die on the way.",
    "Holds them in camps until released. People die in the camps every turn.",
    "Kills most of them.",
};
// i18n-end

}  // namespace

// ── THE "?" ──
//
// Beside every coercive option and the "Carry it out" of a historical event.
// The words are fixed and are the same everywhere they appear.
bool Game::drawPopHelp(float x, float y, float size) {
    const Vector2 c{x + size / 2, y + size / 2};
    const bool hov = CheckCollisionPointCircle(getMouse(), c, size / 2 + 2);
    DrawCircleV(c, size / 2, hov ? Color{110, 110, 140, 255} : Color{70, 72, 92, 255});
    const int fs = (int)(size * 0.8f);
    DrawText("?", (int)(c.x - MeasureText("?", fs) / 2.0f), (int)(c.y - fs / 2.0f), fs, WHITE);
    if (hov) m_popHelpTipAt = {x, y + size};
    return hov;
}

void Game::drawPopHelpTip() {
    if (m_popHelpTipAt.x < 0) return;
    // One line: the i18n extractor reads a T() call's literal from one line.
    const char* text = T("This is your choice as the player. OpenDoctrines does not condone genocide, ethnic cleansing or any atrocity. It is modelled because it happened, and it carries severe consequences here.");
    const float w = 380;
    float x = std::min(m_popHelpTipAt.x, (float)m_screenW - w - 12);
    float y = m_popHelpTipAt.y + 6;
    // Measured first so the box fits the text in every language.
    const float h = 20 + [&] {
        float lines = 1, at = 0;
        std::string t = text;
        size_t pos = 0;
        while (pos < t.size()) {
            size_t end = t.size();
            while (end > pos && MeasureText(t.substr(pos, end - pos).c_str(), 15) > w - 24) {
                const size_t sp = t.rfind(' ', end - 1);
                if (sp == std::string::npos || sp <= pos) break;
                end = sp;
            }
            at += 20;
            pos = end;
            while (pos < t.size() && t[pos] == ' ') ++pos;
            if (pos < t.size()) lines++;
        }
        return at;
    }();
    if (y + h > m_screenH - 8) y = m_popHelpTipAt.y - h - 30;
    DrawRectangleRec({x, y, w, h}, Color{12, 13, 18, 250});
    DrawRectangleLinesEx({x, y, w, h}, 1, Color{150, 140, 110, 255});
    wrapped(text, x + 12, y + 10, w - 24, 15, kInk);
    m_popHelpTipAt = {-1.0f, -1.0f};
}

void Game::drawPopulationActions() {
    const int pid = m_popActionsPid;
    const Province* p = m_provinces.getProvinceById(pid);
    const int cid = m_playerCountryId;
    if (!p || p->countryId != cid) { m_popActionsPid = 0; return; }
    const Vector2 mouse = getMouse();
    const bool live = !m_showRemembrance;   // Remembrance is over it

    DrawRectangle(0, 0, m_screenW, m_screenH, {0, 0, 0, 200});
    const float W = std::min(940.0f, m_screenW - 40.0f), H = std::min(640.0f, m_screenH - 60.0f);
    const Rectangle box{(m_screenW - W) / 2, (m_screenH - H) / 2, W, H};
    DrawRectangleRec(box, kPanel);
    DrawRectangleLinesEx(box, 1, kLine);
    const std::string place = !p->name.empty() ? od::i18n::properName(p->name) : std::string(TextFormat(T("province %d"), pid));
    DrawText(TextFormat(T("Population of %s"), place.c_str()), (int)box.x + 20, (int)box.y + 16, 21, WHITE);
    DrawText(formatPop(m_provincePopulations.count(pid) ? m_provincePopulations[pid] : 0).c_str(),
             (int)box.x + 20, (int)box.y + 44, 15, kDimInk);

    // ── The communities ──
    const float listX = box.x + 14, listY = box.y + 74, listW = 270, rowH = 44;
    std::vector<MinorityGroup> gs;
    if (auto it = m_provinceMinorities.find(pid); it != m_provinceMinorities.end()) gs = it->second;
    std::sort(gs.begin(), gs.end(), [](const auto& a, const auto& b) { return a.pct != b.pct ? a.pct > b.pct : a.name < b.name; });
    const std::string& titular = titularGroupOf(cid);
    float y = listY;
    for (const auto& g : gs) {
        if (y + rowH > box.y + H - 60) break;
        const Rectangle r{listX, y, listW, rowH - 4};
        const bool sel = g.name == m_popActionsGroup;
        const bool hov = live && CheckCollisionPointRec(mouse, r);
        DrawRectangleRec(r, sel ? kSel : hov ? Color{40, 42, 56, 255} : Color{30, 32, 42, 255});
        auto col = m_minorityColors.find(g.name);
        DrawRectangleRec({r.x + 8, r.y + 14, 12, 12}, col != m_minorityColors.end() ? col->second : GRAY);
        DrawText(od::i18n::properName(g.name).c_str(), (int)r.x + 28, (int)r.y + 5, 16, WHITE);
        const std::string sub = g.name == titular
            ? std::string(T("the majority"))
            : std::string(TextFormat(T("%s, alignment %.0f%%"), formatPop(groupPopIn(pid, g.name)).c_str(),
                                     getMinorityAlignmentIn(pid, cid, g.name)));
        DrawText(sub.c_str(), (int)r.x + 28, (int)r.y + 23, 13, kDimInk);
        const int running = popActionFor(cid, pid, g.name);
        if (running) DrawText("*", (int)(r.x + r.width - 16), (int)r.y + 6, 20, kWarnInk);
        if (hov && clickReleasedHere() && g.name != titular) {
            m_popActionsGroup = g.name;
            m_popActionsKind = 0;
            m_popActionsScroll = 0;
            Audio::get().playSfx("click_soft");
        }
        y += rowH;
    }

    // ── The actions, or where to send them ──
    const float ax = listX + listW + 18, aw = box.x + W - 16 - ax, ay = listY;
    const Rectangle area{ax, ay, aw, box.y + H - 64 - ay};
    const std::string& group = m_popActionsGroup;
    if (group.empty() || groupPopIn(pid, group) <= 0) {
        wrapped(T("Choose a community on the left to see what your government can do for them, or to them."),
                ax, ay + 6, aw, 16, kDimInk);
    } else if (m_popActionsKind) {
        // Where to: your other provinces, nearest first.
        const int kind = m_popActionsKind;
        DrawText(TextFormat(T("%s: where to?"), T(popActionName(kind))), (int)ax, (int)ay, 18, WHITE);
        float lo = 0, la = 0;
        const bool here = provinceLonLat(pid, lo, la);
        std::vector<std::pair<float, int>> dests;
        for (int d : provincesOf(cid)) {
            if (d == pid) continue;
            float lo2 = 0, la2 = 0;
            const float km = here && provinceLonLat(d, lo2, la2) ? std::hypot(lo2 - lo, la2 - la) : 1e9f;
            dests.push_back({km, d});
        }
        std::sort(dests.begin(), dests.end());
        const Rectangle list{ax, ay + 30, aw, area.height - 30};
        if (live && CheckCollisionPointRec(mouse, list)) m_popActionsScroll -= odMouseWheel() * 40.0f;
        const float dh = 30;
        m_popActionsScroll = std::clamp(m_popActionsScroll, 0.0f, std::max(0.0f, dests.size() * dh - list.height));
        BeginScissorMode((int)list.x, (int)list.y, (int)list.width, (int)list.height);
        for (size_t i = 0; i < dests.size(); ++i) {
            const Rectangle r{list.x, list.y + i * dh - m_popActionsScroll, list.width, dh - 2};
            if (r.y + dh < list.y || r.y > list.y + list.height) continue;
            const Province* dp = m_provinces.getProvinceById(dests[i].second);
            const bool hov = live && CheckCollisionPointRec(mouse, list) && CheckCollisionPointRec(mouse, r);
            DrawRectangleRec(r, hov ? Color{44, 46, 60, 255} : Color{30, 32, 42, 255});
            const std::string nm = dp && !dp->name.empty() ? od::i18n::properName(dp->name)
                                                           : std::string(TextFormat(T("province %d"), dests[i].second));
            DrawText(nm.c_str(), (int)r.x + 10, (int)r.y + 7, 15, WHITE);
            const long long dpop = m_provincePopulations.count(dests[i].second) ? m_provincePopulations[dests[i].second] : 0;
            const char* ps = TextFormat("%s", formatPop(dpop).c_str());
            DrawText(ps, (int)(r.x + r.width - 10 - MeasureText(ps, 14)), (int)r.y + 8, 14, kDimInk);
            if (hov && clickReleasedHere()) {
                if (issuePopAction(cid, pid, group, kind, dests[i].second)) Audio::get().playSfx("click_light");
                m_popActionsKind = 0;
            }
        }
        EndScissorMode();
    } else {
        const int running = popActionFor(cid, pid, group);
        float yy = ay;
        for (int kind = POPA_INTEGRATE; kind < POPA_COUNT; ++kind) {
            if (kind == POPA_KILL && !m_atrocities) continue;   // not offered at all in this world
            const bool isOn = running == kind;
            const std::string why = isOn ? std::string() : popActionProblem(cid, pid, group, kind, 0);
            // A destination is chosen next, so "choose one of your provinces"
            // is not a reason it cannot be ordered.
            const bool destOnly = popActionNeedsDestination(kind) &&
                                  (why == "Choose one of your provinces to send them to" || why == "Choose a different province");
            const bool ok = isOn || why.empty() || destOnly;
            const float rh = 66;
            if (yy + rh > area.y + area.height) break;
            DrawRectangleRec({ax, yy, aw, rh - 6}, isOn ? kSel : Color{30, 32, 42, 255});
            const char* nm = T(popActionName(kind));
            DrawText(nm, (int)ax + 10, (int)yy + 6, 17, ok ? WHITE : kDimInk);
            if (popActionCoercive(kind)) drawPopHelp(ax + 16 + MeasureText(nm, 17), yy + 6, 18);
            const double cost = popActionCost(cid, pid, group, kind);
            if (cost > 0) {
                const char* cs = popActionLasts(kind) ? TextFormat(T("$%.1f a turn"), cost) : TextFormat("$%.1f", cost);
                DrawText(cs, (int)(ax + aw - 140 - MeasureText(cs, 14)), (int)yy + 8, 14, kDimInk);
            }
            const std::string line = ok ? std::string(T(kActionText[kind])) : T(why.c_str());
            wrapped(line, ax + 10, yy + 28, aw - 150, 13, ok ? kDimInk : kWarnInk, 2);
            const Rectangle b{ax + aw - 120, yy + 14, 110, 32};
            if (isOn) {
                if (button(b, popActionLasts(kind) ? T("Stop") : T("Cancel"), mouse, live) && m_pressScreen == m_currentScreen)
                    cancelPopAction(cid, pid, group, kind);
            } else if (ok && !running) {
                if (button(b, popActionLasts(kind) ? T("Start") : T("Order"), mouse, live) && m_pressScreen == m_currentScreen) {
                    if (popActionNeedsDestination(kind)) { m_popActionsKind = kind; m_popActionsScroll = 0; }
                    else if (issuePopAction(cid, pid, group, kind, 0)) Audio::get().playSfx("click_light");
                }
            }
            yy += rh;
        }
    }

    // ── Footer ──
    const Rectangle rem{box.x + 16, box.y + H - 50, 220, 36};
    if (button(rem, TextFormat(T("Remembrance (%d)"), (int)m_remembrance.size()), mouse, live)) {
        m_showRemembrance = true;
        m_remembranceScroll = 0;
    }
    const Rectangle close{box.x + W - 128, box.y + H - 50, 112, 36};
    if (button(close, m_popActionsKind ? T("Back") : T("Close"), mouse, live)) {
        if (m_popActionsKind) m_popActionsKind = 0;
        else { m_popActionsPid = 0; if (m_renderer) m_renderer->setPaused(false); }
    }
    drawPopHelpTip();
}

// ── REMEMBRANCE ──
//
// Every coercive act in this world, newest first. One row for each act on one
// community on one turn, however many provinces it reached: a deportation of a
// whole people is one event, not forty.
void Game::drawRemembrance() {
    const Vector2 mouse = getMouse();
    DrawRectangle(0, 0, m_screenW, m_screenH, {0, 0, 0, 210});
    const float W = std::min(860.0f, m_screenW - 40.0f), H = std::min(660.0f, m_screenH - 50.0f);
    const Rectangle box{(m_screenW - W) / 2, (m_screenH - H) / 2, W, H};
    DrawRectangleRec(box, Color{18, 18, 22, 252});
    DrawRectangleLinesEx(box, 1, Color{120, 112, 90, 255});
    DrawText(T("Remembrance"), (int)box.x + 24, (int)box.y + 18, 24, Color{230, 220, 195, 255});
    DrawText(T("Every act of persecution in this world, and the people it took."), (int)box.x + 24, (int)box.y + 50,
             15, kDimInk);

    struct Row { int turn; std::string date, who, group, event; int kind; long long dead = 0, displaced = 0; int places = 0; std::string place; int pid = 0; };
    std::vector<Row> rows;
    std::map<std::string, size_t> at;
    for (const RemembranceEntry& e : m_remembrance) {
        const std::string key = std::to_string(e.turn) + "|" + e.perpetratorIso + "|" + e.group + "|" +
                                std::to_string(e.kind) + "|" + e.eventId;
        auto it = at.find(key);
        if (it == at.end()) {
            at[key] = rows.size();
            rows.push_back({e.turn, e.date, e.perpetrator, e.group, e.eventId, e.kind});
            it = at.find(key);
        }
        Row& r = rows[it->second];
        r.dead += e.dead;
        r.displaced += e.displaced;
        r.places++;
        if (r.places == 1) { r.place = e.place; r.pid = e.pid; }
    }
    std::reverse(rows.begin(), rows.end());

    const Rectangle list{box.x + 16, box.y + 84, W - 32, H - 84 - 64};
    if (CheckCollisionPointRec(mouse, list)) m_remembranceScroll -= odMouseWheel() * 40.0f;
    const float rh = 74;
    m_remembranceScroll = std::clamp(m_remembranceScroll, 0.0f, std::max(0.0f, rows.size() * rh - list.height));
    if (rows.empty())
        wrapped(T("Nothing has been recorded. May it stay that way."), list.x + 8, list.y + 10, list.width - 16, 16, kDimInk);
    BeginScissorMode((int)list.x, (int)list.y, (int)list.width, (int)list.height);
    for (size_t i = 0; i < rows.size(); ++i) {
        const Row& r = rows[i];
        const float y = list.y + i * rh - m_remembranceScroll;
        if (y + rh < list.y || y > list.y + list.height) continue;
        DrawRectangleRec({list.x, y + rh - 2, list.width, 1}, Color{60, 58, 52, 255});
        const char* title = r.event.empty() ? T(popActionName(r.kind)) : T(historicalEventTitle(r.event));
        DrawText(title, (int)list.x + 8, (int)y + 6, 18, Color{230, 220, 195, 255});
        DrawText(r.date.c_str(), (int)(list.x + list.width - 8 - MeasureText(r.date.c_str(), 14)), (int)y + 9, 14, kDimInk);
        const std::string where = r.places > 1 ? std::string(TextFormat(T("%d provinces"), r.places))
                                               : !r.place.empty() ? od::i18n::properName(r.place)
                                                                  : std::string(TextFormat(T("province %d"), r.pid));
        const std::string line1 = TextFormat(T("The %s community, in %s. By order of %s."),
                                             od::i18n::properName(r.group).c_str(), where.c_str(),
                                             od::i18n::properName(r.who).c_str());
        DrawText(line1.c_str(), (int)list.x + 8, (int)y + 30, 15, kInk);
        std::string line2;
        if (r.dead > 0) line2 += TextFormat(T("%s killed."), formatPop(r.dead).c_str());
        if (r.displaced > 0) {
            if (!line2.empty()) line2 += "  ";
            line2 += r.kind == POPA_INTERN ? TextFormat(T("%s interned."), formatPop(r.displaced).c_str())
                                           : TextFormat(T("%s driven from their homes."), formatPop(r.displaced).c_str());
        }
        if (!line2.empty()) DrawText(line2.c_str(), (int)list.x + 8, (int)y + 50, 14, kDimInk);
    }
    EndScissorMode();
    const Rectangle close{box.x + W - 128, box.y + H - 50, 112, 36};
    if (button(close, T("Close"), mouse, true) && m_pressScreen == m_currentScreen) {
        m_showRemembrance = false;
        if (!m_popActionsPid && m_renderer) m_renderer->setPaused(false);
    }
}
