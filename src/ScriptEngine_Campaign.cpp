// OD/MapEngine/6: what a campaign needs from a map script.
//
// docs/design/campaigns-plan.md is the why; docs/scripting.md, "Campaigns", is
// the reference. In short:
//
//   dialog NAME wait               a conversation, and the script waits for it
//   dialog.choice / dialog.chose.KEY / dialog.done
//   objective KEY "text"           objective KEY done|failed|open|remove
//   meter KEY "label" VALUE [MAX]  meter KEY VALUE        meter KEY remove
//   win "text"   lose "text"   message "title" "text"
//   peace A B [take P..] [give P..] [pay N] [grant N] [truce N]
//   truce A B N      cede P.. to ISO      pay A B N
//   secede P.. as ISO "Name" [in peace] [color #RRGGBB]
//   puppet A of B    puppet A free        neutral X [N]      neutral X off
//   demilitarize P.. [N]                  aid A B N [turns T]    aid A B stop
//   join A B [against C]                  reinforce X N [at P..] [as TYPE]
//
// Kept out of ScriptEngine.cpp because that file is the language and this is
// the game a campaign plays: the statements here are thin, and each one goes
// through a door the rest of the game already uses -- a peace through the same
// settlement as a negotiated ceasefire, a province through the same transfer a
// mod uses -- so a campaign cannot do anything the rules would not.

#include "ScriptEngine.h"
#include "Game.h"
#include "i18n/Text.h"

#include "json.hpp"

#include <algorithm>
#include <climits>
#include <cstdio>

namespace {

/// A province token: `12`, `province.12`, or a local holding either.
int provinceOf(const std::string& tok,
               const std::unordered_map<std::string, ScriptValue>& locals) {
    std::string t = tok;
    if (auto it = locals.find(t); it != locals.end()) t = it->second.asString();
    if (t.rfind("province.", 0) == 0) t = t.substr(9);
    try {
        size_t used = 0;
        const int pid = std::stoi(t, &used);
        return used == t.size() ? pid : 0;
    } catch (...) {
        return 0;
    }
}

}  // namespace

// ─── references ────────────────────────────────────────────────────────────

