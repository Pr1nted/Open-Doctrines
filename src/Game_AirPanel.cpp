// The Army screen's two air pages: the aircraft designer and production.
//
// ── THE DESIGNER SHOWS ROLE FIT FIRST-CLASS ──
//
// The plan calls the role-fit readout "the point of the whole mechanic": a
// design is a set of trade-offs, and the five bars are where the trade-off is
// visible. So every part change redraws them at once, from odair::designStats
// -- the same function the production queue prices from and the missions of
// Phase 4 will fly from. Nothing on this screen has its own arithmetic.
//
// ── PRODUCTION IS ONE LIST ──
//
// Asked for fast: one destination, one quantity, and an Order button on every
// design, plus "same again". No dialog per order.

#include "Game.h"

#include "AirMissions.h"

#include "GameInternals.h"
#include "i18n/Text.h"

#include <algorithm>
#include <cmath>
#include <map>

namespace {

const Color kDim{150, 158, 175, 255};
const Color kBody{215, 215, 228, 255};
const Color kBad{230, 130, 110, 255};
const Color kGood{140, 220, 160, 255};

}  // namespace

// A small button that answers whether it was clicked. Disabled buttons draw
// grey and never answer. `clipTop` keeps a button scrolled up under the
// panel header from catching the click meant for the header.
static bool airButton(Rectangle r, const char* label, bool enabled, Vector2 mouse, bool click,
                      int clipTop, Color accent, int fs = 15) {
    const bool hov = enabled && mouse.y >= clipTop && CheckCollisionPointRec(mouse, r);
    const Color bg = !enabled ? Color{40, 40, 48, 200} : hov ? Color{70, 70, 95, 230} : Color{50, 50, 68, 220};
    DrawRectangleRounded(r, 0.25f, 6, bg);
    DrawRectangleRoundedLines(r, 0.25f, 6, enabled ? (hov ? accent : Color{110, 110, 130, 220}) : Color{70, 70, 80, 200});
    const int tw = MeasureText(label, fs);
    DrawText(label, (int)(r.x + (r.width - tw) / 2), (int)(r.y + (r.height - fs) / 2), fs,
             enabled ? RAYWHITE : Color{110, 110, 120, 255});
    return hov && click;
}

// The parts this country can put in each slot, in catalogue order. False when
// there are not enough to build anything that flies.
bool Game::airPartsAvailable(std::vector<const odair::Part*> (&avail)[odair::P_KIND_COUNT]) const {
    for (const odair::Part& p : odair::kParts)
        if (airResearchHas(m_playerCountryId, p.research)) avail[p.kind].push_back(&p);
    return !avail[odair::P_BODY].empty() && !avail[odair::P_ENGINE].empty() && !avail[odair::P_TANK].empty();
}

// A fresh draft: the best interceptor the parts allow, so the page opens on a
// working aircraft rather than five empty pickers.
void Game::ensureAirDraft(const std::vector<const odair::Part*> (&avail)[odair::P_KIND_COUNT]) {
    if (!m_airDraft.body.empty()) return;
    auto has = [&](const std::string& r) { return airResearchHas(m_playerCountryId, r); };
    odair::Design d;
    if (!odair::autoDesign(odair::R_INTERCEPT, has, d) && !odair::autoDesign(odair::R_PARADROP, has, d)) {
        d.body = avail[odair::P_BODY][0]->id;
        d.engine = avail[odair::P_ENGINE][0]->id;
        d.tank = avail[odair::P_TANK][0]->id;
    }
    m_airDraft = d;
    m_airDraftFrom = 0;
}

// The best design for a role out of the parts this country has. Every
// combination is tried, which is far too much to do five times a frame, so the
// answers are kept until the parts change.
const odair::Design* Game::airSuggestion(int role) {
    std::string parts = std::to_string(m_playerCountryId);
    for (const odair::Part& p : odair::kParts)
        parts += airResearchHas(m_playerCountryId, p.research) ? '1' : '0';
    if (parts != m_airSuggestParts) {
        m_airSuggestParts = parts;
        auto has = [&](const std::string& r) { return airResearchHas(m_playerCountryId, r); };
        for (int r = 0; r < odair::R_COUNT; ++r) {
            m_airSuggest[r] = odair::Design{};
            m_airSuggestOk[r] = odair::autoDesign((odair::Role)r, has, m_airSuggest[r]);
        }
    }
    return m_airSuggestOk[role] ? &m_airSuggest[role] : nullptr;
}

