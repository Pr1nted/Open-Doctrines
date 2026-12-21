// Army as a sheet: the three branches' bills side by side over their budgets,
// the aircraft designer, and production. The figures are the old panel's own
// (Game_ArmyPanel.cpp, Game_AirPanel.cpp); the rules are in MilitaryBudget.h,
// AirStructures.h and AirParts.h.

#include "Game.h"
#include "AirMissions.h"
#include "Sheet.h"
#include "Theme.h"   // force-included in the client, not the server
#include "GameInternals.h"
#include "Audio.h"
#include "Palette.h"
#include "i18n/Locale.h"

#include <algorithm>
#include <cmath>
#include <map>

using namespace odSheet;

namespace {
const Color kFaint{112, 121, 136, 255};

std::string count(long long n) {
    if (n >= 1000000) return TextFormat("%.2fM", (double)n / 1e6);
    if (n >= 10000)   return TextFormat("%.0fk", (double)n / 1e3);
    return TextFormat("%lld", n);
}
}  // namespace

void Game::closeArmyPanel() {
    m_inArmyPanel = false;
    m_armyBudgetDrag = -1;
    m_activeSidebarTab = 0;
    if (m_renderer) m_renderer->setPaused(false);
}

void Game::drawArmySheet() {
    const GameSheet s = drawGameSheet("Army", {"Budgets", "Aircraft", "Production"}, m_armyPanelTab);
    if (s.closed) { Audio::get().playSfx("back"); closeArmyPanel(); return; }
    if (s.tab >= 0) {
        m_armyPanelTab = s.tab;
        m_armyPanelScroll = 0;
        m_armyBudgetDrag = -1;
        for (int& k : m_sheetScroll) k = 0;
        return;
    }
    if (m_playerCountryId <= 0 || m_playerCountryId == SPC_CID) {
        DrawText(T("A spectator has no army to pay."), (int)s.content.x, (int)s.content.y, 20, kDim);
        return;
    }
    if (m_armyPanelTab == 1) drawAirDesignSheet(s.content);
    else if (m_armyPanelTab == 2) drawAirProductionSheet(s.content);
    else drawArmyBudgetSheet(s.content);
}

// One branch's budget: 50% to 150% of its bill, filled from the bill outwards.
void Game::sheetFunding(float x, float y, float w, int branch, const char* label) {
    const int cid = m_playerCountryId;
    const Vector2 mouse = getMouse();
    const Color accent = hexToColor(m_config.accent()), bad = odPalette::of(odPalette::Role::Bad);
    const Rectangle track{x, y + 42, w, 12}, hit{x - 8, y + 30, w + 16, 36};
    const bool over = !m_paused && CheckCollisionPointRec(mouse, hit);
    if (m_armyBudgetDrag < 0 && over && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) m_armyBudgetDrag = branch;
    if (m_armyBudgetDrag == branch) {
        if (IsMouseButtonDown(MOUSE_BUTTON_LEFT))
            setMilitaryFunding(cid, branch, odmil::kFundingMin + std::clamp((mouse.x - x) / w, 0.0f, 1.0f) *
                                                                 (odmil::kFundingMax - odmil::kFundingMin));
        else m_armyBudgetDrag = -1;
    }
    const float f = militaryFunding(cid, branch);
    const float t = (f - odmil::kFundingMin) / (odmil::kFundingMax - odmil::kFundingMin);
    const float hx = x + w * t, mid = x + w * 0.5f;
    const Color c = f < 1 ? bad : f > 1 ? accent : kInk;
    DrawText(T(label), (int)x, (int)y + 8, 18, kInk);
    right(TextFormat("%.0f%%", f * 100), x + w, y, 28, c);
    DrawRectangleRec(track, kTrack);
    DrawRectangleRec({std::min(hx, mid), track.y, std::fabs(hx - mid), track.height}, c);
    DrawRectangleRec({mid - 1, track.y - 5, 2, track.height + 10}, kDim);
    DrawRectangleRec({hx - 4, track.y - 6, 8, track.height + 12}, over || m_armyBudgetDrag == branch ? WHITE : kInk);
    DrawText("50%", (int)x, (int)track.y + 22, 14, kDim);
    right("150%", x + w, track.y + 22, 14, kDim);
    // Back to exactly the bill.
    if (f != 1.0f) {
        const float rw = MeasureText(T("reset"), 14) + 20.0f;
        const Rectangle r{mid - rw / 2, track.y + 18, rw, 22};
        const bool rh = !m_paused && m_armyBudgetDrag < 0 && CheckCollisionPointRec(mouse, r);
        DrawText(T("reset"), (int)r.x + 10, (int)r.y + 4, 14, rh ? WHITE : kDim);
        if (rh && clickReleasedHere()) setMilitaryFunding(cid, branch, 1.0f);
    }
}