bool ScriptEngine::resolveCampaignRef(const std::string& ref, ScriptValue& out) {
    Game& g = *m_game;
    if (ref.rfind("dialog.", 0) == 0) {
        const std::string f = ref.substr(7);
        if (f == "choice") {
            out = ScriptValue::makeStr(g.m_mapDialogChoices.empty() ? std::string()
                                                                   : g.m_mapDialogChoices.back());
            return true;
        }
        if (f == "done") { out = ScriptValue::makeBool(g.m_mapDialogDone); return true; }
        // A map conversation is on screen right now (any flow's).
        if (f == "busy") { out = ScriptValue::makeBool(g.m_mapDialogActive); return true; }
        if (f.rfind("chose.", 0) == 0) {
            const std::string key = f.substr(6);
            out = ScriptValue::makeBool(std::find(g.m_mapDialogChoices.begin(),
                                                  g.m_mapDialogChoices.end(),
                                                  key) != g.m_mapDialogChoices.end());
            return true;
        }
        return false;
    }
    if (ref.rfind("meter.", 0) == 0) {
        std::string key = ref.substr(6), field;
        if (const size_t dot = key.find('.'); dot != std::string::npos) {
            field = key.substr(dot + 1);
            key = key.substr(0, dot);
        }
        for (const auto& m : g.m_scriptMeters) {
            if (m.key != key) continue;
            if (field == "max") out = ScriptValue::makeFloat(m.max);
            else if (field == "label") out = ScriptValue::makeStr(m.label);
            else out = ScriptValue::makeFloat(m.value);
            return true;
        }
        // A meter nobody has set reads as 0, the way an unset variable reads
        // as empty: a script may ask before it has shown it.
        out = ScriptValue::makeFloat(0.0);
        return true;
    }
    if (ref.rfind("objective.", 0) == 0) {
        const std::string key = ref.substr(10);
        static const char* kStates[] = {"open", "done", "failed"};
        for (const auto& o : g.m_scriptObjectives)
            if (o.key == key) { out = ScriptValue::makeStr(kStates[std::clamp(o.state, 0, 2)]); return true; }
        out = ScriptValue::makeStr("");
        return true;
    }
    // truce.A.B -> turns left (0 when there is none)
    if (ref.rfind("truce.", 0) == 0) {
        const std::string rest = ref.substr(6);
        const size_t dot = rest.find('.');
        if (dot == std::string::npos) return false;
        const int a = g.cidForIso(rest.substr(0, dot)), b = g.cidForIso(rest.substr(dot + 1));
        long long left = 0;
        if (a >= 0 && b >= 0) {
            auto it = g.m_scriptTruces.find({std::min(a, b), std::max(a, b)});
            if (it != g.m_scriptTruces.end()) left = std::max(0, it->second - g.m_turnNumber);
        }
        out = ScriptValue::makeInt(left);
        return true;
    }
    // overlord.X -> the overlord's ISO, or ""
    if (ref.rfind("overlord.", 0) == 0) {
        const int o = g.scriptOverlordOf(g.cidForIso(ref.substr(9)));
        const Country* c = o >= 0 ? g.m_countries.getCountry(o) : nullptr;
        out = ScriptValue::makeStr(c ? c->isoA3 : std::string());
        return true;
    }
    // neutral.X -> turns of neutrality left (9999 until lifted, 0 none)
    if (ref.rfind("neutral.", 0) == 0) {
        const int cid = g.cidForIso(ref.substr(8));
        long long left = 0;
        if (g.scriptNeutralActive(cid)) {
            const int until = g.m_scriptNeutralUntil[cid];
            left = until == INT_MAX ? 9999 : until - g.m_turnNumber;
        }
        out = ScriptValue::makeInt(left);
        return true;
    }
    // demilitarized.PID -> turns left (9999 until lifted, 0 none)
    if (ref.rfind("demilitarized.", 0) == 0) {
        long long left = 0;
        try {
            auto it = g.m_scriptDmz.find(std::stoi(ref.substr(14)));
            if (it != g.m_scriptDmz.end() && g.m_turnNumber < it->second)
                left = it->second == INT_MAX ? 9999 : it->second - g.m_turnNumber;
        } catch (...) {}
        out = ScriptValue::makeInt(left);
        return true;
    }
    // aid.A.B -> what A pays B each turn
    if (ref.rfind("aid.", 0) == 0) {
        const std::string rest = ref.substr(4);
        const size_t dot = rest.find('.');
        if (dot == std::string::npos) return false;
        const int a = g.cidForIso(rest.substr(0, dot)), b = g.cidForIso(rest.substr(dot + 1));
        double amt = 0.0;
        for (const auto& x : g.m_scriptAid)
            if (x.from == a && x.to == b && g.m_turnNumber < x.until) amt += x.amount;
        out = ScriptValue::makeFloat(amt);
        return true;
    }
    // campaign.started: the player is in the game (or nobody is coming: a
    // headless run or a simulation). False while a save re-runs its scripts,
    // so the re-run parks before anything a campaign does to the world.
    if (ref == "campaign.started") {
        out = ScriptValue::makeBool(!g.m_scriptReplaying &&
                                    (g.m_playerCountryId > 0 || g.m_headless || g.m_simulating));
        return true;
    }
    if (ref == "campaign.player") {
        const Country* c = g.m_countries.getCountry(g.m_playerCountryId);
        out = ScriptValue::makeStr(c ? c->isoA3 : std::string());
        return true;
    }
    if (ref == "campaign.id") { out = ScriptValue::makeStr(g.m_mapCampaignId); return true; }
    if (ref == "campaign.outcome") {
        out = ScriptValue::makeStr(g.m_scriptOutcome > 0 ? "won" : g.m_scriptOutcome < 0 ? "lost" : "");
        return true;
    }
    return false;
}

// ─── statements ────────────────────────────────────────────────────────────