void Game::suggestAirDraft(int role, odair::Design d) {
    int next = 1;
    if (auto it = m_countryAirDesigns.find(m_playerCountryId); it != m_countryAirDesigns.end())
        for (const odair::Design& e : it->second) next = std::max(next, e.id + 1);
    d.name = std::string(odair::roleNoun((odair::Role)role)) + " " + std::to_string(next);
    m_airDraft = d;
    m_airDraftFrom = 0;
    m_airDesignMsg.clear();
    Audio::get().playSfx("tab_switch");
}

void Game::saveAirDraft(bool asNew) {
    const int cid = m_playerCountryId;
    odair::Design d = m_airDraft;
    if (!asNew) {
        d.id = m_airDraftFrom;
        const std::string err = saveAirDesign(cid, d);
        m_airDesignMsg = err.empty() ? std::string(T("Saved.")) : std::string(T(err.c_str()));
        if (err.empty()) achNote("air_designs_saved");
        return;
    }
    d.id = 0;
    if (m_airDraftFrom > 0 && d.name == (airDesign(cid, m_airDraftFrom) ? airDesign(cid, m_airDraftFrom)->name : ""))
        d.name.clear();   // a copy gets its own name, not its parent's
    int id = 0;
    const std::string err = saveAirDesign(cid, d, &id);
    if (!err.empty()) { m_airDesignMsg = T(err.c_str()); return; }
    m_airDraftFrom = id;
    if (const odair::Design* nd = airDesign(cid, id)) m_airDraft = *nd;
    m_airDesignMsg = T("Saved.");
    achNote("air_designs_saved");
    Audio::get().playSfx("confirm");
}

void Game::deleteAirDraft() {
    if (!deleteAirDesign(m_playerCountryId, m_airDraftFrom)) return;
    m_airDraft = odair::Design{};
    m_airDraftFrom = 0;
    m_airDesignMsg = T("Deleted.");
}

