// What is built on the ground, as sheets: the Monuments screen, and the
// province panel's air and monument pages. The old panels are in
// Game_MonumentPanel.cpp and Game::drawCountryPanel (Game_Render.cpp).

#include "Game.h"
#include "Sheet.h"
#include "Theme.h"   // force-included in the client, not the server
#include "GameInternals.h"
#include "AirParts.h"
#include "AirStructures.h"
#include "Audio.h"
#include "Monuments.h"
#include "Palette.h"
#include "i18n/Locale.h"

#include <algorithm>
#include <cmath>

using namespace odSheet;

namespace {
const Color kFaint{112, 121, 136, 255};

void pips(float x, float y, int level, int most, Color c) {
    for (int i = 0; i < most; ++i) {
        const Rectangle r{x + i * 18, y, 14, 14};
        if (i < level) DrawRectangleRec(r, c);
        else DrawRectangleLinesEx(r, 1, kEdge);
    }
}
std::string placeName(const ProvinceMap& map, int pid) {
    const Province* p = map.getProvinceById(pid);
    return p && !p->name.empty() ? od::i18n::properName(p->name) : std::string(TextFormat(T("province %d"), pid));
}
void figure(odmon::Kind k, Rectangle r, bool on) {
    drawMonumentFigure(k, r, on ? Color{222, 214, 196, 255} : Color{108, 112, 122, 255},
                       on ? Color{122, 112, 92, 255} : Color{66, 70, 80, 255});
}
}  // namespace

// The panel's wide button: what it does, and what that costs at the far end.
bool Game::sheetAction(Rectangle r, const char* label, const std::string& price, bool enabled, bool primary, const char* why) {
    const Color accent = hexToColor(m_config.accent());
    const bool over = !m_paused && CheckCollisionPointRec(getMouse(), r), live = enabled && m_turnState == TURN_NORMAL, hov = live && over;
    const bool on = primary && live;
    DrawRectangleRec(r, on ? (hov ? mix(accent, WHITE, 0.2f) : accent) : hov ? Color{40, 49, 62, 255} : enabled ? kBand : kGround);
    DrawRectangleLinesEx(r, 1, on || hov ? accent : enabled ? kEdge : kRule);
    const Color ink = on ? inkOn(accent) : enabled ? kInk : kFaint;
    const int fs = 16;
    const float ty = r.y + (r.height - fs) / 2;
    if (price.empty()) {
        int lf = fs;
        const std::string t = odText::fitToWidth(label, (int)r.width - 16, lf, 10);
        DrawText(t.c_str(), (int)(r.x + (r.width - MeasureText(t.c_str(), lf)) / 2), (int)ty, lf, ink);
    } else {
        int pf = 14;
        const std::string p = odText::fitToWidth(price, (int)(r.width * 0.55f), pf, 10);
        right(p.c_str(), r.x + r.width - 12, ty + 1, pf, on ? ink : enabled ? kWarn : kFaint);
        fitted(label, r.x + 12, ty, r.width - 34 - MeasureText(p.c_str(), pf), fs, ink, 10);
    }
    if (over && !enabled && why && *why) m_uiHint = why;
    if (over && clickReleasedHere()) Audio::get().playSfx(live ? "click_heavy" : "deny");
    return hov && clickReleasedHere();
}

void Game::goToProvince(int pid) {
    if (pid <= 0 || !m_renderer) return;
    Audio::get().playSfx("select_province", 0.05f);
    m_renderer->setPaused(false);
    m_renderer->setSelectedProvince(pid);
    m_renderer->rebuildSelectionGlow();
    m_flyToLockTimer = 90;
    m_blockLeftPanTimer = 5;
    if (auto f = m_provinceCenters.find(pid); f != m_provinceCenters.end())
        m_renderer->flyTo(f->second.x, f->second.y, 2.5f, 3.0f);
}

// ─── The province panel: the air ────────────────────────────────────────────

