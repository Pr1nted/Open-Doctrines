// Research as a sheet: the tree on the left with its column names pinned above
// it, and the programme -- points, budget, the groups, and what the pointer is
// on -- down the right. The old panel's drawing is drawResearchTab.

#include "Game.h"
#include "Sheet.h"
#include "Theme.h"   // force-included in the client, not the server
#include "GameInternals.h"
#include "Audio.h"
#include "Palette.h"
#include "i18n/Locale.h"

#include <algorithm>
#include <cmath>
#include <functional>

using namespace odSheet;

namespace {
const Color kGold{214, 178, 84, 255}, kOff{130, 140, 156, 255};
constexpr float kNodeW = 172, kNodeH = 66, kSide = 14, kColGap = 48;   // at zoom 1
constexpr float kHeadH = 44;
}  // namespace

void Game::closeResearch() {
    m_inResearch = false;
    m_inPolitics = false;
    m_activeSidebarTab = 0;
    m_researchShareDrag = -1;
    m_draggingResearchAlloc = false;
    m_researchPress = {-1, -1};
    if (m_renderer) m_renderer->setPaused(false);
}

void Game::drawResearchSheet() {
    std::vector<const char*> tabs = {"Buildings", "Efficiency", "Army", "Formations", "Population", "Monuments", "Misc", "Air"};
    static const char* keys[] = {"buildings", "efficiency", "army", "formations", "population", "monuments", "misc", "air", "intelligence"};
    if (m_fogOfWar) tabs.push_back("Intelligence");
    if (m_researchTab < 0 || m_researchTab >= (int)tabs.size()) m_researchTab = 0;
    const GameSheet s = drawGameSheet("Research", tabs, m_researchTab);
    if (s.closed) { Audio::get().playSfx("back"); closeResearch(); return; }
    if (s.tab >= 0) { m_researchTab = s.tab; return; }

    const float w = s.content.x * 2 + s.content.width, top = s.content.y - 27;
    const float railW = std::clamp(std::floor(w * 0.27f), 320.0f, 420.0f);
    drawResearchTree({0, top, w - railW, m_screenH - top}, keys[m_researchTab]);
    drawResearchRail({w - railW, top, railW, m_screenH - top});
}

