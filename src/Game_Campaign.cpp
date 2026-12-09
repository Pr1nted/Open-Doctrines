// What a campaign script drives on the game's side: the objectives and meters
// panel, truces, the end of a campaign, and saving all of it.
//
// The statements are in ScriptEngine_Campaign.cpp; this is the state they set
// and how the player sees it. docs/design/campaigns-plan.md.

#include "Game.h"
#include "GameInternals.h"
#include "ScriptEngine.h"
#include "Sheet.h"
#include "i18n/Text.h"

#include <algorithm>
#include <cmath>

std::string Game::mapText(const std::string& english) const {
    if (english.empty()) return english;
    const std::string& lang = od::i18n::language();
    if (m_mapLangFor != lang) {
        m_mapLangFor = lang;
        m_mapLang.clear();
        auto it = m_odmJsonData.find("lang/" + lang + ".json");
        if (it != m_odmJsonData.end()) {
            try {
                // Named, not iterated in place: items() on the temporary
                // parse() returns outlives it (C++20 range-for extends only
                // the outermost temporary), and every non-English campaign
                // crashed here on its first objective.
                const nlohmann::json strings = nlohmann::json::parse(it->second);
                for (auto& [k, v] : strings.items())
                    if (v.is_string() && !v.get<std::string>().empty()) m_mapLang[k] = v.get<std::string>();
            } catch (...) {
                printf("[CAMPAIGN] lang/%s.json does not parse; showing English\n", lang.c_str());
            }
        }
    }
    if (auto hit = m_mapLang.find(english); hit != m_mapLang.end()) return hit->second;
    return T(english);
}

void Game::resetCampaignState() {
    m_mapLangFor.clear();                         // a new map may carry new words
    m_mapLang.clear();
    m_scriptObjectives.clear();
    m_scriptMeters.clear();
    m_scriptTruces.clear();
    m_scriptOutcome = 0;
    m_scriptOutcomeText.clear();
    m_mapDialogChoices.clear();
    m_mapDialogActive = false;
    m_mapDialogDone = true;
    m_mapDialogNotify = false;
    m_reopenMapDialog.clear();
    m_scriptOverlord.clear();
    m_scriptNeutralUntil.clear();
    m_scriptDmz.clear();
    m_scriptAid.clear();
    m_secedeName.clear();
    m_secedeIso.clear();
    m_secedeHasColor = false;
}

bool Game::scriptTruceActive(int cidA, int cidB) const {
    if (cidA < 0 || cidB < 0 || m_scriptTruces.empty()) return false;
    auto it = m_scriptTruces.find({std::min(cidA, cidB), std::max(cidA, cidB)});
    return it != m_scriptTruces.end() && m_turnNumber < it->second;
}

void Game::scriptEndCampaign(bool won, const std::string& text) {
    // Once. A script that says `win` in a loop, or `lose` after it already
    // won, must not stack popups or turn a victory into a defeat.
    if (m_scriptOutcome != 0) return;
    m_scriptOutcome = won ? 1 : -1;
    m_scriptOutcomeText = text;
    printf("[SCRIPT] campaign %s: %s\n", won ? "WON" : "LOST", text.c_str());
    if (getenv("OD_SCRIPT_COVER"))                // for tools/campaign_routes.py
        fprintf(stderr, "[ENDING] %s turn=%d\n", won ? "win" : "lose", m_turnNumber);
    if (m_scriptReplaying || m_headless) return;
    pushPopup(PopupType::CAMPAIGN_END, won ? T("Victory") : T("Defeat"), text, 0,
              won ? "win" : "lose");
}