void Game::drawAirProvince(Rectangle b, int pid) {
    const float x = b.x + 20, w = b.width - 40, gap = 8, bh = 38;
    const Color accent = hexToColor(m_config.accent()), bad = odPalette::of(odPalette::Role::Bad), good = odPalette::of(odPalette::Role::Good);
    const double cash = m_countries.getAll()[m_playerCountryId].treasury;
    const odair::Structure* here = airStructureAt(pid);
    auto pendingOf = [&](const char* type) -> const PendingUpgrade* {
        for (const PendingUpgrade& pu : m_pendingUpgrades)
            if (pu.provinceId == pid && pu.type == type) return &pu;
        return nullptr;
    };
    // One button per order type. The quote decides whether it is live and what
    // it costs, the same quote the multiplayer host checks an order against.
    auto offer = [&](const char* type, const char* label, Rectangle r, bool primary) {
        if (const PendingUpgrade* pu = pendingOf(type)) {
            sheetAction(r, TextFormat(T("Under way: %d turns left"), pu->turnsRemaining), "", false, false, nullptr);
            return;
        }
        float cost = 0;
        int next = 0, turns = 0;
        const bool quoted = upgradeQuote(pid, type, cost, next, turns, m_playerCountryId), poor = quoted && cash < cost;
        const std::string price = quoted ? std::string(turns == 1 ? TextFormat(T("$%.0f, 1 turn"), cost) : TextFormat(T("$%.0f, %d turns"), cost, turns)) : std::string();
        if (sheetAction(r, label, price, quoted && !poor, primary,
                        !quoted ? T("Not available: research it, or something else stands here.") : T("You cannot afford it.")))
            queueUpgrade(pid, type, m_playerCountryId);
    };
    float y = b.y + 16;

    if (!here) {
        fitted(T("No airfield or AA site here."), x, y, w, 20, WHITE, 12);
        y += 32;
        y += odText::drawWrapped(T("A province holds one: an airfield to fly from, or guns to shoot down what flies over."),
                                 (int)x, (int)y, (int)w, 15, kDim) + 22;
        auto choice = [&](const char* name, const char* what, const char* type, const char* label) {
            DrawRectangleRec({x, y, w, 2}, kEdge);
            DrawText(name, (int)x, (int)y + 16, 19, kInk);
            y += 44;
            y += odText::drawWrapped(what, (int)x, (int)y, (int)w, 15, kDim) + 12;
            offer(type, label, {x, y, w, bh}, false);
            y += bh + 26;
        };
        choice(T("Airfield"), T("Level 1 flies transports, level 2 fighters, level 3 bombers."), "airfield", T("Build airfield"));
        const odair::Structure first{odair::AA, 1, 0};
        const std::string stops = TextFormat(T("Stops %.0f%% of air strikes on provinces in its cover."), odair::aaInterceptChance(first) * 100);
        choice(T("AA site"), stops.c_str(), "aa", T("Build AA site"));
        return;
    }

    // ── What stands here ──
    const bool field = here->kind == odair::AIRFIELD, ok = odair::usable(*here);
    const int dmg = (int)std::lround(here->damage * 100);
    fitted(field ? T("Airfield") : T("AA site"), x, y, w - 70, 22, WHITE, 13);
    pips(x + w - 50, y + 5, here->level, odair::kMaxLevel, ok ? accent : bad);
    y += 34;
    fitted(ok ? T("In service") : T("Out of service until repaired"), x, y, w - (dmg > 0 ? 110 : 0), 15, ok ? good : bad, 10);
    if (dmg > 0) {
        right(TextFormat(T("Damage %d%%"), dmg), x + w, y, 15, ok ? kWarn : bad);
        DrawRectangleRec({x, y + 24, w, 6}, kTrack);
        DrawRectangleRec({x, y + 24, w * here->damage, 6}, ok ? kWarn : bad);
        y += 14;
    }
    y += 26;
    DrawRectangleRec({x, y, w, 1}, kEdge);

    // ── The buttons, from the bottom up ──
    float by = b.y + b.height - 16 - bh;
    const int based = field ? aircraftBasedAt(pid) : 0;
    if (field) {
        const bool canFly = based > 0 && ok;
        if (sheetAction({x, by, w, bh}, T("Fly mission"), "", canFly, true, T("No aircraft here, or the airfield is out of service.")))
            beginAirPlanning(pid);
        by -= bh + gap;
        const float half = (w - gap) / 2;
        if (sheetAction({x, by, half, bh}, T("Design"), "", true, false, nullptr)) openAirProductionFor(pid, 1);
        if (sheetAction({x + half + gap, by, half, bh}, T("Order"), "", true, false, nullptr)) openAirProductionFor(pid);
        by -= bh + gap;
    }
    if (dmg > 0) { offer("air_repair", T("Repair"), {x, by, w, bh}, !ok); by -= bh + gap; }
    const char* kind = odair::kindKey(here->kind);
    // The two refusals that are not about research say so themselves.
    if (here->level >= odair::kMaxLevel) sheetAction({x, by, w, bh}, T("Highest level"), "", false, false, nullptr);
    else if (dmg > 0 && !pendingOf(kind)) sheetAction({x, by, w, bh}, T("Repair it before upgrading"), "", false, false, nullptr);
    else offer(kind, T("Upgrade"), {x, by, w, bh}, false);
    const float floorY = by - 14;

    // ── What it is worth ──
    if (field) {
        y = sheetFact(T("Flies"), here->level >= 3 ? T("Transports, fighters, bombers") : here->level == 2 ? T("Transports, fighters") : T("Transports"), x, y, w);
    } else {
        y = sheetFact(T("Air strikes stopped"), TextFormat("%.0f%%", odair::aaInterceptChance(*here) * 100), x, y, w, ok ? kInk : bad);
        y = sheetFact(T("Provinces covered"), TextFormat("%d", (int)provincesWithin(pid, odair::aaReachSteps(here->level)).size()), x, y, w);
    }
    y = sheetFact(T("Upkeep"), TextFormat("%.1f", odair::upkeep(*here)), x, y, w);
    if (!field) return;

    // ── The aircraft, against the room for them ──
    const int ordered = aircraftOrderedFor(pid), room = std::max(1, odair::airfieldCapacity(here->level));
    if (y + 62 > floorY) {   // a short window: the number alone
        if (y + 34 <= floorY + 12) sheetFact(T("Aircraft"), TextFormat("%d / %d", based, room), x, y, w);
        return;
    }
    y += 14;
    DrawText(T("Aircraft"), (int)x, (int)y, 17, kInk);
    right(TextFormat("%d / %d", based, room), x + w, y, 17, WHITE);
    const Rectangle bar{x, y + 27, w, 8};
    DrawRectangleRec(bar, kTrack);
    const float a = std::min(1.0f, (float)based / room), o = std::min(1.0f - a, (float)ordered / room);
    DrawRectangleRec({x, bar.y, w * a, 8}, accent);
    DrawRectangleRec({x + w * a, bar.y, w * o, 8}, mix(kGround, accent, 0.45f));
    y += 44;
    auto line = [&](const std::string& name, int n, Color c) {
        if (y + 24 > floorY) return;
        fitted(name, x, y + 4, w - 60, 15, c, 10);
        right(TextFormat("%d", n), x + w, y + 4, 15, c);
        y += 24;
    };
    if (ordered) line(T("On order"), ordered, kDim);
    if (auto it = m_provinceAircraft.find(pid); it != m_provinceAircraft.end())
        for (const odair::Squadron& s : it->second)
            if (s.countryId == m_playerCountryId && s.count > 0)
                if (const odair::Design* d = airDesign(s.countryId, s.designId)) line(d->name, s.count, kInk);
}