void Game::drawResearchTree(Rectangle area, const char* category) {
    const Vector2 mouse = getMouse();
    const Color accent = hexToColor(m_config.accent());
    std::vector<int> mine;
    std::unordered_map<std::string, int> at;
    struct Column { std::string id; float x0, x1, step, at, w, down; };
    std::vector<Column> cols;
    float y0 = 1e9f, y1 = -1e9f;
    for (int i = 0; i < (int)m_researchNodes.size(); ++i) {
        const ResearchNode& n = m_researchNodes[i];
        if (n.category != category) continue;
        mine.push_back(i);
        at[n.id] = i;
        y0 = std::min(y0, n.posY); y1 = std::max(y1, n.posY + kNodeH);
        auto c = std::find_if(cols.begin(), cols.end(), [&](const Column& k) { return k.id == n.subcategory; });
        if (c == cols.end()) cols.push_back({n.subcategory, n.posX, n.posX, 1e9f, 0, 0, 0});
        else { c->x0 = std::min(c->x0, n.posX); c->x1 = std::max(c->x1, n.posX); }
    }
    // The rows are the tree's own; its columns are closed up, so siblings stand
    // a gap apart instead of wherever the definition left them, and the nodes
    // can be drawn large enough to read.
    std::sort(cols.begin(), cols.end(), [](const Column& a, const Column& b) { return a.x0 < b.x0; });
    // A wide, shallow tree (Air) goes on a second row of columns rather than
    // shrinking until nothing on it can be read.
    const Rectangle view{area.x, area.y + kHeadH, area.width, area.height - kHeadH};
    const float mx = 40, my = 28, room = (view.width - 2 * mx) / 0.85f, depth = y1 - y0 + 84;
    const bool wraps = depth < 620;
    const float x0 = 0;
    float x1 = 0, next = 0, down = 0;
    for (Column& c : cols) {
        for (int i : mine)
            for (int k : mine) {
                const ResearchNode &a = m_researchNodes[i], &b = m_researchNodes[k];
                if (a.subcategory == c.id && b.subcategory == c.id && b.posX > a.posX && std::fabs(a.posY - b.posY) < kNodeH)
                    c.step = std::min(c.step, b.posX - a.posX);
            }
        const float scale = c.step < 1e8f ? (kNodeW + kSide) / c.step : 1;
        c.step = scale;
        c.w = (c.x1 - c.x0) * scale + kNodeW;
        if (wraps && next > 0 && next + c.w > room) { next = 0; down += depth; }
        c.at = next;
        c.down = down;
        next = c.at + c.w + kColGap;
        x1 = std::max(x1, c.at + c.w);
    }
    y1 += down;
    auto wy = [&](const ResearchNode& n) {
        for (const Column& c : cols) if (c.id == n.subcategory) return n.posY + c.down;
        return n.posY;
    };
    auto wx = [&](const ResearchNode& n) {
        for (const Column& c : cols) if (c.id == n.subcategory) return c.at + (n.posX - c.x0) * c.step;
        return 0.0f;
    };
    m_researchHoveredNode = -1;
    if (mine.empty()) {
        DrawText(T("No research trees in this category"), 40, (int)area.y + 40, 18, kDim);
        return;
    }

    // Opening a tree shows all of its width, and as much of its height from
    // where this country has got to.
    if (const int key = m_researchTab * 100000 + (int)view.width * 10 + (view.height > 600); key != m_researchFitKey) {
        m_researchFitKey = key;
        m_researchZoom = std::clamp((view.width - 2 * mx) / (x1 - x0), 0.6f, 1.15f);
        float front = y1;
        for (int i : mine)
            if (const ResearchNode& n = m_researchNodes[i]; !n.researched && (n.inProgress || n.isAvailable(m_researchNodes)))
                front = std::min(front, wy(n));
        if (front >= y1) front = y0;   // nothing open here yet: from the top
        m_researchCamX = mx - x0 * m_researchZoom;
        m_researchCamY = view.y + my - (front - 110.0f) * m_researchZoom;
    }

    // ── Drag to move, wheel to zoom about the pointer ──
    const bool over = !m_paused && CheckCollisionPointRec(mouse, area) && !tutorialBlocksInput(mouse);
    if (over && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
        m_researchPress = mouse;
        m_researchDragPrevX = (int)mouse.x; m_researchDragPrevY = (int)mouse.y;
        m_researchDragging = false;
    }
    const bool held = m_researchPress.x >= 0;
    if (held && IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
        if (std::hypot(mouse.x - m_researchPress.x, mouse.y - m_researchPress.y) > 6) m_researchDragging = true;
        if (m_researchDragging) {
            m_researchCamX += mouse.x - m_researchDragPrevX;
            m_researchCamY += mouse.y - m_researchDragPrevY;
        }
        m_researchDragPrevX = (int)mouse.x; m_researchDragPrevY = (int)mouse.y;
    }
    const bool clicked = held && over && !m_researchDragging && IsMouseButtonReleased(MOUSE_BUTTON_LEFT);
    if (!IsMouseButtonDown(MOUSE_BUTTON_LEFT)) { m_researchPress = {-1, -1}; m_researchDragging = false; }
    if (const float wheel = over ? odMouseWheel() : 0.0f; wheel != 0) {
        const float was = m_researchZoom;
        m_researchZoom = std::clamp(was * (wheel > 0 ? 1.15f : 1 / 1.15f), 0.5f, 2.0f);
        m_researchCamX = mouse.x - (mouse.x - m_researchCamX) * m_researchZoom / was;
        m_researchCamY = mouse.y - (mouse.y - m_researchCamY) * m_researchZoom / was;
    }
    const float z = m_researchZoom;
    auto hold = [&](float cam, float lo, float hi, float from, float size, float margin) {
        const float start = from + margin - lo * z, end = from + size - margin - hi * z;
        return end >= start ? start : std::clamp(cam, end, start);   // it fits: it stays put
    };
    m_researchCamX = hold(m_researchCamX, x0, x1, view.x, view.width, mx);
    m_researchCamY = hold(m_researchCamY, y0, y1, view.y, view.height, my);
    auto X = [&](float x) { return std::floor(x * z + m_researchCamX); };
    auto Y = [&](float y) { return std::floor(y * z + m_researchCamY); };
    const float nw = std::floor(kNodeW * z), nh = std::floor(kNodeH * z);

    if (over && !m_researchDragging && CheckCollisionPointRec(mouse, view))
        for (int i : mine)
            if (CheckCollisionPointRec(mouse, {X(wx(m_researchNodes[i])), Y(wy(m_researchNodes[i])), nw, nh}))
                m_researchHoveredNode = i;
    if (m_researchHoveredNode != m_lastResearchHover) {
        m_lastResearchHover = m_researchHoveredNode;
        if (m_researchHoveredNode >= 0) Audio::get().playSfx("hover");
    }

    // The road to what the pointer is on: everything it still rests on.
    std::unordered_set<int> road;
    std::function<void(int)> walk = [&](int i) {
        if (!road.insert(i).second) return;
        for (const std::string& d : m_researchNodes[i].deps)
            if (auto f = at.find(d); f != at.end()) walk(f->second);
    };
    if (m_researchHoveredNode >= 0) walk(m_researchHoveredNode);

    auto nameAt = [&](const char* text, float x, float y, float w) {
        int fs = 17;
        const std::string t = odText::fitToWidth(text, (int)w, fs, 11);
        DrawText(t.c_str(), (int)x, (int)y, fs, kInk);
    };
    BeginScissorMode((int)view.x, (int)view.y, (int)view.width, (int)view.height);
    // ── Branches: down out of the parent, along the gap, down into the child ──
    struct Edge { int from, to; int tone; };   // 0 ahead, 1 done, 2 on the road
    std::vector<Edge> edges;
    std::unordered_set<int> crossed;           // built on another column: marked, not wired
    for (int i : mine)
        for (const std::string& d : m_researchNodes[i].deps) {
            const auto f = at.find(d);
            if (f == at.end()) continue;       // another tree's: the panel names it
            const ResearchNode& p = m_researchNodes[f->second];
            if (p.subcategory != m_researchNodes[i].subcategory) { crossed.insert(i); continue; }
            auto tone = [&](int from) {
                return road.count(i) && road.count(from) ? 2 : m_researchNodes[from].researched ? 1 : 0;
            };
            edges.push_back({f->second, i, tone(f->second)});
            if (p.mutexGroup > 0)              // any of the pair will do
                for (int k : mine)
                    if (k != f->second && m_researchNodes[k].mutexGroup == p.mutexGroup &&
                        m_researchNodes[k].subcategory == p.subcategory)
                        edges.push_back({k, i, tone(k)});
        }
    std::stable_sort(edges.begin(), edges.end(), [](const Edge& a, const Edge& b) { return a.tone < b.tone; });
    for (const Edge& e : edges) {
        const ResearchNode &p = m_researchNodes[e.from], &c = m_researchNodes[e.to];
        const float t = e.tone == 2 ? 3.0f : 2.0f;
        const Color col = e.tone == 2 ? accent : e.tone == 1 ? mix(kGround, accent, 0.5f) : kEdge;
        const float ax = std::floor(X(wx(p)) + nw / 2), ay = Y(wy(p)) + nh;
        const float bx = std::floor(X(wx(c)) + nw / 2), by = Y(wy(c));
        const float bus = std::floor(std::min(by - 2, ay + 20 * z));
        DrawRectangleRec({ax - t / 2, ay, t, bus - ay}, col);
        DrawRectangleRec({std::min(ax, bx) - t / 2, bus - t / 2, std::fabs(ax - bx) + t, t}, col);
        DrawRectangleRec({bx - t / 2, bus, t, by - bus}, col);
    }

    // ── Nodes ──
    const int nameFs = std::clamp((int)std::lround(15 * z), 10, 24), infoFs = std::clamp((int)std::lround(12 * z), 10, 19);
    const float pad = std::max(6.0f, 10 * z);
    for (int i : mine) {
        const ResearchNode& n = m_researchNodes[i];
        const Rectangle r{X(wx(n)), Y(wy(n)), nw, nh};
        if (r.y > view.y + view.height || r.y + r.height < view.y) continue;
        const bool open = !n.researched && !n.inProgress && n.isAvailable(m_researchNodes);
        const bool hov = i == m_researchHoveredNode;
        Color bg = kGround, line = kRule, ink = kOff;
        if (n.researched)       { bg = mix(kGround, accent, 0.20f); line = mix(kGround, accent, 0.55f); ink = kInk; }
        else if (n.inProgress)  { bg = mix(kGround, kGold, 0.16f);  line = kGold; ink = WHITE; }
        else if (open)          { bg = Color{35, 43, 55, 255};      line = Color{136, 149, 170, 255}; ink = WHITE; }
        DrawRectangleRec(r, bg);
        DrawRectangleLinesEx(r, hov ? 2.0f : 1.0f, hov || road.count(i) ? accent : line);
        // Two lines of name, and only then smaller.
        int fs = nameFs;
        std::vector<std::string> lines = wrapText(T(n.name), fs, (int)(nw - 2 * pad));
        while (lines.size() > 2 && fs > 9) lines = wrapText(T(n.name), --fs, (int)(nw - 2 * pad));
        for (size_t k = 0; k < lines.size() && k < 2; ++k)
            DrawText(lines[k].c_str(), (int)(r.x + pad), (int)(r.y + 7 * z + k * (fs + 2)), fs, ink);
        const float iy = r.y + nh - infoFs - 6 * z;
        if (n.researched) {
            // A tick: what is done needs no words.
            const float tx = r.x + pad, ty = iy + infoFs * 0.5f, k = infoFs * 0.5f;
            DrawLineEx({tx, ty}, {tx + k * 0.7f, ty + k * 0.7f}, std::max(2.0f, 2 * z), accent);
            DrawLineEx({tx + k * 0.7f, ty + k * 0.7f}, {tx + k * 2, ty - k * 0.8f}, std::max(2.0f, 2 * z), accent);
        } else if (n.inProgress) {
            DrawText(TextFormat(T("%d/%d RP"), n.invested, n.cost), (int)(r.x + pad), (int)iy, infoFs, kGold);
            const float bh = std::max(3.0f, std::floor(4 * z));
            DrawRectangleRec({r.x, r.y + nh - bh, nw * std::clamp((float)n.invested / std::max(1, n.cost), 0.0f, 1.0f), bh}, kGold);
        } else {
            const char* rp = TextFormat(T("%d RP"), n.cost);
            // Beside a second line of name, when the node is too small for both.
            const bool beside = lines.size() > 1 && r.y + 7 * z + 2 * (fs + 2) > iy;
            DrawText(rp, (int)(beside ? r.x + nw - pad - MeasureText(rp, infoFs) : r.x + pad), (int)iy, infoFs, open ? accent : kOff);
        }
        if (crossed.count(i)) {
            const float m = std::max(3.0f, 4 * z), cx = r.x + nw - pad - m, cy = iy + infoFs * 0.5f;
            DrawCircleLines((int)(cx - m * 0.6f), (int)cy, m, kGold);
            DrawCircleLines((int)(cx + m * 0.6f), (int)cy, m, kGold);
        }
    }
    for (const Column& c : cols)
        if (c.down > 0) {   // a second row's names go with it
            const float cx = X(c.at), cy = Y(y0 + c.down);
            nameAt(researchBranchLabel(c.id), cx, cy - 36, c.w * z + kColGap * z - 12);
            DrawRectangleRec({cx, cy - 13, c.w * z, 3}, kEdge);
        }
    EndScissorMode();

    // ── The columns' names, pinned ──
    DrawRectangleRec({area.x, area.y, area.width, kHeadH}, kBand);
    DrawRectangleRec({area.x, area.y + kHeadH - 1, area.width, 1}, kEdge);
    BeginScissorMode((int)area.x, (int)area.y, (int)area.width, (int)kHeadH);
    for (size_t i = 0; i < cols.size(); ++i) {
        if (cols[i].down > 0 || (down > 0 && Y(y0 + depth) < view.y + 60)) break;   // past the first row
        const float cx = X(cols[i].at), cw = cols[i].w * z;
        const float space = i + 1 < cols.size() && cols[i + 1].down == 0 ? X(cols[i + 1].at) - cx - 12 : area.x + area.width - cx - 8;
        int fs = 17;
        const std::string t = odText::fitToWidth(researchBranchLabel(cols[i].id), (int)std::max(40.0f, space), fs, 11);
        DrawText(t.c_str(), (int)cx, (int)area.y + 13, fs, kInk);
        DrawRectangleRec({cx, area.y + kHeadH - 3, cw, 3}, kEdge);
    }
    EndScissorMode();
    // How far down the tree this is.
    if (const float tall = (y1 - y0) * z + 2 * my; tall > view.height) {
        const float bh = std::max(30.0f, view.height * view.height / tall);
        const float t = (view.y + my - y0 * z - m_researchCamY) / (tall - view.height);
        DrawRectangleRec({view.x + view.width - 8, view.y, 8, view.height}, kBand);
        DrawRectangleRec({view.x + view.width - 8, view.y + (view.height - bh) * std::clamp(t, 0.0f, 1.0f), 8, bh}, kEdge);
    }

    if (clicked && m_researchHoveredNode >= 0) startResearchNode(m_researchHoveredNode);
}

