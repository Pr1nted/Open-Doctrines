// Claims, and the trade or peace offer, as sheets: a map you click, and
// beside it what the clicks add up to. The old panels are drawClaimsTab
// (Game_Claims.cpp) and drawCeasefireScreen (Game_UI.cpp).

#include "Game.h"
#include "GoodsIcons.h"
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
const Color kRail{16, 20, 27, 255}, kFaint{112, 121, 136, 255};
constexpr float kStrip = 38;

bool has(const std::vector<int>& v, int id) { return std::find(v.begin(), v.end(), id) != v.end(); }
void flip(std::vector<int>& v, int id) {
    if (auto it = std::find(v.begin(), v.end(), id); it != v.end()) v.erase(it);
    else v.push_back(id);
}
std::string provinceLabel(const Province* p, int pid) {
    return p && !p->name.empty() ? od::i18n::properName(p->name) : std::string(TextFormat(T("province %d"), pid));
}
void flag(const std::unordered_map<int, Texture2D>& flags, int cid, Rectangle r) {
    if (auto f = flags.find(cid); f != flags.end() && f->second.id)
        DrawTexturePro(f->second, {0, 0, (float)f->second.width, (float)f->second.height}, r, {0, 0}, 0, WHITE);
    else DrawRectangleLinesEx(r, 1, kEdge);
}
// Ground under stripes, dark enough for them to show on any country's colour.
Color shade(Color c) { return {(unsigned char)(c.r * 2 / 5), (unsigned char)(c.g * 2 / 5), (unsigned char)(c.b * 2 / 5), 225}; }
// What the pointer is over, under the map.
void strip(Rectangle map, const std::string& s, bool lit) {
    const Rectangle r{map.x, map.y + map.height, map.width, kStrip};
    DrawRectangleRec({r.x, r.y, r.width, 1}, kRule);
    fitted(s, map.x + 40, r.y + 10, map.width - 60, 16, lit ? kInk : kDim, 10);
}
}  // namespace

// ─── Claims ─────────────────────────────────────────────────────────────────

std::vector<std::string> Game::claimantsOnPlayer() const {
    std::vector<std::pair<int, std::string>> found;
    const Country* me = m_countries.getCountry(m_playerCountryId);
    if (!me || m_playerCountryId == SPC_CID) return {};
    for (const auto& [iso, pids] : m_claims) {
        if (iso == me->isoA3) continue;
        int n = 0;
        for (int pid : pids)
            if (const Province* p = m_provinces.getProvinceById(pid); p && p->countryId == m_playerCountryId) ++n;
        if (n) found.emplace_back(-n, iso);
    }
    std::sort(found.begin(), found.end());   // the one that wants the most first
    std::vector<std::string> out;
    for (auto& f : found) out.push_back(f.second);
    return out;
}

void Game::openClaims() {
    m_inEconomy = m_inPolitics = m_inResearch = m_inMonuments = m_inArmyPanel = false;
    m_inClaims = true;
    m_activeSidebarTab = 3;
    m_claimsOverlayDirty = true;
    m_claimsEditMode = false;
    m_claimsEditToAdd.clear();
    m_claimsEditToDrop.clear();
    m_claimsPovList = claimantsOnPlayer();
    m_claimsPovIndex = 0;
    m_claimsMapSrcX = m_claimsMapSrcY = 0;
    m_claimsMapDragging = false;
    m_claimsMap.fitKey = -1;
    for (int& k : m_sheetScroll) k = 0;
    m_showClaims = true;
    if (!m_renderer) return;
    m_renderer->setPaused(true);
    m_renderer->setShowClaims(true);
    if (m_playerCountryId > 0 && m_playerCountryId != SPC_CID) {
        m_lastClaimsCountryId = m_playerCountryId;
        generateClaimsTexture();
    }
}

void Game::closeClaims() {
    m_inClaims = false;
    m_activeSidebarTab = 0;
    m_claimsEditMode = false;
    m_claimsEditToAdd.clear();
    m_claimsEditToDrop.clear();
    m_showClaims = false;
    if (m_renderer) {
        m_renderer->setShowClaims(false);
        m_renderer->setPaused(false);
    }
    clearClaimsOverlay();
}

void Game::toggleClaim(int pid) {
    const Country* me = m_countries.getCountry(m_playerCountryId);
    const Province* p = m_provinces.getProvinceById(pid);
    if (!me || !p) return;
    const auto it = m_claims.find(me->isoA3);
    const bool held = it != m_claims.end() && has(it->second, pid);
    if (!held && (p->countryId == m_playerCountryId || p->countryId == UNC_CID || p->countryId == BLC_CID)) {
        Audio::get().playSfx("deny");
        return;
    }
    std::vector<int>& v = held ? m_claimsPendingDrop : m_claimsPendingAdd;
    flip(v, pid);
    Audio::get().playSfx(has(v, pid) != held ? "stake_claim" : "toggle_off");
    m_claimsOverlayDirty = true;
    trackChange();
}