bool ScriptEngine::execCampaignStmt(const std::string& kw, const std::vector<std::string>& tokens,
                                    const std::string& line, const std::string& scriptName, int lineNum,
                                    const std::unordered_map<std::string, ScriptValue>& localVars) {
    // i18n-ignore -- statement keywords
    static const char* const kMine[] = {"objective", "meter", "win", "lose", "message",
                                        "peace", "truce", "cede", "pay", "secede", "puppet",
                                        "neutral", "demilitarize", "aid", "join", "reinforce"};
    if (std::none_of(std::begin(kMine), std::end(kMine), [&](const char* k) { return kw == k; }))
        return false;

    Game& g = *m_game;
    auto isoOf = [](Game& gg, int cid) {
        const Country* c = gg.m_countries.getCountry(cid);
        return c ? c->isoA3 : std::string();
    };
    // Translated BEFORE interpolation, so "{var.count} republics" is looked
    // up as written and the number goes into the translation.
    auto text = [&](const std::string& s) {
        const std::string t = g.mapText(s);
        return m_scriptVersion >= 3 ? interpolate(t, localVars) : t;
    };
    auto value = [&](const std::string& s) { return evalExpr(s, localVars); };
    // A country: an ISO code, `country.X`, `player`, or a local holding one.
    auto country = [&](const std::string& tok, std::string& iso) -> bool {
        std::string t = tok;
        if (auto it = localVars.find(t); it != localVars.end()) t = it->second.asString();
        if (t.rfind("country.", 0) == 0) t = t.substr(8);
        if (t == "player") {
            const Country* c = g.m_countries.getCountry(g.m_playerCountryId);
            t = c ? c->isoA3 : "";
        }
        if (t.empty() || g.cidForIso(t) < 0) {
            addError(scriptName, lineNum, kw + ": no country called '" + tok + "'");
            return false;
        }
        iso = t;
        return true;
    };
    // Province tokens from `from` up to a keyword in `stops`; `array.NAME`
    // expands to its members. Unknown provinces are errors, not skipped: a
    // typo in a treaty that silently hands over one province fewer is the
    // kind of bug nobody notices until the campaign is unwinnable.
    auto provinces = [&](size_t& i, std::initializer_list<const char*> stops) {
        std::vector<int> out;
        for (; i < tokens.size(); ++i) {
            const std::string& t = tokens[i];
            if (std::any_of(stops.begin(), stops.end(), [&](const char* s) { return t == s; })) break;
            if (t.rfind("array.", 0) == 0) {
                auto arr = m_arrays.find(t.substr(6));
                if (arr != m_arrays.end())
                    for (const ScriptValue& v : arr->second) {
                        const int pid = provinceOf(v.asString(), localVars);
                        if (pid > 0 && g.m_provinces.getProvinceById(pid)) out.push_back(pid);
                    }
                continue;
            }
            int pid = provinceOf(t, localVars);
            // Not a literal: an expression -- var.target, province.{..}.id.
            if (pid <= 0) pid = (int)value(t).asInt();
            if (pid <= 0 || !g.m_provinces.getProvinceById(pid)) {
                addError(scriptName, lineNum, kw + ": no province '" + t + "'");
                continue;
            }
            out.push_back(pid);
        }
        return out;
    };

    // objective KEY "text"  |  objective KEY done|failed|open|remove
    if (kw == "objective") {
        if (tokens.size() < 3) {
            addError(scriptName, lineNum, "objective: objective <key> \"text\", or <key> done|failed|open|remove");
            return true;
        }
        const std::string& key = tokens[1];
        auto it = std::find_if(g.m_scriptObjectives.begin(), g.m_scriptObjectives.end(),
                               [&](const Game::ScriptObjective& o) { return o.key == key; });
        const std::string& w = tokens[2];
        if (tokens.size() == 3 && (w == "done" || w == "failed" || w == "open" || w == "remove")) {
            if (it == g.m_scriptObjectives.end()) {
                addError(scriptName, lineNum, "objective: no objective '" + key + "'");
                return true;
            }
            if (w == "remove") g.m_scriptObjectives.erase(it);
            else it->state = (w == "done") ? 1 : (w == "failed") ? 2 : 0;
            return true;
        }
        std::string body = w;
        for (size_t i = 3; i < tokens.size(); ++i) body += " " + tokens[i];
        if (it == g.m_scriptObjectives.end())
            g.m_scriptObjectives.push_back({key, text(body), 0});
        else
            it->text = text(body);
        return true;
    }

    // meter KEY "label" VALUE [MAX]  |  meter KEY VALUE  |  meter KEY remove
    if (kw == "meter") {
        if (tokens.size() < 3) {
            addError(scriptName, lineNum, "meter: meter <key> \"label\" <value> [max], or <key> <value>");
            return true;
        }
        const std::string& key = tokens[1];
        auto it = std::find_if(g.m_scriptMeters.begin(), g.m_scriptMeters.end(),
                               [&](const Game::ScriptMeter& m) { return m.key == key; });
        if (tokens.size() == 3 && tokens[2] == "remove") {
            if (it != g.m_scriptMeters.end()) g.m_scriptMeters.erase(it);
            return true;
        }
        // `meter KEY <expr>` when the third word is not quoted: the whole rest
        // of the line is the new value, so `meter aid meter.aid + 15` works.
        const size_t keyAt = line.find(key);
        std::string rest = keyAt == std::string::npos ? "" : line.substr(keyAt + key.size());
        rest.erase(0, rest.find_first_not_of(" \t"));
        if (!rest.empty() && rest.front() != '"') {
            if (it == g.m_scriptMeters.end()) {
                addError(scriptName, lineNum, "meter: '" + key + "' has no label yet -- meter " +
                                              key + " \"label\" <value>");
                return true;
            }
            it->value = value(rest).asFloat();
            return true;
        }
        if (tokens.size() == 3) {
            if (it == g.m_scriptMeters.end()) {
                addError(scriptName, lineNum, "meter: '" + key + "' has no label yet -- meter " +
                                              key + " \"label\" <value>");
                return true;
            }
            it->value = value(tokens[2]).asFloat();
            return true;
        }
        Game::ScriptMeter m;
        m.key = key;
        m.label = text(tokens[2]);
        m.value = value(tokens[3]).asFloat();
        m.max = tokens.size() >= 5 ? value(tokens[4]).asFloat() : 100.0;
        if (m.max <= 0) m.max = 100.0;
        if (it == g.m_scriptMeters.end()) g.m_scriptMeters.push_back(m);
        else *it = m;
        return true;
    }

    // win "text" / lose "text"
    if (kw == "win" || kw == "lose") {
        std::string body;
        for (size_t i = 1; i < tokens.size(); ++i) body += (i > 1 ? " " : "") + tokens[i];
        g.scriptEndCampaign(kw == "win", text(body));
        return true;
    }

    // message "title" "text"
    if (kw == "message") {
        if (tokens.size() < 2) {
            addError(scriptName, lineNum, "message: message \"title\" \"text\"");
            return true;
        }
        std::string body;
        for (size_t i = 2; i < tokens.size(); ++i) body += (i > 2 ? " " : "") + tokens[i];
        printf("[SCRIPT] %s: message: %s -- %s\n", scriptName.c_str(),
               text(tokens[1]).c_str(), text(body).c_str());
        if (!g.m_scriptReplaying && !g.m_headless)
            g.pushPopup(PopupType::SCRIPT_MESSAGE, text(tokens[1]), text(body));
        return true;
    }

    // truce A B N
    if (kw == "truce") {
        std::string a, b;
        if (tokens.size() < 4) {
            addError(scriptName, lineNum, "truce: truce <country> <country> <turns>");
            return true;
        }
        if (!country(tokens[1], a) || !country(tokens[2], b)) return true;
        const int ca = g.cidForIso(a), cb = g.cidForIso(b);
        const long long n = value(tokens[3]).asInt();
        if (n <= 0) g.m_scriptTruces.erase({std::min(ca, cb), std::max(ca, cb)});
        else g.m_scriptTruces[{std::min(ca, cb), std::max(ca, cb)}] = g.m_turnNumber + (int)n;
        return true;
    }

    // pay A B N  -- A pays B, no more than A has
    if (kw == "pay") {
        std::string a, b;
        if (tokens.size() < 4) {
            addError(scriptName, lineNum, "pay: pay <from> <to> <amount>");
            return true;
        }
        if (!country(tokens[1], a) || !country(tokens[2], b)) return true;
        Country* from = g.m_countries.getCountry(g.cidForIso(a));
        Country* to = g.m_countries.getCountry(g.cidForIso(b));
        if (!from || !to) return true;
        double amt = value(tokens[3]).asFloat();
        amt = std::clamp(amt, 0.0, std::max(0.0, (double)from->treasury));
        from->treasury -= amt;
        to->treasury += amt;
        return true;
    }

    // cede P.. to ISO
    if (kw == "cede") {
        size_t i = 1;
        std::vector<int> pids = provinces(i, {"to"});
        std::string iso;
        if (i + 1 >= tokens.size() || tokens[i] != "to") {
            addError(scriptName, lineNum, "cede: cede <province>... to <country>");
            return true;
        }
        if (!country(tokens[i + 1], iso)) return true;
        const int cid = g.cidForIso(iso);
        for (int pid : pids) g.modSetProvinceOwner(pid, cid);
        return true;
    }

    // peace A B [take P..] [give P..] [pay N] [grant N] [truce N]
    //
    // From A's side: A takes provinces from B, gives provinces to B, is paid by
    // B, grants money to B. Settled by applyCeasefireTerms, the code a
    // ceasefire both sides accepted goes through, so a scripted treaty moves
    // ground, money and armies exactly the way a negotiated one would.
    if (kw == "peace") {
        std::string a, b;
        if (tokens.size() < 3) {
            addError(scriptName, lineNum, "peace: peace <country> <country> [take ..] [give ..] [pay N] [grant N] [truce N]");
            return true;
        }
        if (!country(tokens[1], a) || !country(tokens[2], b)) return true;
        CeasefireTerms terms;
        int truceTurns = 0;
        static const std::initializer_list<const char*> kStops = {"take", "give", "pay", "grant", "truce"};
        size_t i = 3;
        while (i < tokens.size()) {
            const std::string w = tokens[i++];
            if (w == "take") {
                auto v = provinces(i, kStops);
                terms.theirProvs.insert(terms.theirProvs.end(), v.begin(), v.end());
            } else if (w == "give") {
                auto v = provinces(i, kStops);
                terms.ourProvs.insert(terms.ourProvs.end(), v.begin(), v.end());
            } else if ((w == "pay" || w == "grant" || w == "truce") && i < tokens.size()) {
                const long long n = std::max(0LL, value(tokens[i++]).asInt());
                if (w == "pay") terms.theirMoney = (int)n;
                else if (w == "grant") terms.ourMoney = (int)n;
                else truceTurns = (int)n;
            } else {
                addError(scriptName, lineNum, "peace: did not understand '" + w + "'");
                return true;
            }
        }
        // Money no one has is not paid: capped at what each side holds, the
        // way the ceasefire screen caps an offer.
        if (const Country* cb = g.m_countries.getCountry(g.cidForIso(b)))
            terms.theirMoney = std::min(terms.theirMoney, std::max(0, (int)cb->treasury));
        if (const Country* ca = g.m_countries.getCountry(g.cidForIso(a)))
            terms.ourMoney = std::min(terms.ourMoney, std::max(0, (int)ca->treasury));
        g.applyCeasefireTerms(a, b, terms, false, true);
        // applyCeasefireTerms ends the war; this makes certain of it for a pair
        // the terms did not touch, and sends both armies home.
        g.makePeace(a, b);
        if (truceTurns > 0) {
            const int ca = g.cidForIso(a), cb = g.cidForIso(b);
            g.m_scriptTruces[{std::min(ca, cb), std::max(ca, cb)}] = g.m_turnNumber + truceTurns;
        }
        printf("[SCRIPT] %s: peace %s-%s: took %zu, gave %zu, paid %d, granted %d, truce %d\n",
               scriptName.c_str(), a.c_str(), b.c_str(), terms.theirProvs.size(),
               terms.ourProvs.size(), terms.theirMoney, terms.ourMoney, truceTurns);
        return true;
    }

    // secede P.. as ISO "Name" [in peace|at war] [color #RRGGBB]
    //
    // Through createRebelCountry, the door a revolt and a release both use, so
    // the new state is a full country -- flag, compass, saved in rebels.json --
    // and only its name, code and colour are the script's.
    if (kw == "secede") {
        size_t i = 1;
        std::vector<int> pids = provinces(i, {"as"});
        if (pids.empty() || i + 2 >= tokens.size() || tokens[i] != "as") {
            addError(scriptName, lineNum, "secede: secede <province>... as <ISO> \"Name\" [in peace] [color #RRGGBB]");
            return true;
        }
        const std::string iso = tokens[i + 1];
        const bool isoOk = iso.size() >= 2 && iso.size() <= 4 &&
                           std::all_of(iso.begin(), iso.end(), [](char c) {
                               return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
                           });
        if (!isoOk) {
            addError(scriptName, lineNum, "secede: '" + iso + "' is not a country code (2-4 capitals or digits)");
            return true;
        }
        if (g.cidForIso(iso) >= 0) {
            addError(scriptName, lineNum, "secede: a country called " + iso + " already exists");
            return true;
        }
        const std::string name = text(tokens[i + 2]);
        bool peaceful = false, hasColor = false;
        Color color{};
        for (size_t k = i + 3; k < tokens.size(); ++k) {
            const std::string& w = tokens[k];
            if ((w == "in" || w == "at") && k + 1 < tokens.size()) {
                peaceful = (w == "in" && tokens[k + 1] == "peace");
                ++k;
            } else if (w == "color" && k + 1 < tokens.size()) {
                std::string hex = tokens[++k];
                if (!hex.empty() && hex[0] == '#') hex = hex.substr(1);
                try {
                    if (hex.size() != 6) throw 0;
                    const unsigned long v = std::stoul(hex, nullptr, 16);
                    color = Color{(unsigned char)(v >> 16), (unsigned char)(v >> 8), (unsigned char)v, 255};
                    hasColor = true;
                } catch (...) {
                    addError(scriptName, lineNum, "secede: colour '" + tokens[k] + "' is not #RRGGBB");
                    return true;
                }
            } else {
                addError(scriptName, lineNum, "secede: did not understand '" + w + "'");
                return true;
            }
        }
        // One parent: every province must belong to the country the first
        // does. A secession that quietly took a neighbour's province too would
        // be a war nobody declared.
        const Province* first = g.m_provinces.getProvinceById(pids.front());
        const int parent = first ? first->countryId : -1;
        std::vector<int> mine;
        for (int pid : pids) {
            const Province* p = g.m_provinces.getProvinceById(pid);
            if (p && p->countryId == parent) mine.push_back(pid);
            else addError(scriptName, lineNum, "secede: province " + std::to_string(pid) +
                                               " is not " + isoOf(g, parent) + "'s; left out");
        }
        if (parent <= 0 || parent == Game::UNC_CID || parent == Game::BLC_CID) {
            addError(scriptName, lineNum, "secede: those provinces belong to no country");
            return true;
        }
        const int cid = g.allocateRebelCid();
        g.m_secedeName = name;
        g.m_secedeIso = iso;
        g.m_secedeHasColor = hasColor;
        g.m_secedeColor = color;
        g.createRebelCountry(cid, parent, mine, peaceful);
        g.m_secedeName.clear();
        g.m_secedeIso.clear();
        g.m_secedeHasColor = false;
        // A release leaves the parent guaranteeing the new state. A scripted
        // secession promises nothing the script did not say: a guarantee is
        // one `set` away if the story wants it.
        if (peaceful) g.m_relations[isoOf(g, parent)][iso].guarantee = false;
        printf("[SCRIPT] %s: %s (%s) secedes from %s with %zu province(s), %s\n", scriptName.c_str(),
               name.c_str(), iso.c_str(), isoOf(g, parent).c_str(), mine.size(),
               peaceful ? "in peace" : "at war");
        return true;
    }

    // puppet A of B  |  puppet A free
    if (kw == "puppet") {
        std::string a, b;
        if (tokens.size() < 3 || !(tokens[2] == "free" || (tokens[2] == "of" && tokens.size() >= 4))) {
            addError(scriptName, lineNum, "puppet: puppet <country> of <overlord>, or puppet <country> free");
            return true;
        }
        if (!country(tokens[1], a)) return true;
        const int ca = g.cidForIso(a);
        if (tokens[2] == "free") {
            g.m_scriptOverlord.erase(ca);
            return true;
        }
        if (!country(tokens[3], b)) return true;
        const int cb = g.cidForIso(b);
        if (ca == cb) {
            addError(scriptName, lineNum, "puppet: a country cannot be its own puppet");
            return true;
        }
        // No circles, however long: B's own chain of overlords must not reach A.
        for (int o = cb, guard = 0; o >= 0 && guard < 64; o = g.scriptOverlordOf(o), ++guard)
            if (o == ca) {
                addError(scriptName, lineNum, "puppet: " + b + " is already under " + a);
                return true;
            }
        // Its foreign policy is now its overlord's: its own alliances lapse,
        // it is at peace with and allied to its overlord.
        for (auto& [other, rel] : g.m_relations[a]) {
            if (other == b || !rel.alliance) continue;
            rel.alliance = false;
            g.m_relations[other][a].alliance = false;
        }
        g.makePeace(a, b);
        g.m_relations[a][b].alliance = true;
        g.m_relations[b][a].alliance = true;
        g.m_scriptOverlord[ca] = cb;
        g.scriptSyncPuppets();
        printf("[SCRIPT] %s: %s is a puppet of %s\n", scriptName.c_str(), a.c_str(), b.c_str());
        return true;
    }

    // neutral X [N]  |  neutral X off
    if (kw == "neutral") {
        std::string x;
        if (tokens.size() < 2) {
            addError(scriptName, lineNum, "neutral: neutral <country> [turns], or neutral <country> off");
            return true;
        }
        if (!country(tokens[1], x)) return true;
        const int cid = g.cidForIso(x);
        if (tokens.size() >= 3 && tokens[2] == "off") {
            g.m_scriptNeutralUntil.erase(cid);
            return true;
        }
        const long long n = tokens.size() >= 3 ? value(tokens[2]).asInt() : 0;
        g.m_scriptNeutralUntil[cid] = n > 0 ? g.m_turnNumber + (int)n : INT_MAX;
        // Neutral means out of every bloc: its alliances lapse, and so does
        // any guarantee it gave. Guarantees OF it stand -- that is how a
        // neutral was usually protected.
        for (auto& [other, rel] : g.m_relations[x]) {
            if (rel.alliance) { rel.alliance = false; g.m_relations[other][x].alliance = false; }
            rel.guarantee = false;
        }
        return true;
    }

    // demilitarize P.. [turns N]  |  demilitarize P.. off
    if (kw == "demilitarize") {
        size_t i = 1;
        std::vector<int> pids = provinces(i, {"turns", "off"});
        if (pids.empty()) {
            addError(scriptName, lineNum, "demilitarize: demilitarize <province>... [turns N], or ... off");
            return true;
        }
        if (i < tokens.size() && tokens[i] == "off") {
            for (int pid : pids) g.m_scriptDmz.erase(pid);
            return true;
        }
        long long n = 0;
        if (i + 1 < tokens.size() && tokens[i] == "turns") n = value(tokens[i + 1]).asInt();
        for (int pid : pids) g.m_scriptDmz[pid] = n > 0 ? g.m_turnNumber + (int)n : INT_MAX;
        g.scriptClearDmz();
        return true;
    }

    // aid A B N [turns T]  |  aid A B stop
    if (kw == "aid") {
        std::string a, b;
        if (tokens.size() < 4) {
            addError(scriptName, lineNum, "aid: aid <from> <to> <amount per turn> [turns T], or aid <from> <to> stop");
            return true;
        }
        if (!country(tokens[1], a) || !country(tokens[2], b)) return true;
        const int ca = g.cidForIso(a), cb = g.cidForIso(b);
        auto& v = g.m_scriptAid;
        v.erase(std::remove_if(v.begin(), v.end(),
                               [&](const Game::ScriptAid& x) { return x.from == ca && x.to == cb; }),
                v.end());
        if (tokens[3] == "stop") return true;
        Game::ScriptAid x;
        x.from = ca;
        x.to = cb;
        x.amount = std::max(0.0, value(tokens[3]).asFloat());
        x.until = INT_MAX;
        if (tokens.size() >= 6 && tokens[4] == "turns") {
            const long long t = value(tokens[5]).asInt();
            if (t > 0) x.until = g.m_turnNumber + (int)t;
        }
        if (x.amount > 0) v.push_back(x);
        return true;
    }

    // join A B [against C]  -- A enters B's wars, on B's side
    if (kw == "join") {
        std::string a, b, c;
        if (tokens.size() < 3 || (tokens.size() >= 4 && (tokens[3] != "against" || tokens.size() < 5))) {
            addError(scriptName, lineNum, "join: join <country> <ally> [against <enemy>]");
            return true;
        }
        if (!country(tokens[1], a) || !country(tokens[2], b)) return true;
        if (tokens.size() >= 5 && !country(tokens[4], c)) return true;
        std::vector<std::string> enemies;
        if (!c.empty()) {
            if (g.hasRelation(b, c, &CountryRelation::war)) enemies.push_back(c);
        } else if (auto r = g.m_relations.find(b); r != g.m_relations.end()) {
            for (const auto& [e, rel] : r->second)
                if (rel.war && e != a && g.cidForIso(e) >= 0) enemies.push_back(e);
        }
        const bool was = g.m_scriptDeclaring;
        g.m_scriptDeclaring = true;
        for (const std::string& e : enemies) g.declareWar(a, e, false);
        g.m_scriptDeclaring = was;
        printf("[SCRIPT] %s: %s joins %s in %zu war(s)\n", scriptName.c_str(), a.c_str(), b.c_str(),
               enemies.size());
        return true;
    }

    // reinforce X N [at P..] [as TYPE]
    //
    // Without `at`, the men go to the front: spread over X's provinces that
    // border a country X is at war with, or to its most populous province if
    // it is at war with nobody.
    if (kw == "reinforce") {
        std::string x;
        if (tokens.size() < 3) {
            addError(scriptName, lineNum, "reinforce: reinforce <country> <men> [at <province>...] [as line|militia|assault|mech]");
            return true;
        }
        if (!country(tokens[1], x)) return true;
        const int cid = g.cidForIso(x);
        const long long men = value(tokens[2]).asInt();
        std::vector<int> at;
        TroopType type = TROOP_LINE;
        size_t i = 3;
        while (i < tokens.size()) {
            const std::string w = tokens[i++];
            if (w == "at") {
                at = provinces(i, {"as"});
            } else if (w == "as" && i < tokens.size()) {
                const std::string id = tokens[i++];
                type = troopTypeFromId(id.c_str());
                if (type == TROOP_LINE && id != TROOP_TYPES[0].id) {
                    addError(scriptName, lineNum, "reinforce: no troop type '" + id + "'");
                    return true;
                }
            } else {
                addError(scriptName, lineNum, "reinforce: did not understand '" + w + "'");
                return true;
            }
        }
        if (men <= 0) return true;
        if (at.empty()) {
            // From the provinces themselves, not provincesOf(): that index is
            // rebuilt at the start of a turn, and a turn-0 script runs before
            // the first one.
            std::vector<int> own;
            for (const auto& [pid, prov] : g.m_provinces.getAllProvinces())
                if (prov.countryId == cid) own.push_back(pid);
            std::sort(own.begin(), own.end());
            for (int pid : own) {
                auto nit = g.m_provinceNeighbors.find(pid);
                if (nit == g.m_provinceNeighbors.end()) continue;
                for (int n : nit->second) {
                    const Province* np = g.m_provinces.getProvinceById(n);
                    if (np && np->countryId != cid && g.atWarCids(cid, np->countryId)) {
                        at.push_back(pid);
                        break;
                    }
                }
            }
            if (at.empty()) {
                int best = -1;
                long long bestPop = -1;
                for (int pid : own) {
                    auto pit = g.m_provincePopulations.find(pid);
                    const long long pop = pit == g.m_provincePopulations.end() ? 0 : pit->second;
                    if (pop > bestPop) { bestPop = pop; best = pid; }
                }
                if (best >= 0) at.push_back(best);
            }
        }
        if (at.empty()) {
            addError(scriptName, lineNum, "reinforce: " + x + " has nowhere to put them");
            return true;
        }
        const long long each = men / (long long)at.size(), rest = men % (long long)at.size();
        for (size_t k = 0; k < at.size(); ++k) {
            const long long n = each + ((long long)k < rest ? 1 : 0);
            if (n > 0) g.addTroopsTo(at[k], cid, (int)std::min<long long>(n, INT_MAX), type);
        }
        printf("[SCRIPT] %s: %lld %s for %s over %zu province(s)\n", scriptName.c_str(), men,
               TROOP_TYPES[(int)type].id, x.c_str(), at.size());
        return true;
    }
    return false;
}