nlohmann::json Game::campaignStateJson() const {
    nlohmann::json j = nlohmann::json::object();
    if (!m_scriptObjectives.empty()) {
        nlohmann::json a = nlohmann::json::array();
        for (const auto& o : m_scriptObjectives)
            a.push_back({{"key", o.key}, {"text", o.text}, {"state", o.state}});
        j["objectives"] = a;
    }
    if (!m_scriptMeters.empty()) {
        nlohmann::json a = nlohmann::json::array();
        for (const auto& m : m_scriptMeters)
            a.push_back({{"key", m.key}, {"label", m.label}, {"value", m.value}, {"max", m.max}});
        j["meters"] = a;
    }
    if (!m_scriptTruces.empty()) {
        nlohmann::json a = nlohmann::json::array();
        for (const auto& [pair, until] : m_scriptTruces)
            a.push_back({pair.first, pair.second, until});
        j["truces"] = a;
    }
    // Pairs as arrays: JSON keys are strings, and these are numbers.
    auto pairs = [](const std::map<int, int>& m) {
        nlohmann::json a = nlohmann::json::array();
        for (const auto& [k, v] : m) a.push_back({k, v});
        return a;
    };
    if (!m_scriptOverlord.empty()) j["puppets"] = pairs(m_scriptOverlord);
    if (!m_scriptNeutralUntil.empty()) j["neutral"] = pairs(m_scriptNeutralUntil);
    if (!m_scriptDmz.empty()) j["dmz"] = pairs(m_scriptDmz);
    if (!m_scriptAid.empty()) {
        nlohmann::json a = nlohmann::json::array();
        for (const auto& x : m_scriptAid)
            a.push_back({{"from", x.from}, {"to", x.to}, {"amount", x.amount}, {"until", x.until}});
        j["aid"] = a;
    }
    // A QUESTION STILL OPEN. Loading used to mark every dialogue done, so the
    // script waiting on this one took its fall-through branch: Paraguay went to
    // war without its ultimatum ever being shown. End Turn stays live while a
    // question is up, so the autosave caught this all the time.
    if (m_mapDialogActive && !m_dialogScript.empty()) j["openDialog"] = m_dialogScript;
    if (m_scriptOutcome != 0) {
        j["outcome"] = m_scriptOutcome;
        j["outcomeText"] = m_scriptOutcomeText;
    }
    return j;
}

void Game::loadCampaignStateJson(const nlohmann::json& j) {
    resetCampaignState();
    try {
        if (j.contains("objectives"))
            for (const auto& o : j["objectives"])
                m_scriptObjectives.push_back({o.value("key", ""), o.value("text", ""), o.value("state", 0)});
        if (j.contains("meters"))
            for (const auto& m : j["meters"])
                m_scriptMeters.push_back({m.value("key", ""), m.value("label", ""),
                                          m.value("value", 0.0), m.value("max", 100.0)});
        if (j.contains("truces"))
            for (const auto& t : j["truces"])
                if (t.is_array() && t.size() == 3)
                    m_scriptTruces[{t[0].get<int>(), t[1].get<int>()}] = t[2].get<int>();
        auto pairs = [&](const char* key, std::map<int, int>& m) {
            if (!j.contains(key)) return;
            for (const auto& t : j[key])
                if (t.is_array() && t.size() == 2) m[t[0].get<int>()] = t[1].get<int>();
        };
        pairs("puppets", m_scriptOverlord);
        pairs("neutral", m_scriptNeutralUntil);
        pairs("dmz", m_scriptDmz);
        if (j.contains("aid"))
            for (const auto& x : j["aid"])
                m_scriptAid.push_back({x.value("from", -1), x.value("to", -1), x.value("amount", 0.0),
                                       x.value("until", 0)});
        m_scriptOutcome = j.value("outcome", 0);
        m_scriptOutcomeText = j.value("outcomeText", "");
        // Asked again on the first frame of play (updateDialogue), not here in
        // the middle of a load; until then the script sees it unanswered.
        m_reopenMapDialog = j.value("openDialog", "");
        if (!m_reopenMapDialog.empty()) m_mapDialogDone = false;
    } catch (...) {
        printf("[SCRIPT] campaign state in this save is unreadable; starting it clean\n");
        resetCampaignState();
    }
}