void Game::drawClaimsSheet() {
    const GameSheet s = drawGameSheet("Claims", {"My Claims", "Claims on Me", "Disputed"}, m_claimsTab);
    if (s.closed) { Audio::get().playSfx("back"); closeClaims(); return; }
    if (s.tab >= 0) {
        m_claimsTab = s.tab;
        m_claimsPovIndex = 0;
        m_claimsOverlayDirty = true;
        for (int& k : m_sheetScroll) k = 0;
        return;
    }
    const Country* me = m_countries.getCountry(m_playerCountryId);
    if (!me || m_playerCountryId == SPC_CID) return;
    const Color accent = hexToColor(m_config.accent()), good = odPalette::of(odPalette::Role::Good), bad = odPalette::of(odPalette::Role::Bad);
    const Vector2 mouse = getMouse();
    const bool click = !m_paused && clickReleasedHere();
    const float top = s.content.y - 27, w = s.content.x * 2 + s.content.width;
    const float rail = std::clamp(std::floor(w * 0.29f), 320.0f, 440.0f);
    const Rectangle map{0, top, w - rail, m_screenH - top - kStrip};
    const float x = map.width + 24, rw = rail - 48;

    // ── What this page lists ──
    static const std::vector<int> none;
    const auto mineIt = m_claims.find(me->isoA3);
    const std::vector<int>& held = mineIt != m_claims.end() ? mineIt->second : none;
    const std::vector<std::string> claimants = claimantsOnPlayer();
    if (!claimants.empty()) m_claimsPovIndex = std::clamp(m_claimsPovIndex, 0, (int)claimants.size() - 1);
    struct Row { int cid = 0, pid = 0, n = 0, pov = -1; std::string sub; float h = 40; };
    std::vector<Row> rows;
    std::vector<int> shown;                    // the provinces the page is about
    const Country* claimant = nullptr;
    if (m_claimsTab == 0) {
        std::map<std::string, std::vector<int>> by;   // whose ground it is
        shown = held;
        for (int pid : m_claimsPendingAdd) if (!has(shown, pid)) shown.push_back(pid);
        for (int pid : shown)
            if (const Province* p = m_provinces.getProvinceById(pid))
                if (const Country* o = m_countries.getCountry(p->countryId)) by[od::i18n::properName(o->name)].push_back(pid);
        for (auto& [name, pids] : by) {
            rows.push_back({m_provinces.getProvinceById(pids[0])->countryId, 0, (int)pids.size(), -1, "", 46});
            for (int pid : pids) rows.push_back({0, pid});
        }
    } else if (m_claimsTab == 1) {
        for (int i = 0; i < (int)claimants.size(); ++i) {
            std::vector<int> pids;
            for (int pid : m_claims[claimants[i]])
                if (const Province* p = m_provinces.getProvinceById(pid); p && p->countryId == m_playerCountryId) pids.push_back(pid);
            const Country* c = m_countries.getCountryByCode(claimants[i]);
            rows.push_back({c ? c->id : 0, 0, (int)pids.size(), i, "", 46});
            if (i != m_claimsPovIndex) continue;
            claimant = c;
            shown = pids;
            for (int pid : pids) rows.push_back({0, pid});
        }
    } else {
        for (int pid : held) {
            const auto by = m_claimsByProvince.find(pid);
            if (by == m_claimsByProvince.end()) continue;
            std::string others;
            for (const std::string& iso : by->second)
                if (iso != me->isoA3) others += (others.empty() ? "" : ", ") + diploDisplayName(iso);
            if (others.empty()) continue;
            shown.push_back(pid);
            rows.push_back({0, pid, 0, -1, T("Disputed by: ") + others, 62});
        }
    }

    // ── The map ──
    const std::vector<int>& home = provincesOf(m_playerCountryId);
    std::vector<int> fit = shown;
    float fill = m_claimsTab == 0 || shown.empty() ? 0.85f : 0.4f;
    if (m_claimsTab == 0 || fit.empty()) {
        fit.insert(fit.end(), home.begin(), home.end());
        fit = sheetMapFit(fit, shown, fill);
    }
    const SheetMapHit hit = sheetMapInput(map, m_claimsMap, m_claimsTab * 1000 + (m_claimsTab == 1 ? m_claimsPovIndex : 0), fit, fill, true);
    const int band = stripeBand(hit.scale);
    SheetPaint want;
    for (int pid : home) want[pid].fill = Color{me->color.r, me->color.g, me->color.b, 200};
    if (claimant) for (int pid : provincesOf(claimant->id)) want[pid].fill = Color{claimant->color.r, claimant->color.g, claimant->color.b, 200};
    for (int pid : shown) {
        ProvincePaint& p = want[pid];
        p.band = band;
        p.stripe = m_claimsTab == 1 || has(m_claimsPendingDrop, pid) ? bad : has(m_claimsPendingAdd, pid) ? good : kWarn;
        p.fill = p.fill.a ? shade(p.fill) : Color{30, 34, 42, 190};
    }
    paintUnderPointer(want, hit);
    paintSheetOverlay(std::move(want));
    sheetMapDraw(map, m_claimsMap, 0.15f);
    if (hit.clicked && hit.under && m_claimsTab == 0) toggleClaim(hit.under->id);
    if (hit.under) {
        const Country* o = m_countries.getCountry(hit.under->countryId);
        std::string t = provinceLabel(hit.under, hit.under->id);
        if (o) t += "  -  " + od::i18n::properName(o->name);
        if (auto by = m_claimsByProvince.find(hit.under->id); by != m_claimsByProvince.end() && !by->second.empty()) {
            std::string who;
            for (const std::string& iso : by->second) who += (who.empty() ? "" : ", ") + diploDisplayName(iso);
            t += std::string("  -  ") + TextFormat(T("Claimed by: %s"), who.c_str());
        }
        strip(map, t, true);
    } else strip(map, m_claimsTab == 0 ? T("Click a province to claim it, or to drop a claim | drag to pan, scroll to zoom")
                                       : T("Drag to pan | Scroll to zoom"), false);

    // ── The list ──
    DrawRectangleRec({map.width, top, rail, m_screenH - top}, kRail);
    DrawRectangleRec({map.width, top, 1, m_screenH - top}, kEdge);
    float y = top + 22;
    const char* empty = m_claimsTab == 0 ? T("No claims") : m_claimsTab == 1 ? T("No claims on your territory") : T("No disputed claims");
    std::string sum = m_claimsTab == 1 ? std::string(TextFormat(T("%d countries want your land"), (int)claimants.size()))
                                       : std::string(TextFormat(T("%d province(s)"), (int)shown.size()));
    fitted(rows.empty() ? std::string(empty) : sum, x, y, rw, 22, WHITE, 13);
    y += 40;
    const bool changes = m_claimsTab == 0 && (!m_claimsPendingAdd.empty() || !m_claimsPendingDrop.empty());
    const float foot = changes ? 70 : 0;
    DrawRectangleRec({map.width + 1, y - 1, rail - 1, 1}, kEdge);
    const Rectangle list{map.width + 1, y, rail - 1, m_screenH - y - foot};
    float all = 0;
    for (const Row& r : rows) all += r.h;
    sheetScroll(list, all, m_sheetScroll[0]);
    BeginScissorMode((int)list.x, (int)list.y, (int)list.width, (int)list.height);
    y -= m_sheetScroll[0];
    int toggled = 0;
    for (const Row& r : rows) {
        const Rectangle box{list.x, y, list.width - 7, r.h};
        y += r.h;
        if (box.y + r.h < list.y || box.y > list.y + list.height) continue;
        const bool hov = !m_paused && CheckCollisionPointRec(mouse, list) && CheckCollisionPointRec(mouse, box);
        if (!r.pid) {                          // a country
            const bool sel = r.pov >= 0 && r.pov == m_claimsPovIndex;
            DrawRectangleRec(box, sel ? Color{38, 47, 60, 255} : r.pov >= 0 && !hov ? kRail : kBand);
            flag(m_countryFlags, r.cid, {x, box.y + 13, 40, 20});
            const Country* c = m_countries.getCountry(r.cid);
            const bool war = c && r.cid != m_playerCountryId && atWarCids(m_playerCountryId, r.cid);
            const float ww = war ? MeasureText(T("At war"), 15) + 12.0f : 0.0f;
            fitted(c ? od::i18n::properName(c->name) : std::string("?"), x + 54, box.y + 13, rw - 54 - 40 - ww, 19, WHITE, 12);
            if (war) right(T("At war"), x + rw - 34, box.y + 15, 15, bad);
            right(TextFormat("%d", r.n), x + rw, box.y + 14, 17, kDim);
            DrawRectangleRec({box.x, box.y + r.h - 1, box.width, 1}, kRule);
            if (hov && click && r.pov >= 0 && !sel) { m_claimsPovIndex = r.pov; Audio::get().playSfx("click_light"); }
            continue;
        }
        if (hov) DrawRectangleRec(box, kBand);
        const Province* p = m_provinces.getProvinceById(r.pid);
        const bool add = has(m_claimsPendingAdd, r.pid), drop = has(m_claimsPendingDrop, r.pid), edits = m_claimsTab == 0;
        const Rectangle btn{x + rw - 70, box.y + 6, 70, 28};
        const float nw = rw - 24 - (edits ? 82 : 0);
        std::string n = provinceLabel(p, r.pid);
        if (edits && add) n = "+ " + n;
        int fs = 17;
        n = odText::fitToWidth(n, (int)nw, fs, 11);
        DrawText(n.c_str(), (int)x + 24, (int)box.y + 11, fs, add ? good : drop ? kFaint : kInk);
        if (edits && drop) DrawRectangleRec({x + 24, box.y + 20, (float)MeasureText(n.c_str(), fs), 2}, bad);
        DrawRectangleRec({x, box.y + 14, 12, 12}, edits && add ? good : m_claimsTab == 1 || (edits && drop) ? bad : kWarn);
        if (!r.sub.empty()) {
            if (const Country* o = p ? m_countries.getCountry(p->countryId) : nullptr) {
                flag(m_countryFlags, o->id, {x + rw - 32, box.y + 12, 32, 16});
            }
            fitted(r.sub, x + 24, box.y + 35, rw - 24, 14, kDim, 10);
        }
        DrawRectangleRec({x, box.y + r.h - 1, rw, 1}, kRule);
        if (edits && sheetButton(btn, add || drop ? T("Undo") : T("Drop"), true, false, 15, &list)) toggled = r.pid;
        else if (hov && click) { sheetMapGoTo(map, m_claimsMap, r.pid); Audio::get().playSfx("click_light"); }
    }
    EndScissorMode();
    if (changes) {
        const float fy = m_screenH - foot;
        DrawRectangleRec({map.width + 1, fy, rail - 1, foot}, kBand);
        DrawRectangleRec({map.width + 1, fy, rail - 1, 2}, accent);
        fitted(TextFormat(T("Pending: +%d -%d (next turn)"), (int)m_claimsPendingAdd.size(), (int)m_claimsPendingDrop.size()),
               x, fy + 27, rw - 112, 17, kInk, 10);
        if (sheetButton({x + rw - 100, fy + 18, 100, 34}, T("Undo all"), true, false, 16)) {
            m_claimsPendingAdd.clear();
            m_claimsPendingDrop.clear();
            m_claimsOverlayDirty = true;
            Audio::get().playSfx("back");
        }
    }
    if (toggled) toggleClaim(toggled);
}