// ─── waiting on a conversation ─────────────────────────────────────────────

void ScriptEngine::resumeConditionWaits() {
    if (m_suspended.empty()) return;
    std::vector<SuspendedScript> pending;
    pending.swap(m_suspended);
    for (auto& s : pending) {
        if (s.waitUntilTurn >= 0) { m_suspended.push_back(std::move(s)); continue; }
        std::unordered_map<std::string, ScriptValue> lv;
        m_scriptVersion = s.version;
        if (evalExpr(waitCondition(s.lines[s.resumeLine]), lv).asBool()) {
            printf("[SCRIPT] Resuming script: %s\n", s.name.c_str());
            runLines(s.name, std::move(s.lines), s.resumeLine + 1);
        } else {
            m_suspended.push_back(std::move(s));
        }
    }
}

void ScriptEngine::onDialogueClosed() { resumeConditionWaits(); }
void ScriptEngine::onPlayerChosen() { resumeConditionWaits(); }

// ─── surviving a save ──────────────────────────────────────────────────────

namespace {

nlohmann::json valueJson(const ScriptValue& v) {
    nlohmann::json j;
    switch (v.type) {
        case ScriptValue::INT:    j = {{"i", v.intVal}}; break;
        case ScriptValue::FLOAT:  j = {{"f", v.floatVal}}; break;
        case ScriptValue::STRING: j = {{"s", v.strVal}}; break;
        case ScriptValue::BOOL:   j = {{"b", v.boolVal}}; break;
        default:                  j = nlohmann::json::object(); break;
    }
    return j;
}

ScriptValue valueFrom(const nlohmann::json& j) {
    if (j.contains("i")) return ScriptValue::makeInt(j["i"].get<long long>());
    if (j.contains("f")) return ScriptValue::makeFloat(j["f"].get<double>());
    if (j.contains("s")) return ScriptValue::makeStr(j["s"].get<std::string>());
    if (j.contains("b")) return ScriptValue::makeBool(j["b"].get<bool>());
    return {};
}

}  // namespace