int Game::drawAirDesignPage(int x0, int y, int panelW, int clipTop) {
    const int cid = m_playerCountryId;
    const Color accent = hexToColor(m_config.accent());
    const Vector2 mouse = getMouse();
    const bool click = IsMouseButtonReleased(MOUSE_BUTTON_LEFT);
    auto has = [&](const std::string& r) { return airResearchHas(cid, r); };

    std::vector<const odair::Part*> avail[odair::P_KIND_COUNT];
    const bool canDesign = airPartsAvailable(avail);
    if (!canDesign) {
        DrawText(T("To design an aircraft, research an airframe, an engine and a fuel tank."), x0, y, 16, kBody);
        y += 22;
        DrawText(T("They are in Research, under the Air tab, after Airfield I in Buildings."), x0, y, 15, kDim);
        return y + 30;
    }

    ensureAirDraft(avail);

    // ═══ LEFT: SAVED DESIGNS ════════════════════════════════════════════════
    const int listW = 240;
    int ly = y;
    DrawText(T("Your designs"), x0, ly, 18, RAYWHITE);
    ly += 26;
    if (airButton({(float)x0, (float)ly, (float)listW - 10, 26}, T("New design"), true, mouse, click, clipTop, accent)) {
        m_airDraft = odair::Design{};
        m_airDraftFrom = 0;
        m_airDesignMsg.clear();
        Audio::get().playSfx("tab_switch");
    }
    ly += 34;
    const auto dit = m_countryAirDesigns.find(cid);
    if (dit == m_countryAirDesigns.end() || dit->second.empty()) {
        DrawText(T("None saved yet."), x0 + 4, ly, 14, kDim);
        ly += 20;
    } else {
        for (const odair::Design& d : dit->second) {
            const Rectangle r{(float)x0, (float)ly, (float)listW - 10, 24};
            const bool sel = d.id == m_airDraftFrom;
            const bool hov = mouse.y >= clipTop && CheckCollisionPointRec(mouse, r);
            if (sel || hov) DrawRectangleRounded(r, 0.2f, 6, sel ? Color{60, 60, 85, 220} : Color{45, 45, 60, 200});
            const odair::Stats s = odair::designStats(d);
            DrawText(d.name.c_str(), x0 + 6, ly + 4, 15, sel ? accent : kBody);
            const char* cls = T(odair::className(s.cls));
            DrawText(cls, x0 + listW - 18 - MeasureText(cls, 13), ly + 6, 13, kDim);
            if (hov && click) {
                m_airDraft = d;
                m_airDraftFrom = d.id;
                m_airDesignMsg.clear();
            }
            ly += 26;
        }
    }
    ly += 14;
    DrawText(T("Suggest the best design for:"), x0, ly, 14, kDim);
    ly += 20;
    for (int r = 0; r < odair::R_COUNT; ++r) {
        const odair::Design* best = airSuggestion(r);
        const bool can = best != nullptr;
        if (airButton({(float)x0, (float)ly, (float)listW - 10, 24}, T(odair::roleName((odair::Role)r)), can, mouse,
                      click, clipTop, accent, 14)) {
            suggestAirDraft(r, *best);
        }
        ly += 28;
    }

    // ═══ RIGHT: THE DRAFT ═══════════════════════════════════════════════════
    const int ex = x0 + listW + 10;
    const int ew = panelW - listW - 10;
    int ey = y;
    odair::Design& D = m_airDraft;
    const std::string title = D.name.empty() ? std::string(T("Unsaved design")) : D.name;
    DrawText(title.c_str(), ex, ey, 20, accent);
    ey += 30;

    // One picker row: "Label   <  part name  >". Arrows cycle through what is
    // researched; a part that is in the draft but not researched (a design
    // loaded from before a capture, say) is shown in red and stays until
    // changed.
    const odair::Part* body = odair::findPart(D.body);
    auto picker = [&](const char* label, odair::PartKind kind, std::string& slot, bool allowEmpty) {
        DrawText(label, ex, ey + 4, 15, kBody);
        std::vector<std::string> opts;
        if (allowEmpty) opts.push_back("");
        for (const odair::Part* p : avail[kind]) opts.push_back(p->id);
        int at = -1;
        for (int i = 0; i < (int)opts.size(); ++i) if (opts[(size_t)i] == slot) at = i;
        const int bx = ex + 130, bw = std::min(330, ew - 140);
        const Rectangle lb{(float)bx, (float)ey, 26, 24}, rb{(float)(bx + bw - 26), (float)ey, 26, 24};
        const bool can = opts.size() > 1 || at < 0;
        auto step = [&](int dir) {
            if (opts.empty()) return;
            const int n = (int)opts.size();
            at = at < 0 ? 0 : ((at + dir) % n + n) % n;
            slot = opts[(size_t)at];
            m_airDesignMsg.clear();
        };
        if (airButton(lb, "<", can, mouse, click, clipTop, accent)) step(-1);
        if (airButton(rb, ">", can, mouse, click, clipTop, accent)) step(+1);
        const odair::Part* p = slot.empty() ? nullptr : odair::findPart(slot);
        const char* nm = p ? T(p->name) : T("Empty");
        const bool researched = !p || has(p->research);
        const int tw = MeasureText(nm, 15);
        DrawText(nm, bx + (bw - tw) / 2, ey + 4, 15, researched ? (p ? RAYWHITE : kDim) : kBad);
        ey += 30;
    };
    picker(T("Airframe"), odair::P_BODY, D.body, false);
    body = odair::findPart(D.body);
    {
        std::string engLabel = T("Engine");
        if (body && body->kind == odair::P_BODY && body->engines > 1)
            engLabel = TextFormat(T("Engines (x%d)"), body->engines);
        picker(engLabel.c_str(), odair::P_ENGINE, D.engine, false);
    }
    picker(T("Fuel"), odair::P_TANK, D.tank, false);
    picker(T("Armour"), odair::P_ARMOUR, D.armour, false);
    const int slots = body && body->kind == odair::P_BODY ? body->slots : 0;
    // The weapon list follows the airframe's slot count: shorter when a
    // smaller airframe is picked (what no longer fits is dropped), padded
    // with empty slots when a bigger one is.
    if ((int)D.weapons.size() > slots) D.weapons.resize((size_t)slots);
    while ((int)D.weapons.size() < slots) D.weapons.push_back("");
    for (int i = 0; i < slots; ++i)
        picker(TextFormat(T("Weapon %d"), i + 1), odair::P_WEAPON, D.weapons[(size_t)i], true);
    if (slots == 0) {
        DrawText(T("This airframe carries no weapons."), ex, ey + 2, 14, kDim);
        ey += 24;
    }

    // ── WHAT IT IS ──
    const odair::Stats s = odair::designStats(D);
    const std::string why = odair::designProblem(D, has);
    ey += 6;
    const int c1 = ex, c2 = ex + 180, c3 = ex + 330, c4 = ex + 480;
    auto stat = [&](int x, int yy, const char* label, const std::string& v, Color c = kBody) {
        DrawText(label, x, yy, 13, kDim);
        DrawText(v.c_str(), x, yy + 15, 17, c);
    };
    const bool heavy = s.weight > s.maxWeight + 1e-4f;
    stat(c1, ey, T("Speed"), TextFormat("%.0f km/h", s.speed));
    stat(c2, ey, T("Range"), TextFormat("%.0f km", s.range));
    stat(c3, ey, T("Attack"), TextFormat("%.1f", s.attack));
    stat(c4, ey, T("Bombload"), TextFormat("%.1f t", s.bombload + s.antiShip));
    ey += 40;
    stat(c1, ey, T("Armour"), TextFormat("%.0f", s.armour));
    stat(c2, ey, T("Reliability"), TextFormat("%.0f%%", s.reliability * 100.0f));
    stat(c3, ey, T("Weight"), TextFormat("%.1f / %.1f t", s.weight, s.maxWeight), heavy ? kBad : kBody);
    if (s.capacity > 0) stat(c4, ey, T("Paratroopers"), TextFormat("%d", odair::paratroopers(s.capacity)));
    ey += 40;
    stat(c1, ey, T("Cost each"), TextFormat("%.0f", s.cost));
    stat(c2, ey, T("Upkeep each"), TextFormat(T("%.2f / turn"), s.upkeep));
    stat(c3, ey, T("Build time"), TextFormat(T("%d turns"), s.buildTurns));
    if (s.airfieldLevel <= odair::kMaxLevel)
        stat(c4, ey, T("Airfield"), TextFormat(T("Level %d"), s.airfieldLevel));
    ey += 46;

    // ── ROLE FIT ── the readout the mechanic exists for.
    DrawText(T("Role fit"), ex, ey, 16, RAYWHITE);
    ey += 22;
    const int barX = ex + 160, barW = std::min(300, ew - 220);
    for (int r = 0; r < odair::R_COUNT; ++r) {
        const float f = s.fit[r];
        DrawText(T(odair::roleName((odair::Role)r)), ex, ey, 14, kBody);
        DrawRectangle(barX, ey + 2, barW, 12, Color{45, 45, 58, 230});
        const Color fc = f >= 0.7f ? Color{90, 180, 110, 240} : f >= 0.4f ? Color{200, 170, 80, 240}
                                                                         : Color{170, 90, 70, 240};
        if (f > 0.0f) DrawRectangle(barX, ey + 2, (int)(barW * f), 12, fc);
        DrawText(f > 0.0f ? TextFormat("%.0f%%", f * 100.0f) : T("unfit"), barX + barW + 10, ey, 14,
                 f > 0.0f ? kBody : kDim);
        ey += 20;
    }
    ey += 10;

    if (!why.empty()) {
        DrawText(T(why.c_str()), ex, ey, 15, kBad);
        ey += 22;
    }

    // ── SAVE / DELETE ──
    const bool inUse = m_airDraftFrom > 0 && airDesignInUse(cid, m_airDraftFrom);
    float bx = (float)ex;
    if (airButton({bx, (float)ey, 170, 28}, T("Save as new design"), why.empty(), mouse, click, clipTop, accent)) {
        saveAirDraft(true);
    }
    bx += 180;
    if (m_airDraftFrom > 0) {
        if (airButton({bx, (float)ey, 150, 28}, T("Save changes"), why.empty() && !inUse, mouse, click, clipTop,
                      accent)) {
            saveAirDraft(false);
        }
        bx += 160;
        if (airButton({bx, (float)ey, 100, 28}, T("Delete"), !inUse, mouse, click, clipTop, accent)) {
            deleteAirDraft();
        }
    }
    ey += 36;
    if (inUse) {
        DrawText(T("Aircraft of this design exist or are on order, so it cannot be changed or deleted."), ex, ey, 14,
                 kDim);
        ey += 20;
    }
    if (!m_airDesignMsg.empty()) {
        DrawText(m_airDesignMsg.c_str(), ex, ey, 15, m_airDesignMsg == T("Saved.") ? kGood : kBody);
        ey += 20;
    }
    return std::max(ly, ey) + 20;
}