// The panel: top centre, over the map. Objectives first (a box, ticked or
// struck), then meters as bars. Nothing at all when a script has set neither,
// so an ordinary map looks exactly as it did.
void Game::drawCampaignHud() {
    if (m_scriptObjectives.empty() && m_scriptMeters.empty()) return;
    const bool sheet = sheetsOn();
    const float W = 300.0f, pad = 12.0f;
    const int fs = 15, small = 13;
    const float rowH = 22.0f, meterH = 34.0f;

    // Heights first, so the panel is drawn once at its real size.
    std::vector<std::vector<std::string>> wrapped;
    float h = pad + 20.0f;          // title
    // wrapText breaks between characters where a language has no spaces: the
    // old space-only wrap left a Japanese objective as one line running out of
    // the panel, and a long German meter label over its own number (Dec 2026).
    for (const auto& o : m_scriptObjectives) {
        std::vector<std::string> lines = wrapText(o.text, fs, (int)(W - pad * 2 - 22));
        if (lines.empty()) lines.push_back("");
        h += rowH + (lines.size() - 1) * (fs + 3);
        wrapped.push_back(std::move(lines));
    }
    std::vector<std::vector<std::string>> labels;
    for (const auto& m : m_scriptMeters) {
        const char* num = TextFormat("%.0f / %.0f", m.value, m.max);
        std::vector<std::string> lines =
            wrapText(m.label, small, (int)(W - pad * 2 - MeasureText(num, small) - 10));
        if (lines.empty()) lines.push_back("");
        labels.push_back(std::move(lines));
    }
    const float labelStep = small + 3.0f;
    if (!m_scriptMeters.empty()) {
        h += 6.0f;
        for (const auto& l : labels) h += meterH + (l.size() - 1) * labelStep;
    }
    h += pad - 4.0f;

    // Top centre: the left is the country panel, the right the sidebar and
    // the link window a conversation opens, and the map between is the one
    // edge nothing else lives on.
    const float x = std::round((m_screenW - W) * 0.5f), y = 12.0f;
    const Rectangle box{x, y, W, h};
    Color ink, dim, accent, good, bad, track;
    if (sheet) {
        DrawRectangleRec(box, ColorAlpha(odSheet::kGround, 0.94f));
        DrawRectangleLinesEx(box, 1.0f, odSheet::kEdge);
        ink = odSheet::kInk; dim = odSheet::kDim; accent = odSheet::kWarn;
        track = odSheet::kRule;
    } else {
        DrawRectangleRounded(box, 0.06f, 8, Color{30, 30, 40, 225});
        DrawRectangleRoundedLines(box, 0.06f, 8, Color{80, 80, 100, 255});
        ink = WHITE; dim = Color{150, 150, 165, 255}; accent = Color{225, 205, 150, 255};
        track = Color{60, 60, 78, 255};
    }
    good = Color{120, 200, 130, 255};
    bad = Color{220, 95, 85, 255};

    float cy = y + pad;
    const char* title = m_scriptOutcome > 0 ? T("Campaign won")
                      : m_scriptOutcome < 0 ? T("Campaign lost") : T("Objectives");
    DrawText(title, (int)(x + pad), (int)cy, small, m_scriptOutcome < 0 ? bad : accent);
    cy += 20.0f;

    for (size_t k = 0; k < m_scriptObjectives.size(); ++k) {
        const auto& o = m_scriptObjectives[k];
        const Rectangle tick{x + pad, cy + 2, 12, 12};
        const Color c = o.state == 1 ? good : o.state == 2 ? bad : ink;
        DrawRectangleLinesEx(tick, 1.5f, o.state == 0 ? dim : c);
        if (o.state == 1) {
            DrawLineEx({tick.x + 2, tick.y + 6}, {tick.x + 5, tick.y + 10}, 2.0f, good);
            DrawLineEx({tick.x + 5, tick.y + 10}, {tick.x + 11, tick.y + 1}, 2.0f, good);
        } else if (o.state == 2) {
            DrawLineEx({tick.x + 2, tick.y + 2}, {tick.x + 10, tick.y + 10}, 2.0f, bad);
            DrawLineEx({tick.x + 10, tick.y + 2}, {tick.x + 2, tick.y + 10}, 2.0f, bad);
        }
        float ly = cy;
        for (const std::string& line : wrapped[k]) {
            DrawText(line.c_str(), (int)(x + pad + 22), (int)ly, fs, o.state == 0 ? ink : ColorAlpha(c, 0.8f));
            if (o.state == 2) {
                const int lw = MeasureText(line.c_str(), fs);
                DrawLineEx({x + pad + 22, ly + fs * 0.55f}, {x + pad + 22 + lw, ly + fs * 0.55f}, 1.5f,
                           ColorAlpha(bad, 0.8f));
            }
            ly += fs + 3;
        }
        cy += rowH + (wrapped[k].size() - 1) * (fs + 3);
    }

    if (!m_scriptMeters.empty()) {
        cy += 6.0f;
        for (size_t k = 0; k < m_scriptMeters.size(); ++k) {
            const auto& m = m_scriptMeters[k];
            const float f = (float)std::clamp(m.value / (m.max > 0 ? m.max : 100.0), 0.0, 1.0);
            float ly = cy;
            for (const std::string& line : labels[k]) {
                DrawText(line.c_str(), (int)(x + pad), (int)ly, small, dim);
                ly += labelStep;
            }
            const char* num = TextFormat("%.0f / %.0f", m.value, m.max);
            DrawText(num, (int)(x + W - pad - MeasureText(num, small)), (int)cy, small, ink);
            cy += (labels[k].size() - 1) * labelStep;
            const Rectangle bar{x + pad, cy + 17, W - pad * 2, 7};
            DrawRectangleRec(bar, track);
            // Low is the dangerous end: a meter is how much help, morale or
            // time is left, so it warms as it drains.
            const Color fill = f < 0.25f ? bad : f < 0.5f ? accent : good;
            DrawRectangleRec({bar.x, bar.y, bar.width * f, bar.height}, fill);
            cy += meterH;
        }
    }
}