void Game::drawArmyBudgetSheet(Rectangle c) {
    const int cid = m_playerCountryId;
    const CountryIncomeSnapshot cs = computeCountryIncome(cid);
    const Color accent = hexToColor(m_config.accent()), bad = odPalette::of(odPalette::Role::Bad);
    struct Row { std::string name, a, b, v; Color bc = kInk; };
    struct Branch {
        const char *title, *heads[4], *budget, *none;
        int id;
        float need, pay;
        std::vector<Row> rows;
        std::vector<std::pair<std::string, Color>> says;
    };

    // ── Land ──
    Branch land{"Land forces", {"Kind", "Men", "", "Per turn"}, "Army budget", "No men under arms.",
                odmil::BRANCH_ARMY, cs.armyRequired, cs.armyExpenses, {}, {}};
    {
        long long men[TROOP_TYPE_COUNT] = {}, total = 0;
        for (const auto& [pid, units] : m_provinceArmies)
            for (const ArmyUnit& u : units)
                if (u.countryId == cid && u.count > 0) {
                    men[(int)u.type < (int)TROOP_TYPE_COUNT ? (int)u.type : 0] += u.count;
                    total += u.count;
                }
        const float mod = maintenanceCostMod(getTotalEffect("maintenanceCostPct", cid)), per10k = 0.01f * mod;
        auto line = [&](const char* name, long long n) {
            if (n > 0) land.rows.push_back({T(name), count(n), "", TextFormat("%.2f", n / 10000.0f * per10k)});
        };
        for (int t = 0; t < (int)TROOP_TYPE_COUNT; ++t) line(TROOP_TYPES[t].name, men[t]);
        line("In battle", battleTroops(cid));
        const float f = militaryFunding(cid, odmil::BRANCH_ARMY);
        if (f < 1) {
            const float rate = odmil::desertionRate(f, getTotalEffect("desertionPct", cid));
            land.says.push_back({TextFormat(T("Underpaid: about %.1f%% of your men desert each turn (~%s next turn)."),
                                            rate * 100, count((long long)(total * rate)).c_str()), bad});
            land.says.push_back({T("Deserters go home, and the provinces they leave grow restless."), kDim});
        } else if (f > 1) {
            land.says.push_back({TextFormat(T("Overpaid: %+.1f%% attack, %+.1f%% defence, %+.1f%% recruitable manpower."),
                                            militaryFundingEffect("armyAtkPct", cid), militaryFundingEffect("armyDefPct", cid),
                                            militaryFundingEffect("conscriptionPct", cid)), accent});
            land.says.push_back({T("Military doctrines decide which of the three a surplus buys most of."), kDim});
        } else land.says.push_back({T("Paid exactly what it needs: no desertion, no bonus."), kDim});
        if (auto d = m_countryDesertersLastTurn.find(cid); d != m_countryDesertersLastTurn.end() && d->second > 0)
            land.says.push_back({TextFormat(T("Last turn %s men deserted."), count(d->second).c_str()), bad});
        if (mod != 1.0f)
            land.says.push_back({TextFormat(T("Maintenance modifiers from research and doctrines: %+.0f%%"), (mod - 1) * 100), kDim});
    }

    // ── Sea ──
    Branch sea{"Navy", {"Hull", "Ships", "Damaged", "Per turn"}, "Navy budget", "No ships.",
               odmil::BRANCH_NAVY, cs.navyRequired, cs.navyExpenses, {}, {}};
    {
        struct Hull { int n = 0, hurt = 0; float cost = 0; };
        std::map<std::string, Hull> hulls;   // ordered, so the rows do not shuffle
        const float mod = navyCostMod(getTotalEffect("navyCostPct", cid)) * maintenanceCostMod(getTotalEffect("maintenanceCostPct", cid));
        for (const NavyShip& s : m_ships) {
            if (s.countryId != cid || s.health <= 0) continue;
            Hull& h = hulls[s.type];
            ++h.n;
            h.cost += shipUpkeep(s.type, s.crew) * mod;
            if (s.health < odmil::kHealthMax) ++h.hurt;
        }
        for (const auto& [type, h] : hulls) {
            const char* name = type == "carrier" ? T("Carriers") : type == "destroyer" ? T("Destroyers") : type == "boat" ? T("Boats") : T(type.c_str());
            sea.rows.push_back({name, TextFormat("%d", h.n), TextFormat("%d", h.hurt), TextFormat("%.2f", h.cost), h.hurt ? kWarn : kDim});
        }
        const float f = militaryFunding(cid, odmil::BRANCH_NAVY);
        if (f < 1) {
            sea.says.push_back({T("Underfunded: after a few turns without maintenance each hull starts to wear, faster the bigger the shortfall."), bad});
            sea.says.push_back({T("Wear never sinks a ship, but it can leave one at 1 health."), kDim});
        } else if (f > 1) {
            sea.says.push_back({TextFormat(T("Overfunded: %+.1f%% damage dealt, and ships repair in friendly ports."),
                                           militaryFundingEffect("navyAtkPct", cid)), accent});
            sea.says.push_back({T("A ship repairs after 2 turns within reach of your or an ally's port. Level 1 ports fix boats, level 2 everything but carriers, level 3 anything."), kDim});
        } else sea.says.push_back({T("Paid exactly what it needs: no wear, no repairs."), kDim});
    }

    // ── Air ──
    Branch air{"Air force", {"Kind", "", "Damaged", "Per turn"}, "Air budget",
               "No airfields or AA sites. Build them from the Air view (bottom bar) once researched.",
               odmil::BRANCH_AIR, cs.airRequired, cs.airExpenses, {}, {}};
    {
        struct Sites { int n = 0, hurt = 0; float cost = 0; } sites[3];
        for (const auto& [pid, st] : m_provinceAir) {
            if (st.kind != odair::AIRFIELD && st.kind != odair::AA) continue;
            const Province* p = m_provinces.getProvinceById(pid);
            if (!p || p->countryId != cid) continue;
            Sites& s = sites[st.kind];
            ++s.n;
            s.cost += odair::upkeep(st);
            if (st.damage > 0) ++s.hurt;
        }
        auto line = [&](const char* name, const Sites& s) {
            if (s.n) air.rows.push_back({name, TextFormat("%d", s.n), TextFormat("%d", s.hurt), TextFormat("%.2f", s.cost), s.hurt ? kWarn : kDim});
        };
        line(T("Airfields"), sites[odair::AIRFIELD]);
        line(T("AA sites"), sites[odair::AA]);
        std::map<int, int> planes;
        int all = 0;
        for (const auto& [pid, sq] : m_provinceAircraft)
            for (const odair::Squadron& q : sq)
                if (q.countryId == cid && q.count > 0) { planes[q.designId] += q.count; all += q.count; }
        const bool each = planes.size() <= 4;
        float sum = 0;
        for (const auto& [id, n] : planes)
            if (const odair::Design* d = airDesign(cid, id)) {
                const float u = odair::designStats(*d).upkeep * n;
                sum += u;
                if (each) air.rows.push_back({d->name, TextFormat("%d", n), "", TextFormat("%.2f", u)});
            }
        if (!each) air.rows.push_back({T("Aircraft"), TextFormat("%d", all), "", TextFormat("%.2f", sum)});
        const float f = militaryFunding(cid, odmil::BRANCH_AIR);
        if (f < 1)
            air.says.push_back({TextFormat(T("Underfunded: airfields and AA sites take %.0f%% damage a turn. At 50%% damage they stop working."),
                                           odair::budgetWear(f) * 100), bad});
        else if (f > 1)
            air.says.push_back({TextFormat(T("Overfunded: damaged airfields and AA sites repair %.0f%% a turn."), odair::budgetHeal(f) * 100), accent});
        else air.says.push_back({T("Paid exactly what it needs: no wear, no repairs."), kDim});
    }

    // ── Three columns, every line level with its neighbours ──
    const Branch* all[] = {&land, &sea, &air};
    size_t most = 4;
    for (const Branch* b : all) most = std::max(most, b->rows.size());
    const float gutter = 56, w = (c.width - 2 * gutter) / 3;
    const float rowH = std::clamp((c.height - 350) / (float)most, 24.0f, 38.0f);
    const float tableY = c.y + 72, sumY = tableY + most * rowH + 8;
    float low = 0;
    for (int k = 0; k < 3; ++k) {
        const Branch& b = *all[k];
        const float x = c.x + k * (w + gutter), xa = x + w * 0.58f, xb = x + w * 0.79f, xv = x + w;
        fitted(T(b.title), x, c.y, w, 24, WHITE);
        const int hf = 14;
        fitted(T(b.heads[0]), x, c.y + 42, w * 0.38f, hf, kDim);
        for (const auto& [i, hx] : {std::pair<int, float>{1, xa}, {2, xb}, {3, xv}}) {
            int fs = hf;
            if (!*b.heads[i]) continue;
            const std::string h = odText::fitToWidth(T(b.heads[i]), (int)(w * 0.2f), fs, 9);
            right(h.c_str(), hx, c.y + 42, fs, kDim);
        }
        DrawRectangleRec({x, tableY - 8, w, 2}, kEdge);
        float y = tableY;
        const int fs = rowH < 30 ? 16 : 18;
        for (const Row& r : b.rows) {
            const float ty = y + (rowH - 8 - fs) / 2;
            fitted(r.name, x, ty, w * 0.42f, fs, kInk);
            right(r.a.c_str(), xa, ty, fs, kInk);
            right(r.b.c_str(), xb, ty, fs, r.bc);
            right(r.v.c_str(), xv, ty, fs, WHITE);
            DrawRectangleRec({x, y + rowH - 8, w, 1}, kRule);
            y += rowH;
        }
        if (b.rows.empty()) odText::drawWrapped(T(b.none), (int)x, (int)y + 4, (int)w, 17, kDim);
        DrawRectangleRec({x, sumY - 8, w, 2}, kEdge);
        fitted(TextFormat(T("Required %.2f a turn, paying %.2f"), b.need, b.pay), x, sumY + 4, w, 18, WHITE);
        sheetFunding(x, sumY + 44, w, b.id, b.budget);
        y = sumY + 44 + 92;
        for (const auto& [text, col] : b.says) {
            const int h = odText::measureWrapped(text.c_str(), (int)w, 16);
            if (y + h > c.y + c.height + 10) break;
            odText::drawWrapped(text.c_str(), (int)x, (int)y, (int)w, 16, col);
            y += h + 8;
        }
        low = std::max(low, y);
    }

    for (int k = 1; k < 3; ++k) DrawRectangleRec({c.x + k * (w + gutter) - gutter / 2, c.y, 1, low - 8 - c.y}, kRule);

    // ── All three, against what the country earns ──
    const float need = land.need + sea.need + air.need, pay = land.pay + sea.pay + air.pay;
    const float by = std::max(low + 16, sumY + 250);
    if (by + 60 > c.y + c.height + 12) return;
    const Rectangle band{c.x, by, c.width, 60};
    DrawRectangleRec(band, kBand);
    DrawRectangleRec({band.x, band.y, band.width, 2}, accent);
    DrawText(T("Total"), (int)band.x + 20, (int)band.y + 20, 22, kInk);
    const float vx = band.x + band.width - 20;
    right(TextFormat("%.2f", pay), vx, band.y + 14, 34, WHITE);
    fitted(TextFormat(T("Required %.2f a turn, paying %.2f"), need, pay), band.x + band.width * 0.2f, band.y + 22, band.width * 0.5f, 17, kDim);
    if (by + 100 < c.y + c.height)
        odText::drawWrapped(T("Pay your forces less than they need and they fall apart; pay them more and they get better."),
                            (int)c.x, (int)by + 76, (int)c.width, 16, kDim);
}