// ─── The offer: a trade, or terms of peace ──────────────────────────────────

void Game::openDeal(const std::string& iso, bool trade) {
    m_ceasefireTargetIso = iso;
    m_ceasefireOurMoney = m_ceasefireTheirMoney = 0;
    m_ceasefireMoneyDrag = -1;
    for (auto* v : {&m_ceasefireOurProvs, &m_ceasefireTheirProvs, &m_ceasefireOurDropClaims, &m_ceasefireTheirDropClaims,
                    &m_ceasefireOurReleaseProvs, &m_ceasefireTheirReleaseProvs}) v->clear();
    m_ceasefireOurReleaseTag.clear();
    m_ceasefireTheirReleaseTag.clear();
    m_ceasefireOurProvsTo.clear();
    m_ceasefireTheirProvsTo.clear();
    m_ceasefirePopExchange = false;
    for (auto& sideGoods : m_dealGoods) for (float& v : sideGoods) v = 0.0f;
    m_dealRecipientPick = 0;
    m_ceasefireSelectMode = 0;
    m_ceasefireOverlayDirty = true;
    m_dealTab = 0;
    m_dealRegionsReady = false;
    m_dealMap.fitKey = -1;
    for (int& k : m_sheetScroll) k = 0;
    m_tradeMode = trade;
    m_inCeasefireScreen = true;
}

void Game::closeDeal() {
    m_inCeasefireScreen = false;
    m_ceasefireSelectMode = 0;
    m_ceasefireMoneyDrag = -1;
    if (m_renderer) m_renderer->setPaused(false);
}

void Game::sendDeal() {
    const Country* playerC = m_countries.getCountry(m_playerCountryId);
    const Country* targetC = m_countries.getCountryByCode(m_ceasefireTargetIso);
    if (!playerC || !targetC) { closeDeal(); return; }
    // One thing at a time, and asked BEFORE the offer is paid for. The
    // panel that opened this screen greys the button out for a pair with
    // something pending, so this is the screen agreeing with the panel --
    // but the money below leaves the treasury the moment the offer is
    // sent, and an offer refused after that would be money burnt.
    if (hasPendingDiplomacy(playerC->isoA3, targetC->isoA3)) {
        addNotification(TextFormat(T("You already have an offer awaiting %s's answer"),
                                   diploDisplayName(targetC->isoA3).c_str()),
                        Color{220, 170, 90, 255}, 5.0f);
        closeDeal();
        return;
    }
    CeasefireTerms terms;
    terms.ourMoney = m_ceasefireOurMoney;
    terms.theirMoney = m_ceasefireTheirMoney;
    terms.ourProvs = m_ceasefireOurProvs;
    terms.theirProvs = m_ceasefireTheirProvs;
    terms.ourDropClaims = m_ceasefireOurDropClaims;
    terms.theirDropClaims = m_ceasefireTheirDropClaims;
    // A recipient only where there is ground for it to receive.
    if (!terms.ourProvs.empty()) terms.ourProvsTo = m_ceasefireOurProvsTo;
    if (!terms.theirProvs.empty()) terms.theirProvsTo = m_ceasefireTheirProvsTo;
    terms.popExchange = m_ceasefirePopExchange;
    // Goods, in a goods world: stockpile to stockpile when it is applied
    // (applyCeasefireTerms), clamped to what the giver holds by submitDealOffer.
    if (m_goodsEconomy)
        for (int g = 0; g < GOOD_COUNT; ++g) {
            terms.ourGoods[g] = m_dealGoods[0][g];
            terms.theirGoods[g] = m_dealGoods[1][g];
        }
    // Only if it is actually a nation. A half-picked release -- one
    // province, or a set the player left in two pieces -- is not sent to fail
    // at resolution, where the other side would have agreed to something
    // that could never happen. It used to be dropped from the offer without
    // a word, so a player who asked for a nation's freedom got a deal
    // without it and no idea why (a 1.4.0b report). Now the offer is held
    // and the reason said; the screen stays open to fix it.
    {
        std::string why;
        auto refuse = [&](const std::string& reason) {
            addNotification(TextFormat(T("Offer not sent: the nation to free is not valid (%s)"), reason.c_str()),
                            Color{220, 170, 90, 255}, 6.0f);
        };
        if (!m_ceasefireOurReleaseTag.empty()) {
            if (!releaseSubsetOk(m_playerCountryId, m_ceasefireOurReleaseProvs, why)) { refuse(why); return; }
            terms.ourReleaseTag = m_ceasefireOurReleaseTag;
            terms.ourReleaseProvs = m_ceasefireOurReleaseProvs;
        }
        if (!m_ceasefireTheirReleaseTag.empty()) {
            if (!releaseSubsetOk(targetC->id, m_ceasefireTheirReleaseProvs, why)) { refuse(why); return; }
            terms.theirReleaseTag = m_ceasefireTheirReleaseTag;
            terms.theirReleaseProvs = m_ceasefireTheirReleaseProvs;
        }
    }
    // Clamped, paid for and queued in one place, the one a mod's offer
    // goes through too. The figures logged are what was actually sent.
    submitDealOffer(m_playerCountryId, targetC->id, m_tradeMode, terms);
    {
        auto sent = m_pendingCeasefireTerms.find(playerC->isoA3 + "|" + targetC->isoA3);
        if (sent != m_pendingCeasefireTerms.end()) {
            m_ceasefireOurMoney = sent->second.ourMoney;
            m_ceasefireTheirMoney = sent->second.theirMoney;
        }
    }
    printf("[%s] Offer sent: %s -> %s (offer=$%d demand=$%d)\n",
           m_tradeMode ? "TRADE" : "CEASEFIRE",
           playerC->isoA3.c_str(), targetC->isoA3.c_str(),
           m_ceasefireOurMoney, m_ceasefireTheirMoney);
    closeDeal();
}