// ─── standing terms: puppets, neutrality, demilitarised ground, aid ─────────
//
// Each is a map that is empty in every world no campaign touched, and every
// hook into the rest of the game checks for that first -- so an ordinary map
// plays byte for byte as it did, and the AI bench cannot see any of it.

int Game::scriptOverlordOf(int cid) const {
    if (cid < 0 || m_scriptOverlord.empty()) return -1;
    auto it = m_scriptOverlord.find(cid);
    return it == m_scriptOverlord.end() ? -1 : it->second;
}

bool Game::scriptNeutralActive(int cid) const {
    if (cid < 0 || m_scriptNeutralUntil.empty()) return false;
    auto it = m_scriptNeutralUntil.find(cid);
    return it != m_scriptNeutralUntil.end() && m_turnNumber < it->second;
}

namespace {
std::string isoOf(const CountryMap& countries, int cid) {
    const Country* c = countries.getCountry(cid);
    return c ? c->isoA3 : std::string();
}
}  // namespace

void Game::scriptPuppetsJoinWar(const std::string& attackerIso, const std::string& defenderIso) {
    const int acid = cidForIso(attackerIso), dcid = cidForIso(defenderIso);
    // Collected first: declaring mutates m_relations, and each declaration
    // below calls back in here for its own pair, which is how an overlord's
    // other puppets are reached. fwd.war's early return ends the recursion.
    std::vector<std::pair<std::string, std::string>> wars;
    for (const auto& [p, o] : m_scriptOverlord) {
        const std::string piso = isoOf(m_countries, p);
        if (piso.empty()) continue;
        if (o == acid && p != dcid) wars.push_back({piso, defenderIso});       // follows its overlord in
        if (o == dcid && p != acid) wars.push_back({attackerIso, piso});       // attacked with it
    }
    // An overlord defends its puppet, and fights the war a script started for it.
    if (const int o = scriptOverlordOf(dcid); o >= 0 && o != acid)
        wars.push_back({isoOf(m_countries, o), attackerIso});
    if (const int o = scriptOverlordOf(acid); o >= 0 && o != dcid)
        wars.push_back({isoOf(m_countries, o), defenderIso});
    if (wars.empty()) return;
    const bool was = m_scriptDeclaring;
    m_scriptDeclaring = true;
    for (const auto& [a, d] : wars) {
        if (a.empty() || d.empty() || a == d) continue;
        printf("[PUPPET] %s enters the war against %s\n", a.c_str(), d.c_str());
        declareWar(a, d, false);
    }
    m_scriptDeclaring = was;
}

void Game::scriptPuppetsMakePeace(const std::string& isoA, const std::string& isoB) {
    const int a = cidForIso(isoA), b = cidForIso(isoB);
    std::vector<std::pair<std::string, std::string>> peaces;
    for (const auto& [p, o] : m_scriptOverlord) {
        const std::string piso = isoOf(m_countries, p);
        if (piso.empty()) continue;
        if (o == a && hasRelation(piso, isoB, &CountryRelation::war)) peaces.push_back({piso, isoB});
        if (o == b && hasRelation(piso, isoA, &CountryRelation::war)) peaces.push_back({piso, isoA});
    }
    for (const auto& [x, y] : peaces) {
        printf("[PUPPET] %s makes peace with %s, as its overlord did\n", x.c_str(), y.c_str());
        makePeace(x, y);
    }
}