// ─── The designer ───────────────────────────────────────────────────────────
//
// Designs, parts, and what those parts make, left to right: the last redraws
// as the middle one changes.
void Game::drawAirDesignSheet(Rectangle c) {
    const int cid = m_playerCountryId;
    const Color accent = hexToColor(m_config.accent()), bad = odPalette::of(odPalette::Role::Bad);
    const Vector2 mouse = getMouse();
    const bool click = !m_paused && clickReleasedHere();
    auto has = [&](const std::string& r) { return airResearchHas(cid, r); };
    std::vector<const odair::Part*> avail[odair::P_KIND_COUNT];
    if (!airPartsAvailable(avail)) {
        DrawText(T("To design an aircraft, research an airframe, an engine and a fuel tank."), (int)c.x, (int)c.y, 20, kInk);
        DrawText(T("They are in Research, under the Air tab, after Airfield I in Buildings."), (int)c.x, (int)c.y + 32, 17, kDim);
        return;
    }
    ensureAirDraft(avail);
    odair::Design& D = m_airDraft;

    const float gutter = 64, lw = std::floor(c.width * 0.21f), rw = std::floor(c.width * 0.37f);
    const float mx = c.x + lw + gutter, mw = c.width - lw - rw - 2 * gutter, rx = c.x + c.width - rw;
    for (float gx : {mx, rx}) DrawRectangleRec({gx - gutter / 2, c.y, 1, c.height}, kRule);
    auto head = [&](const std::string& t, float x, float w) {
        fitted(t, x, c.y, w, 22, WHITE);
        DrawRectangleRec({x, c.y + 34, w, 2}, kEdge);
    };

    // ── Your designs ──
    head(T("Your designs"), c.x, lw);
    const float suggestH = 26 + odair::R_COUNT * 36.0f;
    const Rectangle list{c.x, c.y + 36, lw, c.height - 36 - 44 - suggestH - 14};
    const float rowH = 38;
    const auto dit = m_countryAirDesigns.find(cid);
    const std::vector<odair::Design> none;
    const std::vector<odair::Design>& designs = dit == m_countryAirDesigns.end() ? none : dit->second;
    if (designs.empty()) DrawText(T("None saved yet."), (int)c.x, (int)list.y + 12, 16, kDim);
    sheetScroll(list, designs.size() * rowH, m_sheetScroll[0]);
    const float inW = lw - (designs.size() * rowH > list.height ? 14 : 0);
    BeginScissorMode((int)list.x, (int)list.y, (int)list.width, (int)list.height);
    int pick = -1;
    for (size_t i = 0; i < designs.size(); ++i) {
        const Rectangle r{c.x, list.y + i * rowH - m_sheetScroll[0], inW, rowH};
        if (r.y > list.y + list.height || r.y + rowH < list.y) continue;
        const bool sel = designs[i].id == m_airDraftFrom;
        const bool hov = !m_paused && CheckCollisionPointRec(mouse, list) && CheckCollisionPointRec(mouse, r);
        if (sel || hov) DrawRectangleRec(r, sel ? accent : kBand);
        DrawRectangleRec({r.x, r.y + rowH - 1, r.width, 1}, kRule);
        const char* cls = T(odair::className(odair::designStats(designs[i]).cls));
        const int cw = MeasureText(cls, 14);
        right(cls, r.x + r.width - 8, r.y + 12, 14, sel ? inkOn(accent) : kDim);
        fitted(designs[i].name, r.x + 8, r.y + 10, r.width - cw - 28, 17, sel ? inkOn(accent) : kInk);
        if (hov && click) pick = (int)i;
    }
    EndScissorMode();
    if (pick >= 0) { D = designs[pick]; m_airDraftFrom = D.id; m_airDesignMsg.clear(); Audio::get().playSfx("click_light"); }
    float y = list.y + list.height + 8;
    if (sheetButton({c.x, y, lw, 34}, T("New design"))) {
        D = odair::Design{};
        m_airDraftFrom = 0;
        m_airDesignMsg.clear();
        Audio::get().playSfx("tab_switch");
        ensureAirDraft(avail);
    }
    y = c.y + c.height - suggestH;
    fitted(T("Suggest the best design for:"), c.x, y, lw, 15, kDim);
    y += 26;
    for (int r = 0; r < odair::R_COUNT; ++r, y += 36) {
        const odair::Design* best = airSuggestion(r);
        if (sheetButton({c.x, y, lw, 30}, T(odair::roleName((odair::Role)r)), best != nullptr, false, 16)) suggestAirDraft(r, *best);
    }

    // ── Its parts ──
    const odair::Part* body = odair::findPart(D.body);
    auto slotsOf = [&] { return body && body->kind == odair::P_BODY ? body->slots : 0; };
    head(D.name.empty() ? std::string(T("Unsaved design")) : D.name, mx, mw);
    y = c.y + 36;
    const float ph = std::clamp((c.height - 36) / (float)(4 + std::max(1, slotsOf())), 36.0f, 52.0f);
    // Arrows step through what is researched. A part that is in the design but
    // not researched is shown in red and stays until changed.
    auto part = [&](const std::string& label, odair::PartKind kind, std::string& slot, bool allowEmpty) {
        std::vector<std::string> opts;
        if (allowEmpty) opts.push_back("");
        for (const odair::Part* p : avail[kind]) opts.push_back(p->id);
        const int n = (int)opts.size();
        int at = -1;
        for (int i = 0; i < n; ++i) if (opts[i] == slot) at = i;
        const float bx = mx + mw * 0.32f, bw = mw * 0.68f, by = y + (ph - 30) / 2;
        fitted(label, mx, y + (ph - 17) / 2, mw * 0.32f - 12, 17, kDim);
        const bool can = n > 1 || (at < 0 && n > 0);
        int dir = 0;
        if (sheetButton({bx, by, 30, 30}, "<", can)) dir = -1;
        if (sheetButton({bx + bw - 30, by, 30, 30}, ">", can)) dir = 1;
        if (dir) {
            slot = opts[at < 0 ? 0 : ((at + dir) % n + n) % n];
            m_airDesignMsg.clear();
            Audio::get().playSfx("click_light");
        }
        const odair::Part* p = slot.empty() ? nullptr : odair::findPart(slot);
        int fs = 18;
        const std::string nm = odText::fitToWidth(p ? T(p->name) : T("Empty"), (int)bw - 76, fs, 11);
        DrawText(nm.c_str(), (int)(bx + (bw - MeasureText(nm.c_str(), fs)) / 2), (int)(y + (ph - fs) / 2), fs,
                 !p ? kFaint : has(p->research) ? WHITE : bad);
        DrawRectangleRec({mx, y + ph - 1, mw, 1}, kRule);
        y += ph;
    };
    part(T("Airframe"), odair::P_BODY, D.body, false);
    body = odair::findPart(D.body);
    part(body && body->kind == odair::P_BODY && body->engines > 1 ? std::string(TextFormat(T("Engines (x%d)"), body->engines))
                                                                  : std::string(T("Engine")), odair::P_ENGINE, D.engine, false);
    part(T("Fuel"), odair::P_TANK, D.tank, false);
    part(T("Armour"), odair::P_ARMOUR, D.armour, false);
    D.weapons.resize((size_t)slotsOf());   // as many as this airframe has room for
    for (int i = 0; i < slotsOf(); ++i) part(TextFormat(T("Weapon %d"), i + 1), odair::P_WEAPON, D.weapons[(size_t)i], true);
    if (!slotsOf()) DrawText(T("This airframe carries no weapons."), (int)mx, (int)y + 12, 16, kDim);

    // ── What they make ──
    const odair::Stats s = odair::designStats(D);
    const std::string why = odair::designProblem(D, has);
    head(T(odair::className(s.cls)), rx, rw);
    const bool tight = c.height < 560;
    const float sh = tight ? 42 : 56;
    int cell = 0;
    auto stat = [&](const char* label, const std::string& v, Color col = kInk) {
        const float x = rx + (cell % 3) * rw / 3, yy = c.y + 46 + (cell / 3) * sh;
        fitted(T(label), x, yy, rw / 3 - 12, 14, kDim, 10);
        fitted(v, x, yy + 18, rw / 3 - 12, tight ? 17 : 20, col, 12);
        ++cell;
    };
    stat("Speed", TextFormat("%.0f km/h", s.speed));
    stat("Range", TextFormat("%.0f km", s.range));
    stat("Attack", TextFormat("%.1f", s.attack));
    stat("Armour", TextFormat("%.0f", s.armour));
    stat("Bombload", TextFormat("%.1f t", s.bombload + s.antiShip));
    stat("Weight", TextFormat("%.1f / %.1f t", s.weight, s.maxWeight), s.weight > s.maxWeight + 1e-4f ? bad : kInk);
    stat("Reliability", TextFormat("%.0f%%", s.reliability * 100));
    stat("Cost each", TextFormat("%.0f", s.cost));
    stat("Upkeep each", TextFormat(T("%.2f / turn"), s.upkeep));
    stat("Build time", TextFormat(T("%d turns"), s.buildTurns));
    if (s.airfieldLevel <= odair::kMaxLevel) stat("Airfield", TextFormat(T("Level %d"), s.airfieldLevel));
    if (s.capacity > 0) stat("Paratroopers", TextFormat("%d", odair::paratroopers(s.capacity)));

    y = c.y + 46 + 4 * sh + 6;
    DrawText(T("Role fit"), (int)rx, (int)y, 18, WHITE);
    DrawRectangleRec({rx, y + 26, rw, 2}, kEdge);
    y += 32;
    const float fh = tight ? 24 : 32;
    for (int r = 0; r < odair::R_COUNT; ++r, y += fh) {
        const float f = s.fit[r], bx = rx + rw * 0.42f, bw = rw * 0.42f;
        fitted(T(odair::roleName((odair::Role)r)), rx, y + (fh - 16) / 2, rw * 0.42f - 12, 16, f > 0 ? kInk : kFaint);
        DrawRectangleRec({bx, y + fh / 2 - 5, bw, 10}, kTrack);
        if (f > 0) DrawRectangleRec({bx, y + fh / 2 - 5, bw * std::min(1.0f, f), 10}, f >= 0.7f ? accent : f >= 0.4f ? kWarn : bad);
        right(f > 0 ? TextFormat("%.0f%%", f * 100) : T("unfit"), rx + rw, y + (fh - 16) / 2, 16, f > 0 ? kInk : kFaint);
    }

    // ── Keep it ──
    const bool inUse = m_airDraftFrom > 0 && airDesignInUse(cid, m_airDraftFrom);
    const float by = c.y + c.height - 38;
    const std::string note = !why.empty() ? std::string(T(why.c_str()))
                           : !m_airDesignMsg.empty() ? m_airDesignMsg
                           : inUse ? std::string(T("Aircraft of this design exist or are on order, so it cannot be changed or deleted.")) : "";
    if (!note.empty()) {
        const int h = odText::measureWrapped(note.c_str(), (int)rw, 15);
        odText::drawWrapped(note.c_str(), (int)rx, (int)std::max(y + 2, by - h - 10), (int)rw, 15,
                            !why.empty() ? bad : note == T("Saved.") ? accent : kDim);
    }
    const bool saved = m_airDraftFrom > 0;
    const float gap = 10, bw = saved ? (rw - 2 * gap) : rw;
    if (sheetButton({rx, by, saved ? bw * 0.44f : bw, 38}, T("Save as new design"), why.empty(), false, 16)) saveAirDraft(true);
    if (saved) {
        if (sheetButton({rx + bw * 0.44f + gap, by, bw * 0.34f, 38}, T("Save changes"), why.empty() && !inUse, false, 16)) saveAirDraft(false);
        if (sheetButton({rx + bw * 0.78f + 2 * gap, by, bw * 0.22f, 38}, T("Delete"), !inUse, false, 16)) deleteAirDraft();
    }
}