bool Game::toggleDealProvince(int mode, int pid) {
    const Country* playerC = m_countries.getCountry(m_playerCountryId);
    const Country* targetC = m_countries.getCountryByCode(m_ceasefireTargetIso);
    const Province* pp = m_provinces.getProvinceById(pid);
    if (!playerC || !targetC || !pp) return false;
    // Already in an offer to somebody else.
    for (const auto& [key, terms] : m_pendingCeasefireTerms)
        if (key != playerC->isoA3 + "|" + targetC->isoA3 &&
            (has(terms.ourProvs, pid) || has(terms.theirProvs, pid) || has(terms.ourDropClaims, pid) || has(terms.theirDropClaims, pid)))
            return false;

    auto toggle = [](std::vector<int>& v, int id) {
        auto it = std::find(v.begin(), v.end(), id);
        if (it != v.end()) v.erase(it);
        else v.push_back(id);
    };

    const size_t before = m_ceasefireOurProvs.size() + m_ceasefireTheirProvs.size() + m_ceasefireOurDropClaims.size() +
                          m_ceasefireTheirDropClaims.size() + m_ceasefireOurReleaseProvs.size() + m_ceasefireTheirReleaseProvs.size();
    // Ground handed over cannot also be freed: one or the other.
    auto in = [&](const std::vector<int>& v) { return std::find(v.begin(), v.end(), pid) != v.end(); };
    if ((mode == 1 && in(m_ceasefireOurReleaseProvs)) || (mode == 3 && in(m_ceasefireTheirReleaseProvs)) ||
        (mode == 5 && in(m_ceasefireOurProvs)) || (mode == 6 && in(m_ceasefireTheirProvs))) return false;

    switch (mode) {
        case 1:
            if (pp->countryId == m_playerCountryId) { toggle(m_ceasefireOurProvs, pid); m_ceasefireOverlayDirty = true; }
            break;
        case 2: {
            auto it = m_claims.find(playerC->isoA3);
            if (it != m_claims.end() && std::find(it->second.begin(), it->second.end(), pid) != it->second.end()) {
                toggle(m_ceasefireOurDropClaims, pid); m_ceasefireOverlayDirty = true;
            }
            break;
        }
        case 3:
            if (pp->countryId == targetC->id) { toggle(m_ceasefireTheirProvs, pid); m_ceasefireOverlayDirty = true; }
            break;
        case 4: {
            auto it = m_claims.find(targetC->isoA3);
            if (it != m_claims.end() && std::find(it->second.begin(), it->second.end(), pid) != it->second.end()) {
                toggle(m_ceasefireTheirDropClaims, pid); m_ceasefireOverlayDirty = true;
            }
            break;
        }
        case 5: case 6: {
            // ── THE PEOPLE ARE DECIDED BY THE FIRST PROVINCE ──
            //
            // Only ground a releasable region already covers may be picked,
            // and once one is taken every later pick must come from the
            // SAME region. Without that a player could assemble a country
            // out of two different peoples' land, which is not a nation
            // anyone asked to be freed -- and releaseNation would refuse it
            // at resolution, after both sides had agreed to it.
            const int owner = (mode == 5) ? m_playerCountryId
                                                           : targetC->id;
            if (pp->countryId != owner) break;
            std::string& tag = (mode == 5)
                ? m_ceasefireOurReleaseTag : m_ceasefireTheirReleaseTag;
            std::vector<int>& picked = (mode == 5)
                ? m_ceasefireOurReleaseProvs : m_ceasefireTheirReleaseProvs;

            const auto regions = releasableRegions(owner);
            const ReleaseCandidate* home = nullptr;
            for (const auto& r : regions) {
                if (!tag.empty() && r.minority != tag) continue;
                if (std::find(r.provinces.begin(), r.provinces.end(), pid)
                    != r.provinces.end()) { home = &r; break; }
            }
            if (!home) break;
            toggle(picked, pid);
            if (picked.empty()) tag.clear();
            else { tag = home->minority; std::sort(picked.begin(), picked.end()); }
            m_ceasefireOverlayDirty = true;
            break;
        }
        default: break;
    }
    return before != m_ceasefireOurProvs.size() + m_ceasefireTheirProvs.size() + m_ceasefireOurDropClaims.size() +
                     m_ceasefireTheirDropClaims.size() + m_ceasefireOurReleaseProvs.size() + m_ceasefireTheirReleaseProvs.size();
}