void Game::drawResearchRail(Rectangle rail) {
    const Vector2 mouse = getMouse();
    const Color accent = hexToColor(m_config.accent()), bad = odPalette::of(odPalette::Role::Bad);
    const bool live = !m_paused, click = live && clickReleasedHere();
    DrawRectangleRec(rail, Color{16, 20, 27, 255});
    DrawRectangleRec({rail.x, rail.y, 1, rail.height}, kEdge);
    const float x = rail.x + 26, w = rail.width - 52;
    const bool tight = rail.height < 620;
    float y = rail.y + (tight ? 14 : 24);

    // ── The budget ──
    const CountryIncomeSnapshot cs = computeCountryIncome(m_playerCountryId);
    const float most = researchAllocationCap(cs, m_pacificationAllocation);
    if (m_researchAllocation > most) m_researchAllocation = most;
    const int perTurn = (int)((1 + sqrtf(std::max(0.0f, cs.total * m_researchAllocation) * 0.5f)) *
                              (1 + monumentEffect(m_playerCountryId, (int)odmon::Kind::University)));
    int fs = 19;
    const std::string gain = TextFormat(T("(+%d RP/turn)"), perTurn);
    const std::string pts = odText::fitToWidth(TextFormat(T("Research Points: %d"), m_researchPoints),
                                               (int)w - MeasureText(gain.c_str(), 16) - 12, fs, 12);
    DrawText(pts.c_str(), (int)x, (int)y, fs, WHITE);
    right(gain.c_str(), x + w, y + 3, 16, accent);
    y += 34;
    DrawText(T("Econ Allocation:"), (int)x, (int)y, 16, kDim);
    right(TextFormat("%d%%", (int)std::lround(m_researchAllocation * 100)), x + w, y, 17, kInk);
    y += 24;
    const Rectangle bar{x, y, w, 12};
    DrawRectangleRec(bar, Color{34, 41, 52, 255});
    DrawRectangleRec({x, y, w * most, 12}, mix(kGround, accent, 0.25f));
    DrawRectangleRec({x, y, w * m_researchAllocation, 12}, accent);
    DrawRectangleRec({x + w * m_researchAllocation - 3, y - 5, 6, 22}, WHITE);
    float t = m_researchAllocation;
    if (live && m_researchShareDrag < 0 && sliderInteract(bar, 0, t, m_draggingResearchAlloc))
        m_researchAllocation = std::clamp(t, 0.0f, most);
    y += tight ? 26 : 36;

    // ── The groups ──
    const int unlocked = researchGroupsUnlocked(m_playerCountryId);
    int sum = 0;
    for (int g = 0; g < unlocked && g < RESEARCH_GROUPS_MAX; ++g) sum += m_researchGroups[g].sharePct;
    if (sum != 100) normaliseResearchShares(m_researchGroupSel);
    if (!IsMouseButtonDown(MOUSE_BUTTON_LEFT)) m_researchShareDrag = -1;

    const float gh = tight ? 88 : 104;
    for (int g = 0; g < RESEARCH_GROUPS_MAX; ++g) {
        ResearchGroup& grp = m_researchGroups[g];
        DrawRectangleRec({rail.x + 1, y, rail.width - 1, 1}, kRule);
        const std::string title = TextFormat(T("Group %d"), g + 1);
        if (g >= unlocked) {
            DrawText(title.c_str(), (int)x, (int)y + 10, 16, kOff);
            right(T("locked"), x + w, y + 11, 14, kOff);
            int rf = 14;
            const std::string why = odText::fitToWidth(researchGroupLockReason(g), (int)w, rf, 10);
            DrawText(why.c_str(), (int)x, (int)y + 32, rf, kDim);
            y += 58;
            continue;
        }
        const Rectangle box{rail.x + 1, y + 1, rail.width - 1, gh - 1};
        const bool sel = g == m_researchGroupSel, hov = live && CheckCollisionPointRec(mouse, box);
        if (sel || hov) DrawRectangleRec(box, sel ? Color{35, 43, 55, 255} : kBand);
        DrawText(title.c_str(), (int)x, (int)y + 10, 16, sel ? accent : kInk);

        // Follow this branch on its own.
        const char* autoT = T("Auto");
        const float aw = MeasureText(autoT, 14) + 24.0f;
        const Rectangle ab{x + w - aw, y + 8, aw, 20};
        const bool ah = live && CheckCollisionPointRec(mouse, ab);
        const Rectangle tick{ab.x, ab.y + 3, 14, 14};
        DrawRectangleLinesEx(tick, 1, ah ? WHITE : grp.autoAdvance ? accent : kEdge);
        if (grp.autoAdvance) DrawRectangleRec({tick.x + 3, tick.y + 3, 8, 8}, accent);
        DrawText(autoT, (int)ab.x + 22, (int)ab.y + 3, 14, ah ? WHITE : grp.autoAdvance ? kInk : kDim);
        if (ah) m_uiHint = T("Follow this branch automatically, stopping at any real choice");

        const bool busy = grp.activeNode >= 0 && grp.activeNode < (int)m_researchNodes.size();
        const ResearchNode* n = busy ? &m_researchNodes[grp.activeNode] : nullptr;
        std::string when;
        if (n) {
            // Turns to go, spending as addResearchPoints does.
            int pool = m_researchPoints, left = n->cost - n->invested, turns = 0;
            while (left > 0 && turns < 100) {
                pool += perTurn;
                int spent = 0;
                for (int k = 0; k < unlocked; ++k)
                    if (m_researchGroups[k].activeNode >= 0) {
                        const int b = researchGroupPoints(k, pool);
                        if (k == g) left -= b;
                        spent += b;
                    }
                pool = std::max(0, pool - spent);
                ++turns;
            }
            if (turns < 100) when = TextFormat(T("%d turns left"), turns);
        }
        int nf = 17;
        const std::string what = odText::fitToWidth(n ? T(n->name) : T("idle"),
                                                    (int)w - MeasureText(when.c_str(), 14) - 12, nf, 11);
        DrawText(what.c_str(), (int)x, (int)y + 34, nf, n ? WHITE : kOff);
        right(when.c_str(), x + w, y + 37, 14, kDim);
        DrawRectangleRec({x, y + 57, w, 5}, Color{34, 41, 52, 255});
        if (n) DrawRectangleRec({x, y + 57, w * std::clamp((float)n->invested / std::max(1, n->cost), 0.0f, 1.0f), 5}, kGold);

        // Its claim on the turn's points.
        const float sy = y + gh - (tight ? 18 : 25);
        const Rectangle sh{x, sy, w - 52, 8};
        const Rectangle grab{sh.x - 8, sh.y - 8, sh.width + 16, sh.height + 16};
        DrawRectangleRec(sh, Color{34, 41, 52, 255});
        DrawRectangleRec({sh.x, sh.y, sh.width * grp.sharePct / 100.0f, sh.height}, mix(kGround, accent, 0.6f));
        DrawRectangleRec({sh.x + sh.width * grp.sharePct / 100.0f - 2, sh.y - 4, 5, 16}, kInk);
        right(TextFormat("%d%%", grp.sharePct), x + w, sy - 4, 15, kInk);
        if (live && !m_draggingResearchAlloc && IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && CheckCollisionPointRec(mouse, grab))
            m_researchShareDrag = m_researchGroupSel = g;
        if (m_researchShareDrag == g) {
            grp.sharePct = std::clamp((int)std::lround((mouse.x - sh.x) / sh.width * 100), 0, 100);
            normaliseResearchShares(g);   // the three always add to 100
        }
        if (click && ah) toggleResearchAuto(g);
        else if (click && hov && !sel) { m_researchGroupSel = g; Audio::get().playSfx("tab_switch"); }
        y += gh;
    }
    DrawRectangleRec({rail.x + 1, y, rail.width - 1, 1}, kEdge);

    // ── What the pointer is on ──
    y += tight ? 10 : 20;
    const float bottom = rail.y + rail.height - 8;
    const int g = std::clamp(m_researchGroupSel, 0, RESEARCH_GROUPS_MAX - 1);
    const int i = m_researchHoveredNode >= 0 ? m_researchHoveredNode : m_researchGroups[g].activeNode;
    auto say = [&](const std::string& text, int size, Color c, float gap) {
        const float h = (float)odText::measureWrapped(text.c_str(), (int)w, size);
        if (y + h <= bottom) odText::drawWrapped(text.c_str(), (int)x, (int)y, (int)w, size, c);
        y += h + gap;
    };
    if (i < 0 || i >= (int)m_researchNodes.size()) {
        say(T("Click a technology to set the selected group to work on it."), 16, kDim, 0);
        return;
    }
    const ResearchNode& n = m_researchNodes[i];
    const bool open = n.isAvailable(m_researchNodes);
    say(T(n.name), 20, WHITE, 4);
    if (n.researched) say(T("DONE"), 15, accent, 8);
    else say(TextFormat(T("%d/%d RP"), n.invested, n.cost), 15, n.inProgress ? kGold : open ? accent : kDim, 8);
    say(T(n.desc), 16, kInk, 10);

    std::string needs, builtOn, rivals, rival;
    auto add = [](std::string& s, const std::string& t) { if (!s.empty()) s += ", "; s += t; };
    for (const std::string& d : n.deps)
        for (const ResearchNode& p : m_researchNodes) {
            if (p.id != d) continue;
            if (!p.researched && !n.researched && !n.inProgress)
                add(needs, std::string(T(p.name)) + (p.category != n.category ? std::string(" (") + T(researchTreeLabel(p.category)) + ")" : ""));
            else if (p.category == n.category && p.subcategory != n.subcategory)
                add(builtOn, std::string(T(p.name)) + " (" + researchBranchLabel(p.subcategory) + ")");
        }
    if (n.mutexGroup > 0 && !n.researched)
        for (const ResearchNode& p : m_researchNodes)
            if (p.id != n.id && p.mutexGroup == n.mutexGroup) add(p.researched || p.inProgress ? rival : rivals, T(p.name));
    if (!needs.empty()) say(TextFormat(T("Needs: %s"), needs.c_str()), 15, kGold, 6);
    if (!builtOn.empty()) say(TextFormat(T("Built on: %s"), builtOn.c_str()), 15, kDim, 6);
    if (!rival.empty()) say(TextFormat(T("Ruled out by %s"), rival.c_str()), 15, bad, 6);
    else if (!rivals.empty()) say(TextFormat(T("Choosing this rules out %s"), rivals.c_str()), 15, kDim, 6);
}