int Game::drawAirProductionPage(int x0, int y, int panelW, int clipTop) {
    const int cid = m_playerCountryId;
    const Color accent = hexToColor(m_config.accent());
    const Vector2 mouse = getMouse();
    const bool click = IsMouseButtonReleased(MOUSE_BUTTON_LEFT);
    auto provName = [&](int pid) -> std::string {
        const Province* p = m_provinces.getProvinceById(pid);
        return p && !p->name.empty() ? p->name : std::string(TextFormat(T("province %d"), pid));
    };

    // ── WHERE: the country's airfields, in a stable order ──
    std::vector<int> fields;
    for (const auto& [pid, st] : m_provinceAir) {
        if (st.kind != odair::AIRFIELD) continue;
        const Province* p = m_provinces.getProvinceById(pid);
        if (p && p->countryId == cid) fields.push_back(pid);
    }
    std::sort(fields.begin(), fields.end());
    if (fields.empty()) {
        DrawText(T("You have no airfields. Build one from the Air view (bottom bar) once researched."), x0, y, 16,
                 kBody);
        return y + 30;
    }
    if (std::find(fields.begin(), fields.end(), m_airOrderField) == fields.end()) m_airOrderField = fields[0];
    const int at = (int)(std::find(fields.begin(), fields.end(), m_airOrderField) - fields.begin());

    DrawText(T("Deliver to"), x0, y + 4, 16, kBody);
    {
        const int bx = x0 + 120, bw = 420;
        const bool can = fields.size() > 1;
        if (airButton({(float)bx, (float)y, 26, 26}, "<", can, mouse, click, clipTop, accent))
            m_airOrderField = fields[(size_t)((at + (int)fields.size() - 1) % (int)fields.size())];
        if (airButton({(float)(bx + bw - 26), (float)y, 26, 26}, ">", can, mouse, click, clipTop, accent))
            m_airOrderField = fields[(size_t)((at + 1) % (int)fields.size())];
        const odair::Structure* st = airStructureAt(m_airOrderField);
        const int lvl = st ? st->level : 0;
        const std::string label =
            TextFormat(T("%s (level %d) - %d based, %d on order, room for %d"), provName(m_airOrderField).c_str(),
                       lvl, aircraftBasedAt(m_airOrderField), aircraftOrderedFor(m_airOrderField),
                       std::max(0, odair::airfieldCapacity(lvl) - aircraftBasedAt(m_airOrderField) -
                                       aircraftOrderedFor(m_airOrderField)));
        const int tw = MeasureText(label.c_str(), 14);
        DrawText(label.c_str(), bx + (bw - tw) / 2, y + 6, 14,
                 st && odair::usable(*st) ? RAYWHITE : kBad);
        if (st && !odair::usable(*st)) {
            DrawText(T("Out of service: orders here wait until it is repaired."), bx + bw + 12, y + 6, 13, kBad);
        }
    }
    y += 36;

    DrawText(T("Quantity"), x0, y + 4, 16, kBody);
    {
        int bx = x0 + 120;
        const int steps[] = {-5, -1, +1, +5};
        const char* lab[] = {"-5", "-1", "+1", "+5"};
        for (int i = 0; i < 4; ++i) {
            if (i == 2) {
                const std::string q = TextFormat("%d", m_airOrderQty);
                DrawText(q.c_str(), bx + (50 - MeasureText(q.c_str(), 20)) / 2, y + 3, 20, RAYWHITE);
                bx += 56;
            }
            if (airButton({(float)bx, (float)y, 40, 26}, lab[i], true, mouse, click, clipTop, accent))
                m_airOrderQty = std::clamp(m_airOrderQty + steps[i], 1, odair::kMaxOrderQuantity);
            bx += 46;
        }
        // Same again: the last order, whatever page it was placed from.
        if (m_airLastOrder.designId > 0) {
            const odair::Design* d = airDesign(cid, m_airLastOrder.designId);
            const std::string why =
                d ? airOrderProblem(cid, m_airLastOrder.designId, m_airLastOrder.qty, m_airLastOrder.pid) : "gone";
            const std::string lab2 = d ? TextFormat(T("Same again: %d x %s to %s"), m_airLastOrder.qty,
                                                    d->name.c_str(), provName(m_airLastOrder.pid).c_str())
                                       : std::string(T("Same again"));
            const int w = std::max(200, MeasureText(lab2.c_str(), 14) + 24);
            if (airButton({(float)(bx + 20), (float)y, (float)w, 26}, lab2.c_str(), why.empty(), mouse, click,
                          clipTop, accent, 14)) {
                if (queueAirOrder(cid, m_airLastOrder.designId, m_airLastOrder.qty, m_airLastOrder.pid))
                    Audio::get().playSfx("confirm");
            }
        }
    }
    y += 40;

    // ── WHAT: every design, with its price for this quantity at this airfield ──
    DrawText(T("Designs"), x0, y, 18, RAYWHITE);
    y += 26;
    const auto dit = m_countryAirDesigns.find(cid);
    if (dit == m_countryAirDesigns.end() || dit->second.empty()) {
        DrawText(T("No designs yet: make one on the Aircraft page."), x0 + 12, y, 15, kDim);
        y += 24;
    } else {
        const int c1 = x0 + 12, c2 = x0 + 230, c3 = x0 + 330, c4 = x0 + 430, c5 = x0 + 530;
        DrawText(T("Design"), c1, y, 13, kDim);
        DrawText(T("Class"), c2, y, 13, kDim);
        DrawText(T("Each"), c3, y, 13, kDim);
        DrawText(T("Total"), c4, y, 13, kDim);
        DrawText(T("Turns"), c5, y, 13, kDim);
        y += 18;
        for (const odair::Design& d : dit->second) {
            const odair::Stats s = odair::designStats(d);
            float total = 0.0f;
            const std::string why = airOrderProblem(cid, d.id, m_airOrderQty, m_airOrderField, &total);
            DrawText(d.name.c_str(), c1, y + 5, 15, kBody);
            DrawText(T(odair::className(s.cls)), c2, y + 5, 15, kDim);
            DrawText(TextFormat("%.0f", s.cost), c3, y + 5, 15, kBody);
            DrawText(TextFormat("%.0f", total), c4, y + 5, 15, kBody);
            DrawText(TextFormat("%d", odair::orderTurns(s.buildTurns, m_airOrderQty)), c5, y + 5, 15, kBody);
            const Rectangle ob{(float)(x0 + 600), (float)y, 90, 26};
            if (airButton(ob, T("Order"), why.empty(), mouse, click, clipTop, accent)) {
                if (queueAirOrder(cid, d.id, m_airOrderQty, m_airOrderField)) {
                    m_airLastOrder.designId = d.id;
                    m_airLastOrder.qty = m_airOrderQty;
                    m_airLastOrder.pid = m_airOrderField;
                    Audio::get().playSfx("confirm");
                }
            }
            if (!why.empty()) DrawText(T(why.c_str()), x0 + 700, y + 6, 13, kBad);
            y += 30;
        }
    }
    y += 10;

    // ── ON ORDER ──
    DrawText(T("On order"), x0, y, 18, RAYWHITE);
    y += 26;
    bool anyOrder = false;
    int cancelId = 0;
    for (const odair::Order& o : m_airOrders) {
        if (o.countryId != cid) continue;
        anyOrder = true;
        const odair::Design* d = airDesign(cid, o.designId);
        const odair::Structure* st = airStructureAt(o.pid);
        const bool paused = st && !odair::usable(*st);
        const std::string line =
            o.fromPid > 0 ? std::string(TextFormat(T("%d x %s rebasing from %s to %s"), o.quantity,
                                                   d ? d->name.c_str() : "?", provName(o.fromPid).c_str(),
                                                   provName(o.pid).c_str()))
                          : std::string(TextFormat(T("%d x %s to %s"), o.quantity, d ? d->name.c_str() : "?",
                                                   provName(o.pid).c_str()));
        DrawText(line.c_str(), x0 + 12, y + 5, 15, kBody);
        const std::string when = paused ? std::string(T("paused: airfield out of service"))
                                        : std::string(TextFormat(T("%d turns left"), o.turnsLeft));
        DrawText(when.c_str(), x0 + 430, y + 5, 14, paused ? kBad : kDim);
        const std::string cancelLabel = o.fromPid > 0 ? std::string(T("Recall"))
                                                      : std::string(TextFormat(T("Cancel (+%.0f)"), o.paid));
        if (airButton({(float)(x0 + 640), (float)y, 150, 26}, cancelLabel.c_str(), true, mouse, click, clipTop,
                      accent, 14))
            cancelId = o.id;
        y += 30;
    }
    // After the walk: cancelling erases from the list being drawn.
    if (cancelId > 0) cancelAirOrder(cid, cancelId);
    if (!anyOrder) {
        DrawText(T("Nothing on order."), x0 + 12, y, 15, kDim);
        y += 24;
    }
    y += 10;

    // ── BASED ──
    //
    // One row per design per airfield. Rebase and Scrap take the Quantity
    // above, and Rebase flies to the "Deliver to" airfield, so moving aircraft
    // needs no controls of its own.
    DrawText(T("Aircraft based"), x0, y, 18, RAYWHITE);
    y += 26;
    bool anyBased = false;
    struct Act { int kind = 0, pid = 0, design = 0, qty = 0; } act;   // 1 rebase, 2 scrap
    for (int pid : fields) {
        auto it = m_provinceAircraft.find(pid);
        if (it == m_provinceAircraft.end()) continue;
        for (const odair::Squadron& q : it->second) {
            if (q.countryId != cid || q.count <= 0) continue;
            anyBased = true;
            const odair::Design* d = airDesign(cid, q.designId);
            const int free = aircraftAvailable(pid, cid, q.designId);
            const int n = std::min(m_airOrderQty, free);
            DrawText(provName(pid).c_str(), x0 + 12, y + 5, 15, kBody);
            const std::string what = free < q.count
                ? std::string(TextFormat(T("%d %s (%d on missions)"), q.count, d ? d->name.c_str() : "?", q.count - free))
                : std::string(TextFormat("%d %s", q.count, d ? d->name.c_str() : "?"));
            DrawText(what.c_str(), x0 + 230, y + 5, 15, kBody);
            const std::string why =
                n > 0 ? airRebaseProblem(cid, pid, q.designId, n, m_airOrderField) : std::string(T("No aircraft free"));
            const std::string rl = TextFormat(T("Rebase %d to %s"), std::max(n, 0), provName(m_airOrderField).c_str());
            const int rw = std::max(170, MeasureText(rl.c_str(), 14) + 20);
            if (airButton({(float)(x0 + 530), (float)y, (float)rw, 26}, rl.c_str(), why.empty(), mouse, click,
                          clipTop, accent, 14))
                act = {1, pid, q.designId, n};
            const int sx = x0 + 530 + rw + 8;
            if (airButton({(float)sx, (float)y, 100, 26}, TextFormat(T("Scrap %d"), std::max(n, 0)), n > 0, mouse,
                          click, clipTop, accent, 14))
                act = {2, pid, q.designId, n};
            if (!why.empty() && pid != m_airOrderField) DrawText(T(why.c_str()), sx + 110, y + 6, 13, kBad);
            y += 30;
        }
    }
    // After the walk: both change the squadron lists being drawn.
    if (act.kind == 1 && rebaseAircraft(cid, act.pid, act.design, act.qty, m_airOrderField))
        Audio::get().playSfx("confirm");
    if (act.kind == 2 && scrapAircraft(cid, act.pid, act.design, act.qty) > 0) Audio::get().playSfx("confirm");
    if (!anyBased) {
        DrawText(T("None yet."), x0 + 12, y, 15, kDim);
        y += 24;
    }
    DrawText(T("Aircraft cost upkeep from the air budget. An airfield that is lost takes its aircraft with it."),
             x0, y + 8, 14, kDim);
    y += 22;
    DrawText(T("Rebase flies the Quantity above to the Deliver to airfield, landing next turn. Scrap has no refund."),
             x0, y + 8, 14, kDim);
    return y + 40;
}