// ─── The province panel: its monument ───────────────────────────────────────

// Gives the order, or takes it back. True when the map is to pick the place.
bool Game::monumentMoveButton(Rectangle r, const odmon::Holding& h) {
    if (const MonumentMove* m = monumentMoveFrom(h.provinceId)) {
        if (sheetAction(r, T("Cancel the move"), TextFormat("+$%.0f", m->paid), true, false, nullptr)) {
            cancelMonumentMove(m_playerCountryId, h.provinceId);
            trackChange();
        }
        return false;
    }
    if (m_monumentMovePick == h.provinceId) {
        if (sheetAction(r, T("Choose a province on the map"), "", true, true, nullptr)) { m_monumentMovePick = 0; m_blockLeftPanTimer = 2; }
        return false;
    }
    const float cost = odmon::moveCost(h.kind, h.level);
    if (!sheetAction(r, T("Move"), TextFormat("$%.0f", cost), m_countries.getAll()[m_playerCountryId].treasury >= cost, false, T("You cannot afford it."))) return false;
    m_monumentMovePick = h.provinceId;
    return true;
}

// What it gives now, or would if it were on.
std::string Game::monumentWorthText(const odmon::Holding& h) const {
    if (h.kind == odmon::Kind::MissileSilo) return TextFormat(T("%.0f km"), odmon::siloRangeKm(h.level));
    long long all = 0;
    auto popOf = [&](int pid) { return pid > 0 && (size_t)pid < m_provincePopArray.size() ? (long long)m_provincePopArray[pid] : 0LL; };
    const int cid = monumentOwnerOf(h.provinceId);
    for (int pid : provincesOf(cid)) all += popOf(pid);
    auto worth = [&](const odmon::Holding& m) { return odmon::scaledEffect(m.kind, all > 0 ? (float)((double)popOf(m.provinceId) / all) : 0.0f, m.level); };
    // The second of a kind gives half, the third a third: see rebuildMonumentEffects.
    int rank = 1;
    for (const odmon::Holding& m : monumentsOf(cid)) {
        if (m.kind != h.kind || !m.active || m.provinceId == h.provinceId) continue;
        const float a = worth(m), b = worth(h);
        rank += a > b || (a == b && m.provinceId < h.provinceId);
    }
    return TextFormat("+%.0f%%", worth(h) / rank * 100);
}

