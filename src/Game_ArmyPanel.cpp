// The Army screen (sidebar tab 6): what the forces cost, what is being paid,
// and the slider between the two for each branch.
//
// ── WHY THE BILL COMES FIRST ──
//
// A budget slider means nothing without the bill it is a share of. So each
// branch opens with what it NEEDS, itemised -- men by kind at the per-man rate,
// hulls by type at their running cost -- and only then the slider, and under
// the slider exactly what the chosen share does. The numbers are read from
// computeCountryIncome and src/MilitaryBudget.h, the same ones the turn uses,
// so the screen cannot promise something the turn does not do.

#include "Game.h"

#include "GameInternals.h"
#include "i18n/Text.h"

#include <algorithm>
#include <cmath>
#include <map>

namespace {

std::string compactCount(long long n) {
    if (n >= 1000000) return TextFormat("%.2fM", (double)n / 1e6);
    if (n >= 10000)   return TextFormat("%.0fk", (double)n / 1e3);
    return TextFormat("%lld", n);
}

constexpr int kTrackH = 10;

}  // namespace

void Game::drawArmyPanel() {
    if (!m_inArmyPanel) return;
    if (sheetsOn()) { drawArmySheet(); return; }
    const int cid = m_playerCountryId;
    const Color accent = hexToColor(m_config.accent());
    const Vector2 mouse = getMouse();
    const bool click = IsMouseButtonReleased(MOUSE_BUTTON_LEFT);
    const Color dim{150, 158, 175, 255};
    const Color body{215, 215, 228, 255};

    DrawRectangle(0, 0, m_screenW, m_screenH, Color{0, 0, 0, 200});

    const int panelW = std::min(920, m_screenW - 60);
    const int x0 = (m_screenW - panelW) / 2;
    int y = 40;

    DrawText(T("Army"), x0, y, 28, accent);
    y += 38;

    // Close, in the corner every other full-screen panel puts it.
    {
        const Rectangle close{(float)(m_screenW - 44), 8, 36, 36};
        const bool hov = CheckCollisionPointRec(mouse, close);
        DrawRectangleRounded(close, 0.2f, 6, {60, 60, 70, 180});
        DrawRectangleRoundedLines(close, 0.2f, 6, hov ? RED : Color{180, 180, 180, 200});
        const int xw = MeasureText("X", 20);
        DrawText("X", (int)(close.x + close.width / 2 - xw / 2), 12, 20,
                 hov ? RED : Color{180, 180, 180, 200});
        if (click && hov) {
            m_inArmyPanel = false;
            m_armyBudgetDrag = -1;
            m_activeSidebarTab = 0;
            if (m_renderer) m_renderer->setPaused(false);
            return;
        }
    }
    DrawText(T("ESC to close"), m_screenW - 140, 55, 14, Color{120, 120, 140, 150});

    if (cid <= 0 || cid == SPC_CID) {
        DrawText(T("A spectator has no army to pay."), x0, y + 10, 18, dim);
        return;
    }

    const CountryIncomeSnapshot cs = computeCountryIncome(cid);

    // ── PAGES ── budgets, then the two air pages (src/Game_AirPanel.cpp).
    {
        const char* pages[] = {T("Budgets"), T("Aircraft"), T("Production")};
        int tx = x0;
        for (int i = 0; i < 3; ++i) {
            const int tw = MeasureText(pages[i], 16) + 28;
            const Rectangle r{(float)tx, (float)y, (float)tw, 28};
            const bool on = m_armyPanelTab == i;
            const bool hov = CheckCollisionPointRec(mouse, r);
            DrawRectangleRounded(r, 0.2f, 6, on ? Color{60, 60, 80, 220} : hov ? Color{45, 45, 62, 200}
                                                                             : Color{32, 32, 48, 180});
            if (on) DrawRectangleRoundedLines(r, 0.2f, 6, accent);
            DrawText(pages[i], tx + 14, y + 6, 16, on ? accent : LIGHTGRAY);
            if (click && hov && !on && m_armyBudgetDrag < 0) {
                m_armyPanelTab = i;
                m_armyPanelScroll = 0;
                Audio::get().playSfx("tab_switch");
            }
            tx += tw + 8;
        }
        y += 40;
    }
    if (m_armyPanelTab == 0) {
        DrawText(T("Pay your forces less than they need and they fall apart; pay them more and they get better."),
                 x0, y, 15, Color{200, 190, 150, 255});
        y += 30;
    }

    // ── THE BODY SCROLLS; THE HEADER DOES NOT ──
    //
    // Three branches do not fit a 900-point window. The wheel moves the body,
    // clipped under the header, and the range is last frame's content height
    // -- this is immediate mode, so the height is only known once drawn.
    const int clipTop = y;
    {
        const float wheel = m_armyBudgetDrag < 0 ? odMouseWheel() : 0.0f;
        if (wheel != 0.0f) m_armyPanelScroll -= (int)(wheel * 40.0f);
        const int maxScroll = std::max(0, m_armyPanelContentH - (m_screenH - clipTop - 20));
        m_armyPanelScroll = std::clamp(m_armyPanelScroll, 0, maxScroll);
    }
    y -= m_armyPanelScroll;
    BeginScissorMode(0, clipTop, m_screenW, m_screenH - clipTop);

    if (m_armyPanelTab == 1 || m_armyPanelTab == 2) {
        y = m_armyPanelTab == 1 ? drawAirDesignPage(x0, y, panelW, clipTop)
                                : drawAirProductionPage(x0, y, panelW, clipTop);
        EndScissorMode();
        m_armyPanelContentH = (y + m_armyPanelScroll) - clipTop;
        return;
    }

    // ── ONE SLIDER, SHARED BY BOTH BRANCHES ──
    //
    // Returns the funding shown, which while dragging is the live value. The
    // budget is written as the handle moves, so the bill and the effects
    // under it update with it -- a slider whose consequences only appear
    // after release is a slider nobody can aim.
    auto slider = [&](int branch, int sy) -> float {
        float f = militaryFunding(cid, branch);
        const int tx = x0 + 210, tw = panelW - 360;
        const Rectangle track{(float)tx, (float)(sy + 8), (float)tw, (float)kTrackH};
        const Rectangle hit{track.x - 10, track.y - 12, track.width + 20, track.height + 24};
        // Not through the header: a track scrolled up under it is hidden there.
        if (m_armyBudgetDrag < 0 && IsMouseButtonPressed(MOUSE_BUTTON_LEFT) &&
            mouse.y >= clipTop && CheckCollisionPointRec(mouse, hit))
            m_armyBudgetDrag = branch;
        if (m_armyBudgetDrag == branch) {
            if (IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
                const float t = std::clamp((mouse.x - track.x) / track.width, 0.0f, 1.0f);
                setMilitaryFunding(cid, branch,
                                   odmil::kFundingMin + t * (odmil::kFundingMax - odmil::kFundingMin));
                f = militaryFunding(cid, branch);
            } else {
                m_armyBudgetDrag = -1;
            }
        }
        const float t = (f - odmil::kFundingMin) / (odmil::kFundingMax - odmil::kFundingMin);
        const float mid = track.x + track.width * 0.5f;
        DrawRectangleRounded(track, 0.5f, 6, Color{50, 50, 64, 230});
        // The fill runs from 100% towards the handle: red for a shortfall,
        // green for a surplus, nothing at all at exactly the bill.
        const float hx = track.x + track.width * t;
        if (f < 1.0f)
            DrawRectangleRec({hx, track.y, mid - hx, track.height}, Color{170, 70, 60, 230});
        else if (f > 1.0f)
            DrawRectangleRec({mid, track.y, hx - mid, track.height}, Color{70, 150, 90, 230});
        DrawRectangle((int)mid - 1, (int)track.y - 4, 2, kTrackH + 8, Color{200, 200, 210, 200});
        const bool hov = CheckCollisionPointRec(mouse, hit) || m_armyBudgetDrag == branch;
        DrawCircleV({hx, track.y + track.height / 2}, hov ? 10.0f : 8.0f, hov ? WHITE : accent);
        DrawText("50%", (int)track.x - 40, sy + 5, 14, dim);
        DrawText("150%", (int)(track.x + track.width) + 10, sy + 5, 14, dim);
        const std::string pct = TextFormat("%.0f%%", f * 100.0f);
        DrawText(pct.c_str(), x0 + panelW - 70, sy + 2, 20,
                 f < 1.0f ? Color{230, 130, 110, 255} : f > 1.0f ? Color{130, 220, 150, 255} : RAYWHITE);
        // Snap back to exactly 100% -- the one value that is the old game.
        const Rectangle reset{(float)(tx + tw / 2 - 28), (float)(sy + 32), 56.0f, 18.0f};
        if (f != 1.0f) {
            const bool rh = CheckCollisionPointRec(mouse, reset);
            DrawText(T("reset"), (int)reset.x + 10, (int)reset.y + 2, 13, rh ? WHITE : dim);
            if (click && rh && mouse.y >= clipTop && m_armyBudgetDrag < 0) setMilitaryFunding(cid, branch, 1.0f);
        }
        return f;
    };

    // ═══ ARMY ═══════════════════════════════════════════════════════════════
    DrawText(T("Land forces"), x0, y, 20, RAYWHITE);
    y += 28;
    {
        long long men[TROOP_TYPE_COUNT] = {};
        long long total = 0;
        for (const auto& [pid, units] : m_provinceArmies)
            for (const ArmyUnit& u : units)
                if (u.countryId == cid && u.count > 0) {
                    men[(int)u.type < (int)TROOP_TYPE_COUNT ? (int)u.type : 0] += u.count;
                    total += u.count;
                }
        const long long inBattle = battleTroops(cid);
        const float mod = maintenanceCostMod(getTotalEffect("maintenanceCostPct", cid));
        const float per10k = 0.01f * mod;

        // The bill, itemised. Every kind of soldier is paid the same per man
        // today; the column is there so that stays visible rather than assumed.
        const int c1 = x0 + 12, c2 = x0 + 260, c3 = x0 + 420, c4 = x0 + 600;
        DrawText(T("Kind"), c1, y, 14, dim);
        DrawText(T("Men"), c2, y, 14, dim);
        DrawText(T("Per 10,000 men"), c3, y, 14, dim);
        DrawText(T("Per turn"), c4, y, 14, dim);
        y += 20;
        for (int t = 0; t < (int)TROOP_TYPE_COUNT; ++t) {
            if (men[t] <= 0) continue;
            DrawText(T(TROOP_TYPES[t].name), c1, y, 16, body);
            DrawText(compactCount(men[t]).c_str(), c2, y, 16, body);
            DrawText(TextFormat("%.4f", per10k), c3, y, 16, body);
            DrawText(TextFormat("%.2f", men[t] / 10000.0f * per10k), c4, y, 16, body);
            y += 20;
        }
        if (inBattle > 0) {
            DrawText(T("In battle"), c1, y, 16, body);
            DrawText(compactCount(inBattle).c_str(), c2, y, 16, body);
            DrawText(TextFormat("%.4f", per10k), c3, y, 16, body);
            DrawText(TextFormat("%.2f", inBattle / 10000.0f * per10k), c4, y, 16, body);
            y += 20;
        }
        if (total + inBattle <= 0) {
            DrawText(T("No men under arms."), c1, y, 16, dim);
            y += 20;
        }
        if (mod != 1.0f) {
            DrawText(TextFormat(T("Maintenance modifiers from research and doctrines: %+.0f%%"),
                                (mod - 1.0f) * 100.0f),
                     c1, y, 14, dim);
            y += 18;
        }
        DrawText(TextFormat(T("Required %.2f a turn, paying %.2f"), cs.armyRequired, cs.armyExpenses),
                 c1, y + 2, 16, RAYWHITE);
        y += 28;

        DrawText(T("Army budget"), x0 + 12, y + 2, 16, body);
        const float f = slider(odmil::BRANCH_ARMY, y);
        y += 50;

        if (f < 1.0f) {
            const float rate = odmil::desertionRate(f, getTotalEffect("desertionPct", cid));
            DrawText(TextFormat(T("Underpaid: about %.1f%% of your men desert each turn (~%s next turn)."),
                                rate * 100.0f,
                                compactCount((long long)(total * rate)).c_str()),
                     x0 + 12, y, 15, Color{230, 140, 120, 255});
            y += 20;
            DrawText(T("Deserters go home, and the provinces they leave grow restless."),
                     x0 + 12, y, 14, dim);
            y += 20;
        } else if (f > 1.0f) {
            DrawText(TextFormat(T("Overpaid: %+.1f%% attack, %+.1f%% defence, %+.1f%% recruitable manpower."),
                                militaryFundingEffect("armyAtkPct", cid),
                                militaryFundingEffect("armyDefPct", cid),
                                militaryFundingEffect("conscriptionPct", cid)),
                     x0 + 12, y, 15, Color{140, 220, 160, 255});
            y += 20;
            DrawText(T("Military doctrines decide which of the three a surplus buys most of."),
                     x0 + 12, y, 14, dim);
            y += 20;
        } else {
            DrawText(T("Paid exactly what it needs: no desertion, no bonus."), x0 + 12, y, 15, dim);
            y += 20;
        }
        auto dl = m_countryDesertersLastTurn.find(cid);
        if (dl != m_countryDesertersLastTurn.end() && dl->second > 0) {
            DrawText(TextFormat(T("Last turn %s men deserted."), compactCount(dl->second).c_str()),
                     x0 + 12, y, 14, Color{230, 140, 120, 255});
            y += 18;
        }
    }
    y += 20;

    // ═══ NAVY ═══════════════════════════════════════════════════════════════
    DrawText(T("Navy"), x0, y, 20, RAYWHITE);
    y += 28;
    {
        struct Hull { int n = 0; long long crew = 0; float cost = 0; int damaged = 0; };
        std::map<std::string, Hull> hulls;   // ordered, so the rows do not shuffle
        const float navyMod = navyCostMod(getTotalEffect("navyCostPct", cid)) *
                              maintenanceCostMod(getTotalEffect("maintenanceCostPct", cid));
        for (const NavyShip& s : m_ships) {
            if (s.countryId != cid || s.health <= 0) continue;
            Hull& h = hulls[s.type];
            ++h.n;
            h.crew += s.crew;
            h.cost += shipUpkeep(s.type, s.crew) * navyMod;
            if (s.health < odmil::kHealthMax) ++h.damaged;
        }
        const int c1 = x0 + 12, c2 = x0 + 260, c3 = x0 + 420, c4 = x0 + 600;
        DrawText(T("Hull"), c1, y, 14, dim);
        DrawText(T("Ships"), c2, y, 14, dim);
        DrawText(T("Damaged"), c3, y, 14, dim);
        DrawText(T("Per turn"), c4, y, 14, dim);
        y += 20;
        if (hulls.empty()) {
            DrawText(T("No ships."), c1, y, 16, dim);
            y += 20;
        }
        for (const auto& [type, h] : hulls) {
            std::string name = type;
            if (!name.empty()) name[0] = (char)std::toupper((unsigned char)name[0]);
            DrawText(T(name.c_str()), c1, y, 16, body);
            DrawText(TextFormat("%d", h.n), c2, y, 16, body);
            DrawText(TextFormat("%d", h.damaged), c3, y, 16, h.damaged ? Color{230, 170, 110, 255} : body);
            DrawText(TextFormat("%.2f", h.cost), c4, y, 16, body);
            y += 20;
        }
        DrawText(TextFormat(T("Required %.2f a turn, paying %.2f"), cs.navyRequired, cs.navyExpenses),
                 c1, y + 2, 16, RAYWHITE);
        y += 28;

        DrawText(T("Navy budget"), x0 + 12, y + 2, 16, body);
        const float f = slider(odmil::BRANCH_NAVY, y);
        y += 50;

        if (f < 1.0f) {
            DrawText(T("Underfunded: after a few turns without maintenance each hull starts to wear, "
                       "faster the bigger the shortfall."),
                     x0 + 12, y, 15, Color{230, 140, 120, 255});
            y += 20;
            DrawText(T("Wear never sinks a ship, but it can leave one at 1 health."), x0 + 12, y, 14, dim);
            y += 20;
        } else if (f > 1.0f) {
            DrawText(TextFormat(T("Overfunded: %+.1f%% damage dealt, and ships repair in friendly ports."),
                                militaryFundingEffect("navyAtkPct", cid)),
                     x0 + 12, y, 15, Color{140, 220, 160, 255});
            y += 20;
            DrawText(T("A ship repairs after 2 turns within reach of your or an ally's port. "
                       "Level 1 ports fix boats, level 2 everything but carriers, level 3 anything."),
                     x0 + 12, y, 14, dim);
            y += 20;
        } else {
            DrawText(T("Paid exactly what it needs: no wear, no repairs."), x0 + 12, y, 15, dim);
            y += 20;
        }
    }
    y += 20;

    // ═══ AIR ════════════════════════════════════════════════════════════════
    //
    // Airfields and AA sites (src/AirStructures.h). The slider is shown even
    // with nothing built, because "what would this cost me" is asked before
    // the first one goes up -- but it says plainly that it does nothing yet.
    DrawText(T("Air force"), x0, y, 20, RAYWHITE);
    y += 28;
    {
        int n[3][odair::kMaxLevel + 1] = {};
        int damaged = 0, broken = 0;
        for (const auto& [pid, st] : m_provinceAir) {
            if (st.kind == odair::NONE) continue;
            const Province* p = m_provinces.getProvinceById(pid);
            if (!p || p->countryId != cid) continue;
            n[st.kind][std::clamp(st.level, 0, odair::kMaxLevel)]++;
            if (st.damage > 0.0f) ++damaged;
            if (!odair::usable(st)) ++broken;
        }
        const int airfields = n[odair::AIRFIELD][1] + n[odair::AIRFIELD][2] + n[odair::AIRFIELD][3];
        const int aaSites = n[odair::AA][1] + n[odair::AA][2] + n[odair::AA][3];
        if (airfields + aaSites == 0) {
            DrawText(T("No airfields or AA sites. Build them from the Air view (bottom bar) once researched."),
                     x0 + 12, y, 15, dim);
            y += 22;
        } else {
            DrawText(TextFormat(T("Airfields: %d (I: %d, II: %d, III: %d)"), airfields,
                                n[odair::AIRFIELD][1], n[odair::AIRFIELD][2], n[odair::AIRFIELD][3]),
                     x0 + 12, y, 16, body);
            y += 20;
            DrawText(TextFormat(T("AA sites: %d (I: %d, II: %d, III: %d)"), aaSites,
                                n[odair::AA][1], n[odair::AA][2], n[odair::AA][3]),
                     x0 + 12, y, 16, body);
            y += 20;
            if (damaged > 0) {
                DrawText(TextFormat(T("%d damaged, %d out of service"), damaged, broken),
                         x0 + 12, y, 15, broken ? Color{230, 130, 110, 255} : Color{230, 190, 120, 255});
                y += 20;
            }
            DrawText(TextFormat(T("Required %.2f a turn, paying %.2f"), cs.airRequired, cs.airExpenses),
                     x0 + 12, y + 2, 16, RAYWHITE);
            y += 28;
        }

        DrawText(T("Air budget"), x0 + 12, y + 2, 16, body);
        const float f = slider(odmil::BRANCH_AIR, y);
        y += 50;
        if (f < 1.0f) {
            DrawText(TextFormat(T("Underfunded: airfields and AA sites take %.0f%% damage a turn. "
                                  "At 50%% damage they stop working."),
                                odair::budgetWear(f) * 100.0f),
                     x0 + 12, y, 15, Color{230, 140, 120, 255});
        } else if (f > 1.0f) {
            DrawText(TextFormat(T("Overfunded: damaged airfields and AA sites repair %.0f%% a turn."),
                                odair::budgetHeal(f) * 100.0f),
                     x0 + 12, y, 15, Color{140, 220, 160, 255});
        } else {
            DrawText(T("Paid exactly what it needs: no wear, no repairs."), x0 + 12, y, 15, dim);
        }
        y += 20;
    }
    EndScissorMode();
    m_armyPanelContentH = (y + m_armyPanelScroll) - clipTop;
}