// Two columns and the map between them: what you give on the left, what you
// get on the right. A click on the map means one thing, the page you are on.
void Game::drawDealSheet() {
    const Country* me = m_countries.getCountry(m_playerCountryId);
    const Country* them = m_ceasefireTargetIso.empty() ? nullptr : m_countries.getCountryByCode(m_ceasefireTargetIso);
    if (!me || !them) { closeDeal(); return; }
    const GameSheet s = drawGameSheet(m_tradeMode ? T("Trade Proposal") : T("Peace Negotiation"), {"Provinces", "Claims", T("Nations")}, m_dealTab);
    if (s.closed) { Audio::get().playSfx("back"); closeDeal(); return; }
    if (s.tab >= 0) { m_dealTab = s.tab; return; }
    if (m_dealTab == 2 && !m_dealRegionsReady) {
        m_dealRegions[0] = releasableRegions(me->id);
        m_dealRegions[1] = releasableRegions(them->id);
        m_dealRegionsReady = true;
    }
    const Color good = odPalette::of(odPalette::Role::Good), bad = odPalette::of(odPalette::Role::Bad);
    const Color free{170, 140, 225, 255}, claimC[2] = {Color{90, 165, 235, 255}, kWarn};
    const Vector2 mouse = getMouse();
    const bool live = !m_paused;
    const float top = s.content.y - 27, w = s.content.x * 2 + s.content.width, footH = 80, h = m_screenH - top - footH;
    const float rail = std::clamp(std::floor(w * 0.235f), 250.0f, 360.0f);
    const Rectangle map{rail, top, w - 2 * rail, h - kStrip};

    std::vector<int>* provs[2] = {&m_ceasefireOurProvs, &m_ceasefireTheirProvs};
    std::vector<int>* drops[2] = {&m_ceasefireOurDropClaims, &m_ceasefireTheirDropClaims};
    std::vector<int>* frees[2] = {&m_ceasefireOurReleaseProvs, &m_ceasefireTheirReleaseProvs};
    const std::string* tags[2] = {&m_ceasefireOurReleaseTag, &m_ceasefireTheirReleaseTag};
    const Country* side[2] = {me, them};
    const Color way[2] = {bad, good};          // what leaves you, what comes to you

    // ── The map ──
    const std::vector<int>&mine = provincesOf(me->id), &theirs = provincesOf(them->id);
    std::vector<int> fit;
    float fill = 0.85f;
    if (m_dealMap.fitKey < 0 || m_dealMap.fitKey % 10000 != (int)map.width) {
        fit = mine;
        fit.insert(fit.end(), theirs.begin(), theirs.end());
        fit = sheetMapFit(fit, mine.size() < theirs.size() ? mine : theirs, fill);
    }
    const SheetMapHit hit = sheetMapInput(map, m_dealMap, 1, fit, fill, true);
    const int band = stripeBand(hit.scale);
    SheetPaint want;
    const auto claimsOf = [&](int k) -> const std::vector<int>& {
        static const std::vector<int> none;
        const auto it = m_claims.find(side[k]->isoA3);
        return it != m_claims.end() ? it->second : none;
    };
    for (int k = 0; k < 2; ++k)
        for (int pid : k ? theirs : mine) want[pid].fill = Color{side[k]->color.r, side[k]->color.g, side[k]->color.b, (unsigned char)(m_dealTab ? 120 : 205)};
    if (m_dealTab == 1)                        // what there is to pick
        for (int k = 0; k < 2; ++k) for (int pid : claimsOf(k)) want[pid].fill = Fade(claimC[k], 0.85f);
    if (m_dealTab == 2)
        for (int k = 0; k < 2; ++k)
            for (size_t i = 0; i < m_dealRegions[k].size(); ++i) {
                const ReleaseCandidate& r = m_dealRegions[k][i];
                if (!tags[k]->empty() && *tags[k] != r.minority) continue;   // one people at a time
                for (int pid : r.provinces) want[pid].fill = mix(free, i % 2 ? Color{110, 90, 170, 255} : Color{210, 190, 240, 255}, i % 2 ? 0.8f : 0.1f);
            }
    int locked = 0;
    for (const auto& [key, terms] : m_pendingCeasefireTerms) {
        if (key == me->isoA3 + "|" + them->isoA3) continue;
        for (const auto* v : {&terms.ourProvs, &terms.theirProvs, &terms.ourDropClaims, &terms.theirDropClaims})
            for (int pid : *v) { want[pid].fill = Color{80, 84, 92, 235}; ++locked; }
    }
    for (int k = 0; k < 2; ++k)
        for (const auto* v : {provs[k], drops[k], frees[k]})
            for (int pid : *v) { ProvincePaint& p = want[pid]; p = {p.fill.a ? shade(p.fill) : Color{30, 34, 42, 190}, way[k], band}; }
    paintUnderPointer(want, hit);
    paintSheetOverlay(std::move(want));
    sheetMapDraw(map, m_dealMap, 0.35f);
    if (m_dealTab == 1) {                      // whose claims are whose
        float ky = top + 18;
        for (int k = 0; k < 2; ++k, ky += 26) {
            const std::string t = TextFormat(T("Claims of %s"), od::i18n::properName(side[k]->name).c_str());
            DrawRectangleRec({map.x + 12, ky - 6, MeasureText(t.c_str(), 15) + 44.0f, 26}, Fade(kGround, 0.85f));
            DrawRectangleRec({map.x + 20, ky, 14, 14}, claimC[k]);
            DrawText(t.c_str(), (int)map.x + 44, (int)ky, 15, kInk);
        }
    }

    if (hit.clicked && hit.under) {
        const int pid = hit.under->id, o = hit.under->countryId;
        bool done = false;
        if (m_dealTab == 0) done = (o == me->id || o == them->id) && toggleDealProvince(o == me->id ? 1 : 3, pid);
        else if (m_dealTab == 2) done = (o == me->id || o == them->id) && toggleDealProvince(o == me->id ? 5 : 6, pid);
        else {
            // Claimed by both, the clicks go round: ours, theirs, both, neither.
            const bool a = has(claimsOf(0), pid), b = has(claimsOf(1), pid);
            if (a) done = toggleDealProvince(2, pid);
            if (b && (!a || !has(*drops[0], pid))) done = toggleDealProvince(4, pid) || done;
        }
        Audio::get().playSfx(done ? "click_soft" : "deny");
    }
    if (hit.under) {
        const Province* p = hit.under;
        const Country* o = m_countries.getCountry(p->countryId);
        std::string t = provinceLabel(p, p->id);
        if (o) t += "  -  " + od::i18n::properName(o->name);
        if (m_dealTab == 1) {
            for (int k = 0; k < 2; ++k) if (has(claimsOf(k), p->id)) t += std::string("  -  ") + TextFormat(T("Claimed by: %s"), od::i18n::properName(side[k]->name).c_str());
        } else if (m_dealTab == 2) {
            for (int k = 0; k < 2; ++k) for (const auto& r : m_dealRegions[k]) if (has(r.provinces, p->id)) t += "  -  " + od::i18n::properName(r.minority);
        } else if (auto f = m_provincePopulations.find(p->id); f != m_provincePopulations.end() && (!m_fogOfWar || p->countryId == me->id))
            t += std::string("  -  ") + TextFormat(T("Population: %s"), formatPop(f->second).c_str());
        strip(map, t, true);
    } else strip(map, m_dealTab == 0 ? T("Click your provinces to offer them, theirs to ask for them")
                    : m_dealTab == 1 ? T("Click a claim of yours to give it up, or one of theirs to have it dropped")
                                     : T("Click provinces of one people to free them as a country"), false);

    // ── The two columns ──
    if (!IsMouseButtonDown(MOUSE_BUTTON_LEFT)) m_ceasefireMoneyDrag = -1;
    long long people[2] = {0, 0};
    int dropMode = 0, dropPid = 0;
    bool broken = false;                       // a nation that could not be one
    for (int k = 0; k < 2; ++k) {
        const float rx = k ? w - rail : 0, x = rx + (k ? 22 : 40), cw = rail - 62;
        DrawRectangleRec({rx, top, rail, h}, kRail);
        DrawRectangleRec({k ? rx : rx + rail - 1, top, 1, h}, kEdge);
        DrawRectangleRec({rx, top, rail, 3}, way[k]);
        float y = top + 22;
        flag(m_countryFlags, side[k]->id, {x, y, 52, 26});
        DrawText(k ? T("You get from") : T("You give"), (int)x + 64, (int)y - 4, 14, way[k]);
        fitted(od::i18n::properName(side[k]->name), x + 64, y + 13, cw - 64, 19, WHITE, 12);
        y += 48;

        int& money = k ? m_ceasefireTheirMoney : m_ceasefireOurMoney;
        const int most = (int)std::max(0.0, (double)side[k]->treasury);
        money = std::clamp(money, 0, most);
        DrawText(T("Money"), (int)x, (int)y + 2, 17, kInk);
        right(TextFormat("$%d", money), x + cw, y, 20, money ? way[k] : kDim);
        const Rectangle bar{x + 34, y + 37, cw - 68, 10};
        const int step = std::max(1, most / 100);
        if (sheetButton({x, y + 28, 26, 28}, "-", money > 0, false, 18)) { money = std::max(0, money - step); Audio::get().playSfx("click_light"); }
        if (sheetButton({x + cw - 26, y + 28, 26, 28}, "+", money < most, false, 18)) { money = std::min(most, money + step); Audio::get().playSfx("click_light"); }
        DrawRectangleRec(bar, kTrack);
        if (most > 0) {
            const float at = bar.width * money / most;
            DrawRectangleRec({bar.x, bar.y, at, bar.height}, way[k]);
            DrawRectangleRec({bar.x + at - 3, bar.y - 5, 6, 20}, WHITE);
            if (live && IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && CheckCollisionPointRec(mouse, {bar.x - 4, bar.y - 10, bar.width + 8, 30})) m_ceasefireMoneyDrag = k;
            // Held, it follows past either end: nothing at all is an offer too.
            if (live && m_ceasefireMoneyDrag == k) money = (int)(std::clamp((mouse.x - bar.x) / bar.width, 0.0f, 1.0f) * most + 0.5f);
        }
        y += 72;
        DrawRectangleRec({rx, y, rail, 1}, kEdge);

        const Rectangle list{rx + 1, y + 1, rail - 2, top + h - y - 1};
        const float headH = 44, rowH = 34;
        std::string why;
        const bool nation = !frees[k]->empty();
        const bool ok = !nation || releaseSubsetOk(side[k]->id, *frees[k], why);
        if (!ok) broken = true;
        const float whyH = ok ? 0 : odText::measureWrapped(why.c_str(), (int)cw, 14) + 12.0f;
        float all = 10;
        if (m_goodsEconomy) all += headH + GOOD_COUNT * rowH + 8;   // the goods section
        for (const auto* v : {provs[k], drops[k], frees[k]}) if (!v->empty()) all += headH + v->size() * rowH;
        if (!provs[k]->empty()) all += 44;   // the "Goes to" row
        all += whyH;
        const bool nothing = provs[k]->empty() && drops[k]->empty() && !nation && !m_goodsEconomy;
        if (nothing) DrawText(T("No land or claims yet"), (int)x, (int)list.y + 18, 16, kFaint);
        sheetScroll(list, nothing ? 0 : all, m_sheetScroll[k]);
        BeginScissorMode((int)list.x, (int)list.y, (int)list.width, (int)list.height);
        y = list.y - m_sheetScroll[k];
        auto section = [&](const std::string& name, const std::vector<int>& v, int mode, Color col) {
            if (v.empty()) return;
            fitted(name, x, y + 16, cw - 40, 16, col, 10);
            right(TextFormat("%d", (int)v.size()), x + cw, y + 16, 16, kDim);
            DrawRectangleRec({x, y + headH - 2, cw, 1}, kEdge);
            y += headH;
            for (int pid : v) {
                const Rectangle r{list.x, y, list.width - 7, rowH};
                y += rowH;
                const long long pop = m_provincePopulations.count(pid) ? (long long)m_provincePopulations.at(pid) : 0;
                if (mode == 1 || mode == 3) people[k] += pop;
                if (r.y + rowH < list.y || r.y > list.y + list.height) continue;
                const bool in = live && CheckCollisionPointRec(mouse, list), hov = in && CheckCollisionPointRec(mouse, r);
                if (hov) DrawRectangleRec(r, kBand);
                const Rectangle del{x + cw - 24, r.y + 5, 24, 24};
                const bool dh = in && CheckCollisionPointRec(mouse, del);
                DrawLineEx({del.x + 7, del.y + 7}, {del.x + 17, del.y + 17}, 2, dh ? WHITE : kDim);
                DrawLineEx({del.x + 17, del.y + 7}, {del.x + 7, del.y + 17}, 2, dh ? WHITE : kDim);
                const bool tell = !m_fogOfWar || k == 0;
                if (tell) right(formatPop(pop).c_str(), x + cw - 34, r.y + 9, 14, kDim);
                fitted(provinceLabel(m_provinces.getProvinceById(pid), pid), x, r.y + 8, cw - 40 - (tell ? MeasureText(formatPop(pop).c_str(), 14) + 8 : 0), 16, kInk, 10);
                DrawRectangleRec({x, r.y + rowH - 1, cw, 1}, kRule);
                if (hov && clickReleasedHere()) {
                    if (dh) { dropMode = mode; dropPid = pid; }
                    else { sheetMapGoTo(map, m_dealMap, pid); Audio::get().playSfx("click_light"); }
                }
            }
        };
        // ── GOODS ── a goods world's stockpiles change hands too. Capped at
        // what the giver holds; under fog the other side's pile is not ours
        // to read, so theirs is capped only by what the offer will carry.
        if (m_goodsEconomy) {
            fitted(T("Goods"), x, y + 16, cw - 40, 16, WHITE, 10);
            DrawRectangleRec({x, y + headH - 2, cw, 1}, kEdge);
            y += headH;
            const auto spIt = m_countryStockpiles.find(side[k]->id);
            const bool showHeld = !m_fogOfWar || k == 0;
            for (int g = 0; g < GOOD_COUNT; ++g) {
                float& amt = m_dealGoods[k][g];
                const float held = spIt == m_countryStockpiles.end() ? 0.0f : spIt->second.goods[g];
                const float most = showHeld ? std::floor(held) : 100000.0f;
                amt = std::clamp(amt, 0.0f, std::max(0.0f, most));
                const float ry = y;
                y += rowH;
                if (ry + rowH < list.y || ry > list.y + list.height) continue;
                const int icon = odicons::forGood(g);
                const odicons::Rgb t = odicons::tint((odicons::Id)icon);
                drawGoodsIcon(icon, x, ry + 6, 22, Color{t.r, t.g, t.b, 255});
                fitted(goodName(g), x + 28, ry + 8, cw - 28 - 140, 15, kInk, 10);
                const std::string v = showHeld ? TextFormat("%.0f / %.0f", amt, held) : TextFormat("%.0f", amt);
                right(v.c_str(), x + cw - 66, ry + 9, 14, amt > 0 ? way[k] : kDim);
                const float step = std::max(1.0f, std::floor(std::max(most, 10.0f) / 10.0f));
                if (sheetButton({x + cw - 60, ry + 4, 28, rowH - 8}, "-", amt > 0, false, 16, &list)) {
                    amt = std::max(0.0f, amt - step);
                    Audio::get().playSfx("click_light");
                }
                if (sheetButton({x + cw - 28, ry + 4, 28, rowH - 8}, "+", amt < most, false, 16, &list)) {
                    amt = std::min(most, amt + step);
                    Audio::get().playSfx("click_light");
                }
                DrawRectangleRec({x, ry + rowH - 1, cw, 1}, kRule);
            }
            y += 8;
        }
        section(T("Provinces"), *provs[k], k ? 3 : 1, WHITE);
        // ── WHO GETS THEM ──
        // The other side, unless the deal names a third country -- the way a
        // war of liberation ends (CeasefireTerms::ourProvsTo).
        if (!provs[k]->empty()) {
            const std::string& to = k ? m_ceasefireTheirProvsTo : m_ceasefireOurProvsTo;
            const Country* rc = m_countries.getCountryByCode(to.empty() ? side[1 - k]->isoA3 : to);
            const std::string label = TextFormat(T("Goes to: %s"), rc ? od::i18n::properName(rc->name).c_str() : "?");
            if (sheetButton({x, y + 6, cw, 32}, label.c_str(), true, !to.empty(), 15, &list)) {
                m_dealRecipientPick = k + 1;
                m_dealRecipientScroll = 0;
                m_dealRecipientQuery.clear();
                Audio::get().playSfx("click_light");
            }
            y += 44;
        }
        section(T("Claims dropped"), *drops[k], k ? 4 : 2, WHITE);
        section(TextFormat(T("Freed: %s"), od::i18n::properName(*tags[k]).c_str()), *frees[k], k ? 6 : 5, free);
        // ── A POPULATION EXCHANGE ── mutual, so offered once, under our side.
        if (k == 0) {
            const Country* other = side[1];
            const auto est = other ? populationExchange(m_playerCountryId, other->id, false)
                                   : std::pair<long long, long long>{0, 0};
            y += 8;
            DrawText(T("Population exchange"), (int)x, (int)y, 16, WHITE);
            y += 24;
            const char* lbl = m_ceasefirePopExchange ? T("Exchange populations: yes") : T("Exchange populations: no");
            if (sheetButton({x, y, cw, 32}, lbl, true, m_ceasefirePopExchange, 15, &list)) {
                m_ceasefirePopExchange = !m_ceasefirePopExchange;
                Audio::get().playSfx(m_ceasefirePopExchange ? "toggle_on" : "toggle_off");
            }
            y += 40;
            // Their people living here go to them; yours living there come home.
            // Under fog the second figure is theirs to know, not ours.
            const std::string line = est.first == 0 && (est.second == 0 || m_fogOfWar)
                ? std::string(T("Neither side has the other's people to send home."))
                : m_fogOfWar
                ? std::string(TextFormat(T("About %s of their people leave your land."), formatPop(est.first).c_str()))
                : std::string(TextFormat(T("About %s of their people leave your land; about %s of yours come home."),
                                         formatPop(est.first).c_str(), formatPop(est.second).c_str()));
            odText::drawWrapped(line.c_str(), (int)x, (int)y, (int)cw, 14, kDim);
            y += 40;
        }
        if (!ok) odText::drawWrapped(why.c_str(), (int)x, (int)y + 8, (int)cw, 14, kWarn);
        EndScissorMode();
    }
    if (dropPid) { toggleDealProvince(dropMode, dropPid); Audio::get().playSfx("toggle_off"); }

    // ── What it comes to, and sending it ──
    const float fy = m_screenH - footH;
    DrawRectangleRec({0, fy, w, footH}, kBand);
    DrawRectangleRec({0, fy, w, 2}, kEdge);
    const char* send = m_tradeMode ? T("Send Trade Offer") : T("Send Ceasefire Offer");
    const float sw = std::clamp(MeasureText(send, 19) + 48.0f, 200.0f, 320.0f), bx = w - 40 - sw;
    bool anyGoods = false;
    if (m_goodsEconomy)
        for (const auto& sideGoods : m_dealGoods) for (float v : sideGoods) anyGoods = anyGoods || v > 0.0f;
    const bool nothing = !m_ceasefireOurMoney && !m_ceasefireTheirMoney && provs[0]->empty() && provs[1]->empty() &&
                         drops[0]->empty() && drops[1]->empty() && frees[0]->empty() && frees[1]->empty() &&
                         !m_ceasefirePopExchange && !anyGoods;
    const bool can = !broken && !(m_tradeMode && nothing);   // peace on no terms is an offer; a trade of nothing is not
    if (sheetButton({bx, fy + 17, sw, 46}, send, can, can, 19)) { Audio::get().playSfx("confirm"); sendDeal(); return; }
    if (sheetButton({bx - 122, fy + 17, 110, 46}, T("Cancel"), true, false, 18)) { Audio::get().playSfx("back"); closeDeal(); return; }

    float x = 40;
    const float limit = bx - 140;
    auto fact = [&](const char* name, const std::string& v, Color col) {
        const float fw = std::max(MeasureText(name, 14), MeasureText(v.c_str(), 21)) + 40.0f;
        if (x + fw - 40 > limit) return;
        DrawText(name, (int)x, (int)fy + 16, 14, kDim);
        DrawText(v.c_str(), (int)x, (int)fy + 37, 21, col);
        x += fw;
    };
    auto tone = [&](long long v) { return v > 0 ? good : v < 0 ? bad : kInk; };
    // Ground demanded for a third country is not ground you gain.
    const long long gained = m_ceasefireTheirProvsTo.empty() ? (long long)provs[1]->size() : 0;
    if (!m_ceasefireTheirProvsTo.empty()) people[1] = 0;
    const long long dm = (long long)m_ceasefireTheirMoney - m_ceasefireOurMoney, dn = gained - (long long)provs[0]->size() - (long long)frees[0]->size();
    if (nothing) {
        const std::string t = m_tradeMode ? T("Nothing is on the table yet") : T("Peace with nothing changing hands");
        fitted(t, x, fy + 30, limit - x, 18, kDim);
    } else {
        fact(T("Money"), TextFormat("%s$%lld", dm < 0 ? "-" : dm > 0 ? "+" : "", std::llabs(dm)), tone(dm));
        fact(T("Provinces"), TextFormat("%+lld", dn), tone(dn));
        if (anyGoods) {
            // At the market's prices: what arrives at what it would fetch,
            // what leaves at what it would cost to buy back -- how the AI
            // weighs it too.
            float gv = 0.0f;
            for (int g = 0; g < GOOD_COUNT; ++g)
                gv += m_dealGoods[1][g] * marketUnitPrice(RAW_COUNT + g, false) -
                      m_dealGoods[0][g] * marketUnitPrice(RAW_COUNT + g, true);
            fact(T("Goods, at market"), TextFormat("%s$%.0f", gv < 0 ? "-" : gv > 0 ? "+" : "", std::fabs(gv)),
                 tone((long long)std::lround(gv)));
        }
        if (!m_fogOfWar || provs[1]->empty()) {
            const long long dp = people[1] - people[0];
            fact(T("Population"), (dp < 0 ? "-" : dp > 0 ? "+" : "") + formatPop(std::llabs(dp)), tone(dp));
        }
        if (locked) fact(T("Locked"), TextFormat("%d", locked), kDim);
    }
}