void Game::drawMonumentProvince(Rectangle b, int pid) {
    const float x = b.x + 20, w = b.width - 40, gap = 8, bh = 38;
    const Color accent = hexToColor(m_config.accent()), bad = odPalette::of(odPalette::Role::Bad), good = odPalette::of(odPalette::Role::Good);
    const int me = m_playerCountryId;
    const double cash = m_countries.getAll()[me].treasury;
    float y = b.y + 16;

    if (const auto it = m_monuments.find(pid); it != m_monuments.end()) {
        const odmon::Holding h = it->second;       // the buttons below can erase it
        const odmon::Spec& sp = odmon::spec(h.kind);
        figure(h.kind, {x, y, 64, 64}, h.active);
        fitted(T(odmon::kindName(h.kind)), x + 80, y, w - 80, 20, WHITE, 12);
        pips(x + 80, y + 28, h.level, sp.maxLevel, h.active ? accent : kFaint);
        fitted(h.active ? T("Switched on") : T("Switched off: it costs nothing and does nothing"), x + 80, y + 50, w - 80, 14, h.active ? good : kWarn, 9);
        y += 80;
        y += odText::drawWrapped(T(odmon::kindBlurb(h.kind)), (int)x, (int)y, (int)w, 15, kDim) + 12;
        DrawRectangleRec({x, y, w, 1}, kEdge);
        const MonumentMove* going = monumentMoveFrom(pid);
        const float floorY = b.y + b.height - 16 - (sp.movable ? 4 * bh + 3 * gap : 3 * bh + 2 * gap) - 4;
        auto row = [&](const char* name, const std::string& v) { if (y + 35 <= floorY) y = sheetFact(name, v, x, y, w, h.active ? kInk : kDim); };
        if (going) row(T("Moving to"), placeName(m_provinces, going->to));
        row(h.kind == odmon::Kind::MissileSilo ? T("Range") : T("Strength"), monumentWorthText(h));
        row(T("Running cost"), TextFormat("%.0f", odmon::runCost(h.kind, h.level)));
        const int reach = odmon::radius(h.kind, h.level);
        if (h.kind != odmon::Kind::MissileSilo && reach > 0) row(T("Reach"), reach == 1 ? std::string(T("the provinces beside it")) : std::string(TextFormat(T("%d provinces away"), reach)));

        float by = b.y + b.height - 16 - bh;
        if (sheetAction({x, by, w, bh}, T("Dismantle"), TextFormat("$%.0f", odmon::kDismantleCost), cash >= odmon::kDismantleCost, false, T("You cannot afford it.")))
            dismantleMonument(me, pid);
        by -= bh + gap;
        if (sp.movable) { monumentMoveButton({x, by, w, bh}, h); by -= bh + gap; }
        const std::string slot = h.active ? std::string() : std::string(TextFormat(T("%.0f a turn"), monumentSwitchOnCost(me, h.kind, h.level)));
        if (sheetAction({x, by, w, bh}, h.active ? T("Switch off") : T("Switch on"), slot, true, !h.active, nullptr)) setMonumentActive(me, pid, !h.active);
        by -= bh + gap;
        const bool topped = h.level >= sp.maxLevel;
        const float up = topped ? 0 : odmon::levelCost(h.kind, h.level);
        if (sheetAction({x, by, w, bh}, topped ? T("Highest level") : T("Upgrade"),
                        topped ? std::string() : std::string(TextFormat(T("$%.0f, +%.0f a turn"), up, odmon::runCost(h.kind, h.level + 1) - odmon::runCost(h.kind, h.level))),
                        !topped && cash >= up, false, topped ? nullptr : T("You cannot afford it.")))
            upgradeMonument(me, pid);
        return;
    }

    // ── Nothing here yet: everything researched, and why not ──
    fitted(T("No monument here."), x, y, w, 20, WHITE, 12);
    for (const MonumentMove& m : m_pendingMonumentMoves)
        if (m.to == pid && m.countryId == me)
            if (auto it = m_monuments.find(m.from); it != m_monuments.end()) {
                y += 28;
                y += odText::drawWrapped(TextFormat(T("%s arrives when the turn is processed."), T(odmon::kindName(it->second.kind))), (int)x, (int)y, (int)w, 15, accent);
                return;
            }
    const int on = monumentSlotsUsed(me);
    y += 30;
    y += odText::drawWrapped(TextFormat(T("Monuments switched on: %d. Each is priced to build, then to run a turn."), on), (int)x, (int)y, (int)w, 14, kDim) + 12;
    std::vector<int> kinds;
    for (int i = 0; i < odmon::kKindCount; ++i)
        if (hasResearched(odmon::unlockNode((odmon::Kind)i), me)) kinds.push_back(i);
    DrawRectangleRec({x, y, w, 2}, kEdge);
    y += 2;
    if (kinds.empty()) {
        odText::drawWrapped(T("Research one in the Monuments tree first."), (int)x, (int)y + 16, (int)w, 16, kWarn);
        return;
    }
    const float rowH = 60;
    const Rectangle list{b.x, y, b.width - 4, b.y + b.height - y - 8};
    sheetScroll(list, kinds.size() * rowH, m_monumentListScroll);
    BeginScissorMode((int)list.x, (int)list.y, (int)list.width, (int)list.height);
    int build = -1;
    for (size_t i = 0; i < kinds.size(); ++i) {
        const odmon::Kind k = (odmon::Kind)kinds[i];
        const Rectangle r{list.x, y + i * rowH - m_monumentListScroll, list.width - 8, rowH};
        if (r.y + rowH < list.y || r.y > list.y + list.height) continue;
        std::string why;
        const bool can = canBuildMonument(me, pid, kinds[i], why) && m_turnState == TURN_NORMAL;
        const bool hov = !m_paused && CheckCollisionPointRec(getMouse(), list) && CheckCollisionPointRec(getMouse(), r);
        if (hov && can) DrawRectangleRec(r, kBand);
        figure(k, {x, r.y + 10, 38, 38}, can);
        fitted(T(odmon::kindName(k)), x + 52, r.y + 10, w - 52, 17, can ? kInk : kFaint, 11);
        if (can || why.empty())
            fitted(TextFormat(T("$%.0f, then %.0f a turn"), odmon::levelCost(k, 0), monumentSwitchOnCost(me, k, 1)), x + 52, r.y + 33, w - 52, 14, kWarn, 10);
        else fitted(T(why.c_str()), x + 52, r.y + 33, w - 52, 14, bad, 10);
        DrawRectangleRec({x, r.y + rowH - 1, w, 1}, kRule);
        if (hov) m_uiHint = T(odmon::kindBlurb(k));
        if (hov && clickReleasedHere()) {
            if (can) build = kinds[i];
            else Audio::get().playSfx("deny");
        }
    }
    EndScissorMode();
    if (build >= 0 && buildMonument(me, pid, build)) { achNote("monuments_built"); Audio::get().playSfx("click_heavy"); }
}