void Game::scriptCampaignTurn() {
    if (m_scriptOverlord.empty() && m_scriptNeutralUntil.empty() && m_scriptDmz.empty() &&
        m_scriptAid.empty())
        return;

    // Expired terms go first, so nothing below acts on one that has run out.
    for (auto it = m_scriptNeutralUntil.begin(); it != m_scriptNeutralUntil.end();)
        it = m_turnNumber >= it->second ? m_scriptNeutralUntil.erase(it) : std::next(it);
    for (auto it = m_scriptDmz.begin(); it != m_scriptDmz.end();)
        it = m_turnNumber >= it->second ? m_scriptDmz.erase(it) : std::next(it);
    m_scriptAid.erase(std::remove_if(m_scriptAid.begin(), m_scriptAid.end(),
                                     [&](const ScriptAid& a) { return m_turnNumber >= a.until; }),
                      m_scriptAid.end());

    // Aid: no more than the giver has, so a broke patron pays what it can.
    for (const ScriptAid& a : m_scriptAid) {
        Country* from = m_countries.getCountry(a.from);
        Country* to = m_countries.getCountry(a.to);
        if (!from || !to) continue;
        const double amt = std::clamp(a.amount, 0.0, std::max(0.0, (double)from->treasury));
        from->treasury -= amt;
        to->treasury += amt;
    }

    scriptClearDmz();
    scriptSyncPuppets();
}

void Game::scriptClearDmz() {
    // Demilitarised ground: anyone standing there walks to the nearest
    // province of their own that is not demilitarised, or is stood down.
    // Every country, the owner included -- that is what the term means.
    for (const auto& [pid, until] : m_scriptDmz) {
        auto ait = m_provinceArmies.find(pid);
        if (ait == m_provinceArmies.end() || ait->second.empty()) continue;
        std::vector<ArmyUnit> units;
        units.swap(ait->second);
        for (const ArmyUnit& u : units) {
            int dest = -1;
            if (auto nit = m_provinceNeighbors.find(pid); nit != m_provinceNeighbors.end())
                for (int n : nit->second) {
                    const Province* np = m_provinces.getProvinceById(n);
                    if (np && np->countryId == u.countryId && !m_scriptDmz.count(n)) { dest = n; break; }
                }
            if (dest >= 0) addTroopsTo(dest, u.countryId, u.count, u.type);
            printf("[DMZ] %d troops of %d leave province %d%s\n", u.count, u.countryId, pid,
                   dest >= 0 ? TextFormat(" for %d", dest) : ", stood down");
        }
    }
}

void Game::scriptSyncPuppets() {
    // Puppets kept in line with their overlords, whatever path a war or a
    // peace came by: declareWar's hook covers declarations, but a ceasefire
    // clears the flags directly, and a war can arrive through a rebellion.
    std::vector<std::pair<std::string, std::string>> joins, peaces;
    for (const auto& [p, o] : m_scriptOverlord) {
        const std::string piso = isoOf(m_countries, p), oiso = isoOf(m_countries, o);
        if (piso.empty() || oiso.empty()) continue;
        auto pr = m_relations.find(piso);
        if (pr != m_relations.end())
            for (const auto& [e, rel] : pr->second)
                if (rel.war && cidForIso(e) >= 0 && (e == oiso || !hasRelation(oiso, e, &CountryRelation::war)))
                    peaces.push_back({piso, e});
        auto orr = m_relations.find(oiso);
        if (orr != m_relations.end())
            for (const auto& [e, rel] : orr->second)
                if (rel.war && e != piso && cidForIso(e) >= 0 && !hasRelation(piso, e, &CountryRelation::war))
                    joins.push_back({piso, e});
    }
    for (const auto& [x, y] : peaces) makePeace(x, y);
    if (!joins.empty()) {
        const bool was = m_scriptDeclaring;
        m_scriptDeclaring = true;
        for (const auto& [x, y] : joins) declareWar(x, y, false);
        m_scriptDeclaring = was;
    }
}