std::string ScriptEngine::saveState() const {
    nlohmann::json j;
    j["v"] = 1;
    nlohmann::json g = nlohmann::json::object();
    for (const auto& [k, v] : m_globals) g[k] = valueJson(v);
    j["globals"] = g;
    nlohmann::json arr = nlohmann::json::object();
    for (const auto& [k, vs] : m_arrays) {
        nlohmann::json a = nlohmann::json::array();
        for (const auto& v : vs) a.push_back(valueJson(v));
        arr[k] = a;
    }
    j["arrays"] = arr;
    nlohmann::json lst = nlohmann::json::object();
    for (const auto& [k, vs] : m_lists) {
        nlohmann::json a = nlohmann::json::array();
        for (const auto& v : vs) a.push_back(valueJson(v));
        lst[k] = a;
    }
    j["lists"] = lst;
    // A parked flow is saved by NAME AND LINE. Its text is re-read from the
    // map on load, so the save does not carry a second copy of every script --
    // and a map edited since cannot resume a flow at a line that now means
    // something else without the check in loadState noticing.
    nlohmann::json sus = nlohmann::json::array();
    for (const auto& s : m_suspended) {
        nlohmann::json e;
        e["name"] = s.name;
        e["line"] = s.resumeLine;
        e["turn"] = s.waitUntilTurn;
        e["version"] = s.version;
        e["text"] = (s.resumeLine >= 0 && s.resumeLine < (int)s.lines.size()) ? s.lines[s.resumeLine] : "";
        sus.push_back(e);
    }
    j["suspended"] = sus;
    return j.dump();
}