// ─── The Monuments screen ───────────────────────────────────────────────────

void Game::closeMonuments() {
    m_inMonuments = false;
    m_activeSidebarTab = 0;
    if (m_renderer) m_renderer->setPaused(false);
}

void Game::drawMonumentsSheet() {
    const GameSheet s = drawGameSheet("Monuments", {T("Built"), T("All kinds")}, m_monumentTab);
    if (s.closed) { Audio::get().playSfx("back"); closeMonuments(); return; }
    if (s.tab >= 0) { m_monumentTab = s.tab; m_sheetScroll[0] = 0; return; }
    const int me = m_playerCountryId;
    const Country* country = m_countries.getCountry(me);
    if (!country) return;
    const double cash = country->treasury;
    const std::vector<odmon::Holding> rows = odmon::chargeOrder(monumentsOf(me));   // cheapest slot first
    const int on = odmon::activeCount(rows);
    const Color accent = hexToColor(m_config.accent()), bad = odPalette::of(odPalette::Role::Bad), good = odPalette::of(odPalette::Role::Good);
    const Vector2 mouse = getMouse();
    const bool click = !m_paused && clickReleasedHere();

    // ── The bill, along the foot: it is what the switches are about ──
    const float w = s.content.x * 2 + s.content.width, footH = 80, fy = m_screenH - footH;
    DrawRectangleRec({0, fy, w, footH}, kBand);
    DrawRectangleRec({0, fy, w, 2}, kEdge);
    const char* go = T("Build on the map");
    const float gw = std::clamp(MeasureText(go, 19) + 48.0f, 190.0f, 320.0f);
    if (sheetButton({w - 40 - gw, fy + 17, gw, 46}, go, true, rows.empty(), 19)) {
        closeMonuments();
        m_activeViewTab = 9;
        Audio::get().playSfx("tab_switch");
        return;
    }
    float fx = 40;
    auto total = [&](const char* name, const std::string& v, Color c) {
        const float tw = std::max(MeasureText(name, 14), MeasureText(v.c_str(), 21)) + 44.0f;
        if (fx + tw > w - 60 - gw) return;
        DrawText(name, (int)fx, (int)fy + 16, 14, kDim);
        DrawText(v.c_str(), (int)fx, (int)fy + 37, 21, c);
        fx += tw;
    };
    total(T("Switched on"), TextFormat("%d / %d", on, (int)rows.size()), kInk);
    total(T("Cost a turn"), TextFormat("%.0f", odmon::upkeep(rows)), on ? kWarn : kInk);
    total(T("The next slot adds"), TextFormat("+%.0f", odmon::slotSurcharge(on + 1)), kInk);
    const Rectangle c{s.content.x, s.content.y, s.content.width, fy - 24 - s.content.y};

    // ── Every kind there is ──
    if (m_monumentTab == 1) {
        const int cols = c.width >= 1300 ? 4 : 3, n = odmon::kKindCount, lines = (n + cols - 1) / cols;
        const float cw = (c.width - 14 - (cols - 1) * 32) / cols, ch = std::max(176.0f, c.height / lines);
        sheetScroll(c, lines * ch, m_sheetScroll[0]);
        BeginScissorMode((int)c.x, (int)c.y, (int)c.width, (int)c.height);
        for (int i = 0; i < n; ++i) {
            const odmon::Kind k = (odmon::Kind)i;
            const float x = c.x + (i % cols) * (cw + 32), y = c.y + (i / cols) * ch - m_sheetScroll[0];
            if (y + ch < c.y || y > c.y + c.height) continue;
            const bool known = hasResearched(odmon::unlockNode(k), me);
            int have = 0;
            for (const odmon::Holding& h : rows) have += h.kind == k;
            DrawRectangleRec({x, y, cw, 2}, known ? accent : kEdge);
            figure(k, {x, y + 18, 60, 60}, known);
            fitted(T(odmon::kindName(k)), x + 76, y + 18, cw - 76, 19, known ? WHITE : kDim, 11);
            fitted(known ? std::string(TextFormat(T("$%.0f, then %.0f a turn"), odmon::levelCost(k, 0), odmon::runCost(k, 1))) : std::string(T("Not researched")),
                   x + 76, y + 44, cw - 76, 15, known ? kWarn : kFaint, 10);
            if (have) fitted(TextFormat(T("%d built"), have), x + 76, y + 64, cw - 76, 14, good, 10);
            odText::drawWrapped(T(odmon::kindBlurb(k)), (int)x, (int)y + 92, (int)cw, 15, known ? kInk : kFaint);
        }
        EndScissorMode();
        return;
    }

    if (rows.empty()) {
        DrawText(T("You have not built one yet."), (int)c.x, (int)c.y, 24, WHITE);
        odText::drawWrapped(T("Select a province you own and use the Monuments tab in its panel."), (int)c.x, (int)c.y + 40, (int)std::min(c.width, 700.0f), 17, kDim);
        return;
    }

    // ── What you have, in the order the slots are charged ──
    auto cur = std::find_if(rows.begin(), rows.end(), [&](const odmon::Holding& h) { return h.provinceId == m_monumentSel; });
    if (cur == rows.end()) { cur = rows.begin(); m_monumentSel = cur->provinceId; }
    const float gutter = 64, rw = std::floor(c.width * 0.31f), lw = c.width - rw - gutter, rx = c.x + lw + gutter;
    DrawRectangleRec({rx - gutter / 2, c.y, 1, c.height}, kRule);
    const float xs = c.x + lw * 0.60f, xc = c.x + lw * 0.79f, tgw = 70, right0 = c.x + lw - 14;
    DrawText(T("Monument"), (int)c.x + 66, (int)c.y + 4, 14, kDim);
    right(T("Strength"), xs, c.y + 4, 14, kDim);
    right(T("Cost a turn"), xc, c.y + 4, 14, kDim);
    DrawRectangleRec({c.x, c.y + 28, lw, 2}, kEdge);
    const float rowH = 62;
    const Rectangle list{c.x, c.y + 30, lw, c.height - 30};
    sheetScroll(list, rows.size() * rowH, m_sheetScroll[0]);
    int flip = 0, slot = 0;
    BeginScissorMode((int)list.x, (int)list.y, (int)list.width, (int)list.height);
    for (size_t i = 0; i < rows.size(); ++i) {
        const odmon::Holding& h = rows[i];
        if (h.active) ++slot;
        const Rectangle r{c.x, list.y + i * rowH - m_sheetScroll[0], lw - 14, rowH};
        if (r.y + rowH < list.y || r.y > list.y + list.height) continue;
        const bool sel = h.provinceId == m_monumentSel, hov = !m_paused && CheckCollisionPointRec(mouse, list) && CheckCollisionPointRec(mouse, r);
        if (sel || hov) DrawRectangleRec(r, sel ? Color{38, 47, 60, 255} : kBand);
        if (sel) DrawRectangleLinesEx(r, 1, accent);
        else DrawRectangleRec({c.x, r.y + rowH - 1, r.width, 1}, kRule);
        figure(h.kind, {c.x + 12, r.y + 11, 40, 40}, h.active);
        const Province* p = m_provinces.getProvinceById(h.provinceId);
        const float nw = lw * 0.47f - 66;
        fitted(T(odmon::kindName(h.kind)), c.x + 66, r.y + 11, nw, 18, h.active ? kInk : kFaint, 11);
        fitted(p && !p->name.empty() ? od::i18n::properName(p->name) : std::string(TextFormat(T("province %d"), h.provinceId)), c.x + 66, r.y + 35, nw - 70, 14, kDim, 10);
        pips(c.x + 66 + nw - 50, r.y + 35, h.level, odmon::spec(h.kind).maxLevel, h.active ? accent : kFaint);
        right(monumentWorthText(h).c_str(), xs, r.y + 21, 18, h.active ? WHITE : kFaint);
        if (h.active) {
            const float run = odmon::runCost(h.kind, h.level), extra = odmon::slotSurcharge(slot);
            right(TextFormat("%.0f", run + extra), xc, r.y + (extra > 0 ? 11 : 21), 18, kWarn);
            if (extra > 0) right(TextFormat(T("slot +%.0f"), extra), xc, r.y + 35, 14, kDim);
        } else right("0", xc, r.y + 21, 18, kFaint);
        const Rectangle tg{right0 - tgw - 10, r.y + 15, tgw, 32};
        if (sheetButton(tg, h.active ? T("On") : T("Off"), true, h.active, 16, &list)) flip = h.provinceId;
        else if (hov && click && !sel) { m_monumentSel = h.provinceId; Audio::get().playSfx("click_light"); }
    }
    EndScissorMode();

    // ── The chosen one ──
    const odmon::Holding h = *cur;
    const odmon::Spec& sp = odmon::spec(h.kind);
    const bool tight = c.height < 460;
    const float fig = tight ? 72 : 110;
    figure(h.kind, {rx, c.y, fig, fig}, h.active);
    const float tx = rx + fig + 20, tw = rw - fig - 20;
    fitted(T(odmon::kindName(h.kind)), tx, c.y + 2, tw, 22, WHITE, 12);
    const Province* p = m_provinces.getProvinceById(h.provinceId);
    fitted(p && !p->name.empty() ? od::i18n::properName(p->name) : std::string(TextFormat(T("province %d"), h.provinceId)), tx, c.y + 31, tw, 16, kDim, 10);
    pips(tx, c.y + 56, h.level, sp.maxLevel, h.active ? accent : kFaint);
    float y = c.y + fig + 18;
    y += odText::drawWrapped(T(odmon::kindBlurb(h.kind)), (int)rx, (int)y, (int)rw, 16, kInk) + 14;
    const float bh = 42, gap = 8;
    float by = c.y + c.height - bh;
    const float floorY = by - (sp.movable ? 3 : 2) * (bh + gap) - 8;
    const MonumentMove* going = monumentMoveFrom(h.provinceId);
    DrawRectangleRec({rx, y, rw, 1}, kEdge);
    auto row = [&](const char* name, const std::string& v) { if (y + 36 <= floorY) y = sheetFact(name, v, rx, y, rw); };
    if (going) row(T("Moving to"), placeName(m_provinces, going->to));
    row(h.kind == odmon::Kind::MissileSilo ? T("Range") : T("Strength"), monumentWorthText(h));
    if (const int reach = odmon::radius(h.kind, h.level); h.kind != odmon::Kind::MissileSilo && reach > 0) row(T("Reach"), reach == 1 ? std::string(T("the provinces beside it")) : std::string(TextFormat(T("%d provinces away"), reach)));
    row(T("Running cost"), TextFormat("%.0f", odmon::runCost(h.kind, h.level)));
    if (!h.active) row(T("Cost if switched on"), TextFormat("%.0f", monumentSwitchOnCost(me, h.kind, h.level)));

    if (sheetAction({rx, by, rw, bh}, T("Dismantle"), TextFormat("$%.0f", odmon::kDismantleCost), cash >= odmon::kDismantleCost, false, T("You cannot afford it."))) {
        dismantleMonument(me, h.provinceId);
        return;
    }
    by -= bh + gap;
    if (sheetAction({rx, by, rw, bh}, T("Show on the map"), "", true, false, nullptr)) {
        closeMonuments();
        m_activeViewTab = 9;
        goToProvince(h.provinceId);
        return;
    }
    by -= bh + gap;
    if (sp.movable) {
        if (monumentMoveButton({rx, by, rw, bh}, h)) {   // the map has to be seen to pick on it
            closeMonuments();
            m_activeViewTab = 9;
            goToProvince(h.provinceId);
            return;
        }
        by -= bh + gap;
    }
    const bool topped = h.level >= sp.maxLevel;
    const float up = topped ? 0 : odmon::levelCost(h.kind, h.level);
    if (sheetAction({rx, by, rw, bh}, topped ? T("Highest level") : T("Upgrade"),
                    topped ? std::string() : std::string(TextFormat(T("$%.0f, +%.0f a turn"), up, odmon::runCost(h.kind, h.level + 1) - odmon::runCost(h.kind, h.level))),
                    !topped && cash >= up, false, topped ? nullptr : T("You cannot afford it.")))
        upgradeMonument(me, h.provinceId);
    if (flip) {
        setMonumentActive(me, flip, !monumentActiveAt(flip));
        Audio::get().playSfx(monumentActiveAt(flip) ? "toggle_on" : "toggle_off");
    }
}