// ── THE RECIPIENT CHOOSER ──
//
// Every country on the map except the two at the table: governments in exile
// first, because restoring one is the usual reason to be here, then everyone
// else by name. A country with no ground at all can be chosen -- it comes back
// with what it is given. The first row puts the ground back where a deal
// sends it by default, the other side.
bool Game::drawDealRecipientPicker() {
    const int k = m_dealRecipientPick;
    const Country* me = m_countries.getCountry(m_playerCountryId);
    const Country* them = m_ceasefireTargetIso.empty() ? nullptr : m_countries.getCountryByCode(m_ceasefireTargetIso);
    if ((k != 1 && k != 2) || !me || !them) { m_dealRecipientPick = 0; return false; }
    std::string& to = k == 1 ? m_ceasefireOurProvsTo : m_ceasefireTheirProvsTo;
    const Country* party = k == 1 ? them : me;
    // ── SEARCH ──
    // Typed straight in, as the country finder takes it, and matched the same
    // way: the shown name, the English one, the ISO code, and the names in
    // every other language, so "Bel" finds Belgium in any interface language.
    for (int ch; (ch = GetCharPressed()) != 0;)
        if (ch >= 32 && ch < 127 && m_dealRecipientQuery.size() < 32) { m_dealRecipientQuery += (char)ch; m_dealRecipientScroll = 0; }
    if (IsKeyPressed(KEY_BACKSPACE) && !m_dealRecipientQuery.empty()) { m_dealRecipientQuery.pop_back(); m_dealRecipientScroll = 0; }
    const std::string q = od::i18n::foldLower(m_dealRecipientQuery);
    std::vector<int> all;
    for (int cid : cessionCandidates(me->id, them->id)) {
        const Country* c = m_countries.getCountry(cid);
        if (!c) continue;
        bool hit = q.empty() || od::i18n::foldLower(od::i18n::properName(c->name)).find(q) != std::string::npos ||
                   od::i18n::foldLower(c->name).find(q) != std::string::npos ||
                   od::i18n::foldLower(c->isoA3).rfind(q, 0) == 0;
        if (!hit) for (const std::string& alias : od::i18n::searchAliases(c->name))
            if (alias.find(q) != std::string::npos) { hit = true; break; }
        if (hit) all.push_back(cid);
    }

    const float w = std::min(560.0f, m_screenW - 40.0f), h = std::min(640.0f, m_screenH - 60.0f);
    const Rectangle box{(m_screenW - w) / 2, (m_screenH - h) / 2, w, h};
    DrawRectangleRec(box, Color{22, 24, 32, 250});
    DrawRectangleLinesEx(box, 1, Color{90, 94, 115, 255});
    DrawText(k == 1 ? T("Who receives the provinces you cede?") : T("Who receives the provinces you demand?"),
             (int)box.x + 20, (int)box.y + 18, 19, WHITE);
    const Rectangle field{box.x + 12, box.y + 50, box.width - 24, 30};
    DrawRectangleRec(field, Color{14, 15, 21, 255});
    DrawRectangleLinesEx(field, 1, Color{90, 94, 115, 255});
    if (m_dealRecipientQuery.empty())
        DrawText(T("Type to search"), (int)field.x + 10, (int)field.y + 7, 16, Color{120, 124, 140, 255});
    else
        DrawText(m_dealRecipientQuery.c_str(), (int)field.x + 10, (int)field.y + 7, 16, WHITE);
    if (((int)(GetTime() * 2)) % 2 == 0)
        DrawText("_", (int)field.x + 12 + MeasureText(m_dealRecipientQuery.c_str(), 16), (int)field.y + 7, 16, WHITE);
    const Rectangle list{box.x + 12, box.y + 90, box.width - 24, box.height - 90 - 62};
    const float rowH = 34;
    const Vector2 mouse = getMouse();
    if (CheckCollisionPointRec(mouse, list)) m_dealRecipientScroll -= odMouseWheel() * 40.0f;
    const float total = (all.size() + (q.empty() ? 1 : 0)) * rowH;
    m_dealRecipientScroll = std::clamp(m_dealRecipientScroll, 0.0f, std::max(0.0f, total - list.height));
    BeginScissorMode((int)list.x, (int)list.y, (int)list.width, (int)list.height);
    int chosen = -1;   // -1 nothing, 0 the default, else a cid
    const size_t first = q.empty() ? 0 : 1;   // the "other side" row only when not searching
    for (size_t i = first; i <= all.size(); ++i) {
        const Rectangle r{list.x, list.y + (i - first) * rowH - m_dealRecipientScroll, list.width, rowH};
        if (r.y + rowH < list.y || r.y > list.y + list.height) continue;
        const int cid = i == 0 ? party->id : all[i - 1];
        const Country* c = m_countries.getCountry(cid);
        if (!c) continue;
        const bool sel = i == 0 ? to.empty() : to == c->isoA3;
        const bool hov = CheckCollisionPointRec(mouse, list) && CheckCollisionPointRec(mouse, r);
        if (sel || hov) DrawRectangleRec(r, sel ? Color{70, 64, 40, 255} : Color{44, 46, 60, 255});
        flag(m_countryFlags, cid, {r.x + 8, r.y + 7, 40, 20});
        std::string name = od::i18n::properName(c->name);
        // The default: the other side for ground you cede, yourself for ground you demand.
        if (i == 0) name += std::string("  ") + (k == 1 ? T("(the other side)") : T("(you)"));
        DrawText(name.c_str(), (int)r.x + 58, (int)r.y + 9, 16, WHITE);
        const char* note = m_exiles.count(cid) ? T("in exile")
                         : (i > 0 && provincesOf(cid).empty()) ? T("holds no territory") : "";
        if (note[0]) right(note, r.x + r.width - 12, r.y + 10, 14, Color{220, 200, 140, 255});
        if (hov && clickReleasedHere()) chosen = i == 0 ? 0 : cid;
    }
    EndScissorMode();
    if (chosen >= 0) {
        to = chosen == 0 ? std::string() : m_countries.getCountry(chosen)->isoA3;
        m_dealRecipientPick = 0;
        Audio::get().playSfx("click_soft");
        return false;
    }
    if (all.empty())
        DrawText(T("No country by that name"), (int)list.x + 8, (int)list.y + 8, 16, Color{150, 150, 165, 255});
    const Rectangle close{box.x + box.width - 132, box.y + box.height - 50, 112, 36};
    const bool ch = CheckCollisionPointRec(mouse, close);
    DrawRectangleRec(close, ch ? Color{70, 70, 90, 255} : Color{48, 50, 64, 255});
    const char* cl = T("Close");
    DrawText(cl, (int)(close.x + (close.width - MeasureText(cl, 16)) / 2), (int)close.y + 10, 16, WHITE);
    if (ch && clickReleasedHere()) { m_dealRecipientPick = 0; return false; }
    return true;
}