// ─── Production ─────────────────────────────────────────────────────────────
//
// The airfields down the left, and on the right what to build for the chosen
// one, then everything already on order.
void Game::drawAirProductionSheet(Rectangle c) {
    const int cid = m_playerCountryId;
    const Color accent = hexToColor(m_config.accent()), bad = odPalette::of(odPalette::Role::Bad);
    const Vector2 mouse = getMouse();
    const bool click = !m_paused && clickReleasedHere();
    auto place = [&](int pid) -> std::string {
        const Province* p = m_provinces.getProvinceById(pid);
        return p && !p->name.empty() ? od::i18n::properName(p->name) : std::string(TextFormat(T("province %d"), pid));
    };
    std::vector<int> fields;
    for (const auto& [pid, st] : m_provinceAir) {
        if (st.kind != odair::AIRFIELD) continue;
        const Province* p = m_provinces.getProvinceById(pid);
        if (p && p->countryId == cid) fields.push_back(pid);
    }
    std::sort(fields.begin(), fields.end());
    if (fields.empty()) {
        DrawText(T("You have no airfields. Build one from the Air view (bottom bar) once researched."), (int)c.x, (int)c.y, 20, kInk);
        return;
    }
    if (std::find(fields.begin(), fields.end(), m_airOrderField) == fields.end()) m_airOrderField = fields[0];

    const float gutter = 64, lw = std::floor(c.width * 0.31f), rx = c.x + lw + gutter, rw = c.width - lw - gutter;
    DrawRectangleRec({rx - gutter / 2, c.y, 1, c.height}, kRule);

    // ── Where ──
    DrawText(T("Airfields"), (int)c.x, (int)c.y, 22, WHITE);
    DrawRectangleRec({c.x, c.y + 34, lw, 2}, kEdge);
    const std::string note = T("Aircraft cost upkeep from the air budget. An airfield that is lost takes its aircraft with it.");
    const float noteH = (float)odText::measureWrapped(note.c_str(), (int)lw, 15);
    const Rectangle list{c.x, c.y + 36, lw, c.height - 36 - noteH - 14};
    const float rowH = 62;
    sheetScroll(list, fields.size() * rowH, m_sheetScroll[0]);
    const float inW = lw - (fields.size() * rowH > list.height ? 14 : 0);
    BeginScissorMode((int)list.x, (int)list.y, (int)list.width, (int)list.height);
    for (size_t i = 0; i < fields.size(); ++i) {
        const int pid = fields[i];
        const Rectangle r{c.x, list.y + i * rowH - m_sheetScroll[0], inW, rowH};
        if (r.y > list.y + list.height || r.y + rowH < list.y) continue;
        const odair::Structure* st = airStructureAt(pid);
        const int level = st ? st->level : 0;
        const bool up = st && odair::usable(*st), sel = pid == m_airOrderField;
        const bool hov = !m_paused && CheckCollisionPointRec(mouse, list) && CheckCollisionPointRec(mouse, r);
        if (sel || hov) DrawRectangleRec(r, sel ? accent : kBand);
        DrawRectangleRec({r.x, r.y + rowH - 1, r.width, 1}, kRule);
        const Color ink = sel ? inkOn(accent) : kInk, dim = sel ? inkOn(accent) : kDim;
        const std::string lv = TextFormat(T("Level %d"), level);
        right(lv.c_str(), r.x + r.width - 10, r.y + 12, 15, dim);
        fitted(place(pid), r.x + 10, r.y + 10, r.width - MeasureText(lv.c_str(), 15) - 36, 18, ink);
        // Who is parked there, and how full it is with what is on its way.
        std::string based;
        if (auto it = m_provinceAircraft.find(pid); it != m_provinceAircraft.end())
            for (const odair::Squadron& q : it->second) {
                if (q.countryId != cid || q.count <= 0) continue;
                const odair::Design* d = airDesign(cid, q.designId);
                if (!based.empty()) based += ", ";
                based += TextFormat("%d %s", q.count, d ? d->name.c_str() : "?");
            }
        const std::string full = TextFormat("%d / %d", aircraftBasedAt(pid) + aircraftOrderedFor(pid), odair::airfieldCapacity(level));
        right(full.c_str(), r.x + r.width - 10, r.y + 36, 15, dim);
        fitted(!up ? std::string(T("Out of service: orders here wait until it is repaired.")) : based.empty() ? std::string(T("None yet.")) : based,
               r.x + 10, r.y + 36, r.width - MeasureText(full.c_str(), 15) - 36, 15, !up && !sel ? bad : dim, 10);
        if (hov && click && !sel) { m_airOrderField = pid; Audio::get().playSfx("click_light"); }
    }
    EndScissorMode();
    odText::drawWrapped(note.c_str(), (int)c.x, (int)(c.y + c.height - noteH), (int)lw, 15, kDim);

    // ── What, and how many ──
    fitted(std::string(T("Deliver to")) + " " + place(m_airOrderField), rx, c.y, rw - 330, 22, WHITE);
    {
        float x = rx + rw - 4 * 44 - 60 - 6;
        right(T("Quantity"), x - 14, c.y + 4, 16, kDim);
        const int steps[] = {-5, -1, 1, 5};
        const char* names[] = {"-5", "-1", "+1", "+5"};
        for (int i = 0; i < 4; ++i) {
            if (i == 2) {
                const char* q = TextFormat("%d", m_airOrderQty);
                DrawText(q, (int)(x + (60 - MeasureText(q, 22)) / 2), (int)c.y + 1, 22, WHITE);
                x += 62;
            }
            if (sheetButton({x, c.y - 4, 40, 30}, names[i], true, false, 16)) {
                m_airOrderQty = std::clamp(m_airOrderQty + steps[i], 1, odair::kMaxOrderQuantity);
                Audio::get().playSfx("click_light");
            }
            x += 44;
        }
    }
    DrawRectangleRec({rx, c.y + 34, rw, 2}, kEdge);
    const float cols[] = {0.34f, 0.50f, 0.60f, 0.71f, 0.82f};   // right edges, of rw
    float y = c.y + 44;
    DrawText(T("Design"), (int)rx, (int)y, 14, kDim);
    const char* heads[] = {"", "Class", "Each", "Total", "Turns"};
    for (int i = 1; i < 5; ++i) right(T(heads[i]), rx + rw * cols[i], y, 14, kDim);
    y += 24;

    const auto dit = m_countryAirDesigns.find(cid);
    const std::vector<odair::Design> none;
    const std::vector<odair::Design>& designs = dit == m_countryAirDesigns.end() ? none : dit->second;
    const float dh = 50, bottom = c.y + c.height;
    const bool again = m_airLastOrder.designId > 0 && airDesign(cid, m_airLastOrder.designId);
    const Rectangle shop{rx, y, rw, std::min(std::max(1.0f, (float)designs.size()) * dh, (bottom - y) * 0.56f)};
    sheetScroll(shop, designs.size() * dh, m_sheetScroll[1]);
    const float shopW = rw - (designs.size() * dh > shop.height ? 14 : 0);
    if (designs.empty()) DrawText(T("No designs yet: make one on the Aircraft page."), (int)rx, (int)y + 10, 17, kDim);
    BeginScissorMode((int)shop.x, (int)shop.y, (int)shop.width, (int)shop.height);
    int order = 0;
    for (size_t i = 0; i < designs.size(); ++i) {
        const odair::Design& d = designs[i];
        const float ry = shop.y + i * dh - m_sheetScroll[1];
        if (ry > shop.y + shop.height || ry + dh < shop.y) continue;
        const odair::Stats s = odair::designStats(d);
        float total = 0;
        const std::string why = airOrderProblem(cid, d.id, m_airOrderQty, m_airOrderField, &total);
        const float ty = ry + (why.empty() ? 15 : 7);
        fitted(d.name, rx, ty, rw * cols[0] - 10, 18, kInk);
        right(T(odair::className(s.cls)), rx + rw * cols[1], ty + 1, 16, kDim);
        right(TextFormat("%.0f", s.cost), rx + rw * cols[2], ty, 18, kInk);
        right(TextFormat("%.0f", total), rx + rw * cols[3], ty, 18, WHITE);
        right(TextFormat("%d", odair::orderTurns(s.buildTurns, m_airOrderQty)), rx + rw * cols[4], ty, 18, kInk);
        int more = 0;   // the one refusal with a number in it
        const bool numbered = std::sscanf(why.c_str(), "Room for %d more", &more) == 1;
        if (!why.empty()) fitted(numbered ? TextFormat(T("Room for %d more there"), more) : T(why.c_str()), rx, ry + 29, rw * 0.82f, 14, bad, 10);
        const float bx = rx + rw * 0.85f;
        if (sheetButton({bx, ry + 8, rx + shopW - bx, 34}, T("Order"), why.empty(), false, 17, &shop)) order = d.id;
        DrawRectangleRec({rx, ry + dh - 1, shopW, 1}, kRule);
    }
    EndScissorMode();
    if (order && queueAirOrder(cid, order, m_airOrderQty, m_airOrderField)) {
        m_airLastOrder.designId = order;
        m_airLastOrder.qty = m_airOrderQty;
        m_airLastOrder.pid = m_airOrderField;
        Audio::get().playSfx("confirm");
    }
    y = shop.y + shop.height + 28;

    // ── Based at the chosen field: rebase and scrap ──
    //
    // The chosen airfield is "Deliver to" for production and "from" here, so
    // a rebase needs a destination of its own: one cycler for the section,
    // and the Quantity above for how many. A player asked how to move
    // aircraft between airfields and whether they could be scrapped.
    {
        std::vector<int> others;
        for (int pid : fields) if (pid != m_airOrderField) others.push_back(pid);
        if (std::find(others.begin(), others.end(), m_airRebaseTo) == others.end())
            m_airRebaseTo = others.empty() ? 0 : others[0];
        fitted(std::string(T("Based at")) + " " + place(m_airOrderField), rx, y, rw * 0.45f, 22, WHITE);
        if (!others.empty()) {
            const int at = (int)(std::find(others.begin(), others.end(), m_airRebaseTo) - others.begin());
            const float nw = std::min(rw * 0.30f, 260.0f), x2 = rx + rw - 36, x1 = x2 - nw - 40;
            if (sheetButton({x1, y - 4, 36, 30}, "<", others.size() > 1, false, 16)) {
                m_airRebaseTo = others[(size_t)((at + (int)others.size() - 1) % (int)others.size())];
                Audio::get().playSfx("click_light");
            }
            if (sheetButton({x2, y - 4, 36, 30}, ">", others.size() > 1, false, 16)) {
                m_airRebaseTo = others[(size_t)((at + 1) % (int)others.size())];
                Audio::get().playSfx("click_light");
            }
            const std::string to = place(m_airRebaseTo);
            const float tw = std::min(nw, (float)MeasureText(to.c_str(), 16));
            fitted(to, x1 + 40 + (nw - tw) / 2, y + 2, nw, 16, kInk);
            right(T("Rebase to"), x1 - 10, y + 2, 16, kDim);
        }
        DrawRectangleRec({rx, y + 34, rw, 2}, kEdge);
        y += 36;
        std::vector<odair::Squadron> here;
        if (auto it = m_provinceAircraft.find(m_airOrderField); it != m_provinceAircraft.end())
            for (const odair::Squadron& q : it->second)
                if (q.countryId == cid && q.count > 0) here.push_back(q);
        const float bh = 50;
        if (here.empty()) {
            DrawText(T("None yet."), (int)rx, (int)y + 10, 17, kDim);
            y += 40;
        } else {
            const Rectangle box{rx, y, rw, std::min(here.size() * bh, std::max(bh, (bottom - y) * 0.45f))};
            sheetScroll(box, here.size() * bh, m_sheetScroll[3]);
            const float bw2 = rw - (here.size() * bh > box.height ? 14 : 0);
            BeginScissorMode((int)box.x, (int)box.y, (int)box.width, (int)box.height);
            struct { int kind = 0, design = 0, qty = 0; } act;   // 1 rebase, 2 scrap
            for (size_t i = 0; i < here.size(); ++i) {
                const odair::Squadron& q = here[i];
                const float ry = box.y + i * bh - m_sheetScroll[3];
                if (ry > box.y + box.height || ry + bh < box.y) continue;
                const odair::Design* d = airDesign(cid, q.designId);
                const int free = aircraftAvailable(m_airOrderField, cid, q.designId);
                const int n = std::min(m_airOrderQty, free);
                const std::string why = n <= 0 ? std::string("No aircraft free")
                                      : m_airRebaseTo <= 0 ? std::string("Pick another airfield")
                                      : airRebaseProblem(cid, m_airOrderField, q.designId, n, m_airRebaseTo);
                const std::string what =
                    free < q.count ? std::string(TextFormat(T("%d %s (%d on missions)"), q.count,
                                                            d ? d->name.c_str() : "?", q.count - free))
                                   : std::string(TextFormat("%d %s", q.count, d ? d->name.c_str() : "?"));
                const float ty = ry + (why.empty() ? 15 : 7);
                fitted(what, rx, ty, rw * 0.50f, 18, kInk);
                int more = 0;
                const bool numbered = std::sscanf(why.c_str(), "Room for %d more", &more) == 1;
                if (!why.empty())
                    fitted(numbered ? TextFormat(T("Room for %d more there"), more) : T(why.c_str()), rx, ry + 29,
                           rw * 0.55f, 14, bad, 10);
                const float sx = rx + bw2 - rw * 0.15f, gx = sx - 8 - rw * 0.27f;
                if (sheetButton({gx, ry + 8, rw * 0.27f, 34},
                                TextFormat(T("Rebase %d to %s"), std::max(n, 0), place(m_airRebaseTo).c_str()),
                                why.empty(), false, 15, &box))
                    act = {1, q.designId, n};
                if (sheetButton({sx, ry + 8, rx + bw2 - sx, 34}, TextFormat(T("Scrap %d"), std::max(n, 0)), n > 0,
                                false, 15, &box))
                    act = {2, q.designId, n};
                DrawRectangleRec({rx, ry + bh - 1, bw2, 1}, kRule);
            }
            EndScissorMode();
            // After the walk: both change the list just drawn.
            if (act.kind == 1 && rebaseAircraft(cid, m_airOrderField, act.design, act.qty, m_airRebaseTo))
                Audio::get().playSfx("confirm");
            if (act.kind == 2 && scrapAircraft(cid, m_airOrderField, act.design, act.qty) > 0)
                Audio::get().playSfx("confirm");
            y = box.y + box.height + 28;
        }
    }

    // ── On order ──
    DrawText(T("On order"), (int)rx, (int)y, 22, WHITE);
    if (again) {
        const std::string t = TextFormat(T("Same again: %d x %s to %s"), m_airLastOrder.qty,
                                         airDesign(cid, m_airLastOrder.designId)->name.c_str(), place(m_airLastOrder.pid).c_str());
        const float bw = std::min(rw * 0.7f, MeasureText(t.c_str(), 16) + 32.0f);
        if (sheetButton({rx + rw - bw, y - 6, bw, 32}, t.c_str(),
                        airOrderProblem(cid, m_airLastOrder.designId, m_airLastOrder.qty, m_airLastOrder.pid).empty(), false, 16) &&
            queueAirOrder(cid, m_airLastOrder.designId, m_airLastOrder.qty, m_airLastOrder.pid))
            Audio::get().playSfx("confirm");
    }
    DrawRectangleRec({rx, y + 34, rw, 2}, kEdge);
    y += 36;
    const float oh = 42;
    const Rectangle queue{rx, y, rw, std::max(oh, bottom - y)};
    int orders = 0;
    for (const odair::Order& o : m_airOrders) orders += o.countryId == cid;
    if (!orders) { DrawText(T("Nothing on order."), (int)rx, (int)y + 12, 17, kDim); return; }
    sheetScroll(queue, orders * oh, m_sheetScroll[2]);
    const float qw = rw - (orders * oh > queue.height ? 14 : 0);
    BeginScissorMode((int)queue.x, (int)queue.y, (int)queue.width, (int)queue.height);
    int cancel = 0, row = 0;
    for (const odair::Order& o : m_airOrders) {
        if (o.countryId != cid) continue;
        const float ry = y + row++ * oh - m_sheetScroll[2];
        if (ry > queue.y + queue.height || ry + oh < queue.y) continue;
        const odair::Design* d = airDesign(cid, o.designId);
        const odair::Structure* st = airStructureAt(o.pid);
        const bool waits = st && !odair::usable(*st);
        fitted(o.fromPid > 0 ? std::string(TextFormat(T("%d x %s rebasing from %s to %s"), o.quantity,
                                                     d ? d->name.c_str() : "?", place(o.fromPid).c_str(), place(o.pid).c_str()))
                             : std::string(TextFormat(T("%d x %s to %s"), o.quantity, d ? d->name.c_str() : "?", place(o.pid).c_str())),
               rx, ry + 12, rw * 0.46f, 17, kInk);
        fitted(waits ? std::string(T("paused: airfield out of service")) : std::string(TextFormat(T("%d turns left"), o.turnsLeft)),
               rx + rw * 0.49f, ry + 13, rw * 0.27f, 16, waits ? bad : kDim);
        const float bx = rx + rw * 0.78f;
        if (sheetButton({bx, ry + 5, rx + qw - bx, 31},
                        o.fromPid > 0 ? T("Recall") : TextFormat(T("Cancel (+%.0f)"), o.paid), true, false, 16, &queue))
            cancel = o.id;
        DrawRectangleRec({rx, ry + oh - 1, qw, 1}, kRule);
    }
    EndScissorMode();
    if (cancel > 0) cancelAirOrder(cid, cancel);   // after the walk: it erases from the list
}