// ─── Moving one: the map picks where ────────────────────────────────────────

void Game::updateMonumentMovePick() {
    if (m_monumentMovePick <= 0) return;
    if (m_activeViewTab != 9 || m_turnState != TURN_NORMAL || monumentOwnerOf(m_monumentMovePick) != m_playerCountryId ||
        !m_monuments.count(m_monumentMovePick)) {
        m_monumentMovePick = 0;
        m_blockLeftPanTimer = 2;
        return;
    }
    m_renderer->setBlockLeftPan(true);
    const Vector2 mp = getMouse();
    const bool onPanel = mp.x < 360 && mp.y >= 68 && mp.y < leftPanelBottom();
    if (!IsMouseButtonPressed(MOUSE_BUTTON_LEFT) || onPanel) return;
    int px = 0, py = 0;
    m_renderer->screenToPixel(mp.x, mp.y, px, py);
    const Province* p = m_provinces.getProvince(px, py);
    if (!p || p->id <= 0) return;
    const std::string why = monumentMoveProblem(m_playerCountryId, m_monumentMovePick, p->id);
    if (!why.empty()) {
        addNotification(T(why.c_str()), Color{220, 170, 90, 255}, 4.0f);
        Audio::get().playSfx("deny");
        return;
    }
    orderMonumentMove(m_playerCountryId, m_monumentMovePick, p->id);
    Audio::get().playSfx("confirm");
    trackChange();
    m_monumentMovePick = 0;
    m_blockLeftPanTimer = 2;
}