void ScriptEngine::loadState(const std::string& json) {
    nlohmann::json j;
    try { j = nlohmann::json::parse(json); } catch (...) {
        printf("[SCRIPT] saved script state is unreadable; scripts keep their re-run state\n");
        return;
    }
    m_globals.clear();
    m_arrays.clear();
    m_lists.clear();
    if (j.contains("globals"))
        for (auto& [k, v] : j["globals"].items()) m_globals[k] = valueFrom(v);
    if (j.contains("arrays"))
        for (auto& [k, a] : j["arrays"].items())
            for (auto& v : a) m_arrays[k].push_back(valueFrom(v));
    if (j.contains("lists"))
        for (auto& [k, a] : j["lists"].items())
            for (auto& v : a) m_lists[k].push_back(valueFrom(v));

    // The re-run parked its flows at their FIRST wait. Those are replaced
    // wholesale by the ones the save had reached.
    m_suspended.clear();
    if (!j.contains("suspended")) return;
    for (auto& e : j["suspended"]) {
        const std::string name = e.value("name", "");
        // A spawned task is "<script> [<label>]" and runs over its script's
        // whole text, which is what spawn captured.
        std::string base = name;
        if (const size_t br = base.find(" ["); br != std::string::npos) base = base.substr(0, br);
        auto src = m_entrySource.find(base);
        if (src == m_entrySource.end()) {
            addError(base, 0, "saved flow belongs to a script this map no longer has");
            continue;
        }
        std::vector<std::string> lines, stack;
        if (!preprocess(base, src->second, lines, stack)) continue;
        SuspendedScript s{name, std::move(lines), e.value("line", 0)};
        s.waitUntilTurn = e.value("turn", -1);
        s.version = e.value("version", (int)ENGINE_VERSION);
        if (s.resumeLine < 0 || s.resumeLine >= (int)s.lines.size() ||
            s.lines[s.resumeLine] != e.value("text", std::string())) {
            addError(base, s.resumeLine + 1,
                     "the map's script changed since this save; a waiting flow was dropped");
            continue;
        }
        m_suspended.push_back(std::move(s));
    }
    printf("[SCRIPT] restored %zu waiting flow(s), %zu variable(s)\n",
           m_suspended.size(), m_globals.size());
}