void Game::drawMonumentMoves(const std::function<Vector2(Vector2)>& worldToScreen) {
    const Color accent = hexToColor(m_config.accent()), bad = odPalette::of(odPalette::Role::Bad);
    auto arrow = [&](int from, Vector2 to, Color c) {
        const auto f = m_provinceCenters.find(from);
        if (f == m_provinceCenters.end()) return;
        const Vector2 a = worldToScreen(f->second);
        if (a.x < -50000 || to.x < -50000) return;
        const float dx = to.x - a.x, dy = to.y - a.y, len = std::sqrt(dx * dx + dy * dy);
        if (len < 12) return;
        const float ux = dx / len, uy = dy / len;
        const Vector2 neck{to.x - ux * 16, to.y - uy * 16};
        DrawLineEx(a, neck, 7, Color{0, 0, 0, 140});
        DrawLineEx(a, neck, 4, c);
        DrawTriangle({neck.x - uy * 9, neck.y + ux * 9}, to, {neck.x + uy * 9, neck.y - ux * 9}, c);
        DrawTriangle({neck.x + uy * 9, neck.y - ux * 9}, to, {neck.x - uy * 9, neck.y + ux * 9}, c);
    };
    for (const MonumentMove& m : m_pendingMonumentMoves)
        if (m.countryId == m_playerCountryId && m.from != m_monumentMovePick)
            if (auto t = m_provinceCenters.find(m.to); t != m_provinceCenters.end()) arrow(m.from, worldToScreen(t->second), accent);
    if (m_monumentMovePick <= 0) return;

    const Vector2 mp = getMouse();
    int px = 0, py = 0;
    m_renderer->screenToPixel(mp.x, mp.y, px, py);
    const Province* p = m_provinces.getProvince(px, py);
    const std::string why = p && p->id > 0 ? monumentMoveProblem(m_playerCountryId, m_monumentMovePick, p->id) : std::string();
    if (p && p->id > 0) arrow(m_monumentMovePick, mp, why.empty() ? accent : bad);
    const char* say = why.empty() ? T("Click one of your provinces to move it there. Esc to cancel.") : T(why.c_str());
    const int tw = MeasureText(say, 18);
    const Rectangle r{(m_screenW - tw) / 2.0f - 20, 84, tw + 40.0f, 42};
    DrawRectangleRec(r, kGround);
    DrawRectangleLinesEx(r, 2, why.empty() ? accent : bad);
    DrawText(say, (int)r.x + 20, (int)r.y + 12, 18, kInk);
}
