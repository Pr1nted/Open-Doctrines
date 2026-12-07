#include "ScriptEngine.h"
#include "script/Dialects.h"
#include "script/Expr.h"
#include "Game.h"
#include "mods/ModManager.h"
#include "GameInternals.h"
#include <cctype>
#include <cstring>
#include <sstream>
#include <algorithm>
#include <cmath>

ScriptEngine::ScriptEngine(Game* game) : m_game(game) {}

std::vector<std::string> ScriptEngine::tokenize(const std::string& line) {
    std::vector<std::string> tokens;
    std::string cur;
    bool inQuote = false;
    for (size_t i = 0; i < line.size(); i++) {
        char c = line[i];
        if (c == '"') { inQuote = !inQuote; continue; }
        if (c == ' ' || c == '\t') {
            if (!inQuote && !cur.empty()) { tokens.push_back(cur); cur.clear(); }
            else if (inQuote) cur += c;
        } else {
            cur += c;
        }
    }
    if (!cur.empty()) tokens.push_back(cur);
    return tokens;
}

void ScriptEngine::addError(const std::string& scriptName, int lineNum, const std::string& msg) {
    // Inside a try, the error becomes a value the script can handle rather
    // than a line in the error list. The FIRST one wins: a catch block reads
    // what went wrong, and later failures in the same try would overwrite the
    // thing it is about to report.
    if (m_tryDepth > 0) {
        if (!m_errorCaught) { m_errorCaught = true; m_caughtMsg = msg; }
        return;
    }
    m_errors.push_back({scriptName, msg, lineNum});
    printf("[SCRIPT] Error in %s line %d: %s\n", scriptName.c_str(), lineNum, msg.c_str());
}

bool ScriptEngine::isEntrypoint(const std::string& content) {
    std::istringstream ss(content);
    std::string line;
    while (std::getline(ss, line)) {
        size_t start = line.find_first_not_of(" \t\r");
        if (start == std::string::npos) continue;
        return line.compare(start, 14, "#OD/MapEngine/") == 0;
    }
    return false;
}

// ── What opens a block, in ONE place ──
//
// Five scanners walk the lines looking for the end of a block, and three of
// them listed `if unless foreach while for repeat` while two listed only
// `if foreach while`. The two short lists were wrong in a way that needed a
// script to use the version 2 loops before it showed:
//
//   * runLines' segment scanner counted the `next` that closes a `repeat`
//     without counting the `repeat` that opened it, so depth went NEGATIVE
//     and the next TOP-LEVEL `waitUntil` was rejected as nested -- in a
//     script whose blocks were all balanced;
//   * the foreach block finder ended a `foreach` at the `next` of a `for`
//     nested inside it.
//
// So there is one list. A seventh block statement cannot now be added to five
// scanners and forgotten in two.
static bool opensBlock(const std::string& kw) {
    // i18n-ignore: statement keywords are the same word in every language
    return kw == "if" || kw == "unless" || kw == "foreach" ||
           kw == "while" || kw == "for" || kw == "repeat";
}
static bool closesBlock(const std::string& kw) {
    // i18n-ignore
    return kw == "endif" || kw == "next" || kw == "endwhile";
}

bool ScriptEngine::runScripts(const std::unordered_map<std::string, std::string>& scriptData) {
    m_errors.clear();
    m_suspended.clear();
    m_globals.clear();
    m_arrays.clear();
    m_lists.clear();

    // First pass: index every script by name — the include universe
    m_library.clear();
    for (auto& [path, content] : scriptData) {
        if (path.rfind("scripts/", 0) != 0) continue;
        if (path.back() == '/') continue;
        std::string name = path.substr(8);
        if (name.size() > 4 && name.substr(name.size() - 4) == ".txt")
            name = name.substr(0, name.size() - 4);
        m_library[name] = content;
    }

    // Second pass: run only entrypoints (files carrying the #OD/MapEngine/
    // header); the rest are libraries reachable via `include`
    for (auto& [name, content] : m_library) {
        if (!isEntrypoint(content)) {
            printf("[SCRIPT] Library (not run): %s\n", name.c_str());
            continue;
        }
        // ── `volatile <dialect>`: the file is not written in this language ──
        //
        // Translate it to native script text FIRST, then run that through the
        // one preprocessor and the one interpreter. A dialect never gets an
        // evaluator of its own: see the long note in script/Dialects.h.
        std::string source = content;
        std::string dialectName;
        if (odscript::parseVolatile(odscript::headerLineOf(content), dialectName)) {
            const odscript::Dialect* d = odscript::findDialect(dialectName);
            if (!d) {
                addError(name, 1, "volatile: this build has no '" + dialectName +
                                  "' dialect (it has: " + odscript::dialectNames() + ")");
                continue;
            }
            printf("[SCRIPT] Translating %s from the %s dialect (revision %d)\n",
                   name.c_str(), d->name, d->version);
            odscript::DialectResult tr = d->translate(odscript::bodyAfterHeader(content));
            for (const odscript::DialectDiag& g : tr.diags) {
                // A note is PRINTED, not recorded as an error: a GD5 event
                // with no counterpart here is the expected case, and a map
                // that mostly translates must still load. Only a fatal one --
                // nothing usable came out -- is an error.
                if (g.fatal) addError(name, 1, dialectName + ": " + g.message);
                else printf("[SCRIPT] %s (%s): %s\n", name.c_str(), d->name, g.message.c_str());
            }
            if (!tr.ok) continue;
            // The header is re-attached because the translation is native text
            // with no header of its own, and preprocess() reads the engine
            // version off it. So a `volatile` file still pins a version, and
            // the dialect cannot emit a statement that version lacks.
            source = odscript::headerLineOf(content) + "\n" + tr.nativeText;
        }

        printf("[SCRIPT] Running script: %s\n", name.c_str());
        m_entrySource[name] = source;
        std::vector<std::string> lines;
        std::vector<std::string> stack;
        if (preprocess(name, source, lines, stack))
            runLines(name, std::move(lines), 0);
    }
    return m_errors.empty();
}

bool ScriptEngine::preprocess(const std::string& name, const std::string& content,
                              std::vector<std::string>& outLines,
                              std::vector<std::string>& includeStack) {
    if (includeStack.size() > 16) {
        addError(name, 0, "include depth exceeded (16)");
        return false;
    }
    if (std::find(includeStack.begin(), includeStack.end(), name) != includeStack.end()) {
        addError(name, 0, "circular include of '" + name + "'");
        return false;
    }
    includeStack.push_back(name);

    std::istringstream ss(content);
    std::string line;
    int lineNum = 0;
    bool ok = true;
    while (std::getline(ss, line)) {
        lineNum++;
        size_t start = line.find_first_not_of(" \t\r");
        if (start == std::string::npos) continue;
        line = line.substr(start);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t'))
            line.pop_back();
        if (line.empty()) continue;
        if (line[0] == '#') {
            if (line.rfind("#OD/MapEngine/", 0) == 0) {
                int ver = 0;
                sscanf(line.c_str() + 14, "%d", &ver);
                m_scriptVersion = ver;
                if (ver < MIN_ENGINE_VERSION || ver > ENGINE_VERSION) {
                    addError(name, lineNum, "Unsupported script engine version " + std::to_string(ver) +
                                            " (this build runs " + std::to_string(MIN_ENGINE_VERSION) +
                                            "-" + std::to_string(ENGINE_VERSION) + ")");
                    ok = false;
                    break;
                }
            }
            continue;
        }
        auto tokens = tokenize(line);
        if (!tokens.empty() && tokens[0] == "include") {
            if (tokens.size() < 2) {
                addError(name, lineNum, "include: missing script name");
                continue;
            }
            std::string inc = tokens[1];
            if (inc.size() > 4 && inc.substr(inc.size() - 4) == ".txt")
                inc = inc.substr(0, inc.size() - 4);
            auto it = m_library.find(inc);
            if (it == m_library.end()) {
                addError(name, lineNum, "include: script '" + inc + "' not found");
                continue;
            }
            preprocess(inc, it->second, outLines, includeStack); // errors already recorded
            continue;
        }
        // ── `dialog NAME wait` (6) is a dialogue and a wait for its end ──
        //
        // Rewritten here into the two statements it means, so there is one
        // implementation of each: the dialogue opens, and the flow parks on
        // the ordinary top-level waitUntil, which onDialogueClosed() re-tests
        // the moment the player answers. Being a real waitUntil, it is held to
        // the same rule -- top level only -- and reported the same way.
        if (m_scriptVersion >= 6 && tokens.size() == 3 && tokens[0] == "dialog" &&
            tokens[2] == "wait") {
            // ...and FIRST waits for any conversation already open to close.
            // There is one dialogue on screen at a time and one set of
            // answers, so a second flow opening its own while another's was
            // up replaced it, and the first flow read the second's answer. A
            // campaign with a watcher per front could not avoid that by
            // scheduling. The flow that opened the first parked on its
            // dialog.done before this one parked here, so it resumes -- and
            // reads its answer -- before this one gets the slot.
            outLines.push_back("waitUntil not dialog.busy");
            outLines.push_back("dialog " + tokens[1]);
            outLines.push_back("waitUntil dialog.done");
            continue;
        }
        outLines.push_back(line);
    }
    includeStack.pop_back();
    return ok;
}

bool ScriptEngine::isWaitLine(const std::string& line) {
    return line.rfind("waitUntil", 0) == 0 &&
           (line.size() == 9 || line[9] == ' ' || line[9] == '\t' || line[9] == '(');
}

bool ScriptEngine::isWaitTurnsLine(const std::string& line) {
    if (line.rfind("wait", 0) != 0) return false;
    if (line.size() < 5 || (line[4] != ' ' && line[4] != '\t')) return false;
    // "... turns" or "... turn" at the end, which is what separates this from
    // any other statement that happens to begin with the word.
    std::string t = line;
    while (!t.empty() && (t.back() == ' ' || t.back() == '\t')) t.pop_back();
    const size_t sp = t.find_last_of(" \t");
    if (sp == std::string::npos) return false;
    const std::string last = t.substr(sp + 1);
    return last == "turns" || last == "turn";
}

std::string ScriptEngine::waitTurnsCount(const std::string& line) {
    std::string t = line;
    while (!t.empty() && (t.back() == ' ' || t.back() == '\t')) t.pop_back();
    const size_t sp = t.find_last_of(" \t");
    std::string mid = t.substr(4, sp - 4);
    const size_t s0 = mid.find_first_not_of(" \t");
    if (s0 == std::string::npos) return "1";
    mid = mid.substr(s0);
    while (!mid.empty() && (mid.back() == ' ' || mid.back() == '\t')) mid.pop_back();
    return mid.empty() ? "1" : mid;
}

std::string ScriptEngine::waitCondition(const std::string& line) {
    std::string expr = line.substr(9); // past "waitUntil"
    size_t s = expr.find_first_not_of(" \t");
    expr = (s == std::string::npos) ? "" : expr.substr(s);
    while (!expr.empty() && (expr.back() == ' ' || expr.back() == '\t')) expr.pop_back();
    // Accept waitUntil(cond) form: strip one surrounding paren pair
    if (expr.size() >= 2 && expr.front() == '(' && expr.back() == ')')
        expr = expr.substr(1, expr.size() - 2);
    return expr;
}

// OD_SCRIPT_COVER: which labels a run passed, by falling into one, jumping to
// it or spawning at it -- for tools/campaign_routes.py to report the ones no
// route reaches. A spawned flow is named "script [label]"; the script is the
// part before the bracket.
void ScriptEngine::coverLabel(const std::string& flow, const std::string& label) const {
    static const bool cover = getenv("OD_SCRIPT_COVER") != nullptr;
    if (!cover) return;
    const std::string script = flow.substr(0, flow.find(" ["));
    fprintf(stderr, "[COVER] %s %s %d\n", script.c_str(), label.c_str(), m_game->m_turnNumber);
}

void ScriptEngine::runLines(const std::string& name, std::vector<std::string> lines, int startLine) {
    runFlow(name, std::move(lines), startLine);

    // Tasks spawned along the way run once the spawner is done with its own
    // segment -- and that includes a spawner that PARKS. The drain used to sit
    // at the end of the flow, which every `wait` and `waitUntil` returns past,
    // so a script that spawned its watchers and then waited for anything
    // silently lost them all. Drained iteratively rather than recursively so a
    // task that spawns a task does not grow the C++ stack.
    while (!m_pendingTasks.empty()) {
        PendingTask t = std::move(m_pendingTasks.front());
        m_pendingTasks.erase(m_pendingTasks.begin());
        int at = -1;
        for (int i2 = 0; i2 < (int)t.lines.size(); ++i2) {
            auto lt = tokenize(t.lines[i2]);
            if (lt.size() >= 2 && lt[0] == "label" && lt[1] == t.label) { at = i2; break; }
        }
        if (at < 0) { addError(t.name, 0, "spawn: no label '" + t.label + "'"); continue; }
        coverLabel(t.name, t.label);
        runFlow(t.name + " [" + t.label + "]", std::move(t.lines), at + 1);
    }
}

void ScriptEngine::runFlow(const std::string& name, std::vector<std::string> lines, int startLine) {
    int pc = startLine;
    long long jumps = 0;
    while (pc < (int)lines.size()) {
        // ── `wait 5 turns` ──
        //
        // Sugar for the commonest waitUntil there is. The TARGET is worked out
        // when the script parks rather than written into the line, so a script
        // that loops back over the same `wait` -- label, wait, jump label,
        // which is how a map writes "every five turns" -- waits five more each
        // time instead of racing through a date that has already passed.
        if (isWaitTurnsLine(lines[pc])) {
            // A version 1 file gets version 1's language, here as everywhere:
            // this statement never reaches executeBlock, so the gate that
            // catches the other version 2 keywords cannot see it.
            if (const int need = statementMinVersion("wait"); m_scriptVersion < need) {
                addError(name, pc + 1,
                         "'wait' needs engine version " + std::to_string(need) +
                         "; this script declares " + std::to_string(m_scriptVersion) +
                         " (change the header to #OD/MapEngine/" + std::to_string(need) + ")");
                pc++;
                continue;
            }
            const std::string cnt = waitTurnsCount(lines[pc]);
            std::unordered_map<std::string, ScriptValue> lv;
            long long n = evalExpr(cnt, lv).asInt();
            if (n < 1) n = 1;
            SuspendedScript sus{name, std::move(lines), pc};
            sus.waitUntilTurn = m_game->m_turnNumber + (int)n;
            sus.version = m_scriptVersion;
            m_suspended.push_back(std::move(sus));
            return;
        }
        if (isWaitLine(lines[pc])) {
            std::string expr = waitCondition(lines[pc]);
            if (expr.empty()) {
                addError(name, pc + 1, "waitUntil: missing condition");
                pc++;
                continue;
            }
            std::unordered_map<std::string, ScriptValue> lv;
            if (!evalExpr(expr, lv).asBool()) {
                // Park here; tick() re-tests the condition each turn
                SuspendedScript sus{name, std::move(lines), pc};
                sus.version = m_scriptVersion;
                m_suspended.push_back(std::move(sus));
                return;
            }
            pc++;
            continue;
        }
        // Gather the segment up to the next top-level waitUntil (block depth
        // aware); nested waitUntils are rejected — top level only
        int depth = 0, end = pc;
        while (end < (int)lines.size()) {
            auto t = tokenize(lines[end]);
            if (!t.empty()) {
                if (opensBlock(t[0])) depth++;
                else if (closesBlock(t[0])) depth--;
                else if (isWaitLine(lines[end]) || isWaitTurnsLine(lines[end])) {
                    // `wait N turns` parks exactly like a waitUntil, so the
                    // segment has to END here too. Without this the wait fell
                    // inside the segment, executeBlock met a statement it does
                    // not know, and the script reported "Unknown command: wait"
                    // while running straight past the pause.
                    if (depth == 0) break;
                    // i18n-ignore: a script error names the statement, and a
                    // statement's spelling is the same in every language.
                    const char* which = isWaitLine(lines[end]) ? "waitUntil" : "wait N turns";
                    addError(name, end + 1, std::string(which) +
                             " is only allowed at top level (not inside if/foreach/while)");
                    // BLANK, not a `# comment`: comments are stripped in
                    // preprocess(), which ran long before this rewrite, so a
                    // `#` reaching executeBlock is reported as "Unknown
                    // command: #" -- a second, confusing error for one fault.
                    (void)which;
                    lines[end].clear();
                }
            }
            end++;
        }
        std::vector<std::string> segment(lines.begin() + pc, lines.begin() + end);
        std::unordered_map<std::string, ScriptValue> localVars;
        int idx = 0;
        // `spawn` needs every line, not this segment; restored after because
        // the drain below re-enters runLines.
        const std::vector<std::string>* outerLines = m_scriptLines;
        m_scriptLines = &lines;
        executeBlock(segment, idx, name, localVars);
        m_scriptLines = outerLines;

        if (m_stopped) { m_stopped = false; return; }
        if (!m_jumpLabel.empty()) {
            // Resolved here, against every line, so a jump can cross the
            // waitUntil boundaries this loop splits on.
            const std::string want = m_jumpLabel;
            m_jumpLabel.clear();
            int found = -1;
            for (int i2 = 0; i2 < (int)lines.size(); ++i2) {
                auto lt = tokenize(lines[i2]);
                if (lt.size() >= 2 && lt[0] == "label" && lt[1] == want) { found = i2; break; }
            }
            if (found < 0) {
                addError(name, pc + 1, "jump: no label '" + want + "'");
                return;
            }
            // A jump BACKWARDS is a loop, and a script that jumps to its own
            // label forever would hang the game on the turn it loaded.
            if (++jumps > 100000) {
                addError(name, pc + 1, "jump: too many jumps (a loop that never ends?)");
                return;
            }
            coverLabel(name, want);
            pc = found + 1;
            continue;
        }
        pc = end;
    }
}

void ScriptEngine::tick() {
    if (m_suspended.empty()) return;
    std::vector<SuspendedScript> pending;
    pending.swap(m_suspended);
    for (auto& s : pending) {
        if (s.waitUntilTurn >= 0) {
            if (m_game->m_turnNumber >= s.waitUntilTurn) {
                printf("[SCRIPT] Resuming script: %s\n", s.name.c_str());
                m_scriptVersion = s.version;
                runLines(s.name, std::move(s.lines), s.resumeLine + 1);
            } else {
                m_suspended.push_back(std::move(s));
            }
            continue;
        }
        std::string expr = waitCondition(s.lines[s.resumeLine]);
        std::unordered_map<std::string, ScriptValue> lv;
        m_scriptVersion = s.version;
        if (evalExpr(expr, lv).asBool()) {
            printf("[SCRIPT] Resuming script: %s\n", s.name.c_str());
            runLines(s.name, std::move(s.lines), s.resumeLine + 1);
        } else {
            m_suspended.push_back(std::move(s));
        }
    }
}

void ScriptEngine::ProvinceLocals::set(const std::string& key, const ScriptValue& val) {
    auto it = m_vars.find(key);
    if (it == m_vars.end()) m_added.push_back(key);
    else                    m_saved.emplace_back(key, it->second);
    m_vars[key] = val;
}

void ScriptEngine::ProvinceLocals::restore() {
    // Newest first: one iteration of a loop binds each key once, but a nested
    // loop may have bound the same key again, and the last value saved for it
    // is the one that was there when THIS scope started.
    for (auto it = m_saved.rbegin(); it != m_saved.rend(); ++it) m_vars[it->first] = it->second;
    for (const std::string& k : m_added) m_vars.erase(k);
    m_saved.clear();
    m_added.clear();
}

void ScriptEngine::bindProvinceLocals(ProvinceLocals& scope, int pid) {
    const Province* prov = m_game->m_provinces.getProvinceById(pid);
    scope.set("province", ScriptValue::makeInt(pid));
    scope.set("province.id", ScriptValue::makeInt(pid));
    scope.set("province.population", ScriptValue::makeInt(
        m_game->m_provincePopulations.count(pid) ? m_game->m_provincePopulations[pid] : 0));
    auto indIt = m_game->m_provinceIndustry.find(pid);
    const int indLevel  = (indIt != m_game->m_provinceIndustry.end()) ? indIt->second.level : 0;
    const int fortLevel = (indIt != m_game->m_provinceIndustry.end()) ? indIt->second.fortification : 0;
    scope.set("province.industry", ScriptValue::makeInt(indLevel));
    scope.set("province.fortification", ScriptValue::makeInt(fortLevel));

    // THE OWNER IS READ, NOT ASSUMED. The country loop could hardcode its own
    // ISO here because every province it visited was its own; a neighbour loop
    // crosses borders by definition, and the one field it exists to be asked
    // about is who holds the next province along.
    const int ownerCid = prov ? prov->countryId : -1;
    const Country* owner = (ownerCid >= 0) ? m_game->m_countries.getCountry(ownerCid) : nullptr;
    scope.set("province.owner", ScriptValue::makeStr(owner ? owner->isoA3 : ""));

    long long men = 0;
    auto paIt = m_game->m_provinceArmies.find(pid);
    if (paIt != m_game->m_provinceArmies.end())
        for (const ArmyUnit& u : paIt->second)
            if (u.countryId == ownerCid) men += u.count;
    scope.set("province.troops", ScriptValue::makeInt(men));
    scope.set("province.district",
              resolveRef("province." + std::to_string(pid) + ".district", {}));
    const int monKind = m_game->monumentKindAt(pid);
    scope.set("province.monument", ScriptValue::makeStr(
        monKind < 0 ? "" : odmon::kindKey((odmon::Kind)monKind)));
    scope.set("province.monument_level", ScriptValue::makeInt(m_game->monumentLevelAt(pid)));
    scope.set("province.monument_active", ScriptValue::makeBool(m_game->monumentActiveAt(pid)));
}

bool ScriptEngine::executeBlock(const std::vector<std::string>& lines, int& lineIdx,
                                const std::string& scriptName,
                                const std::unordered_map<std::string, ScriptValue>& localVars) {
    while (lineIdx < (int)lines.size()) {
        std::string line = lines[lineIdx];
        auto tokens = tokenize(line);
        if (tokens.empty()) { lineIdx++; continue; }

        // ── C-STYLE SHORTHANDS, NORMALISED TO `set` ──
        //
        // `var.i++`, `++var.i`, `var.i--`, `--var.i`, and a bare assignment
        // like `var.gold += 100` or `country.USA.treasury = 5000` with no
        // leading `set`. Each is rewritten into the `set` form and then runs
        // through exactly one implementation, so the shorthand cannot drift
        // from the statement it stands for.
        //
        // Unambiguous because a statement here always begins with a keyword;
        // a line starting with a reference was previously "Unknown command".
        // Nothing that used to work changes meaning.
        {
            const std::string t = odscript::normaliseAssignment(line);
            if (!t.empty() && t != line) {
                line = t;
                tokens = tokenize(line);
                if (tokens.empty()) { lineIdx++; continue; }
            }
        }

        // Check for block-ending keywords
        std::string kw = tokens[0];

        // A version 1 file gets version 1's language. Refused with the fix in
        // the message, because the alternative -- running it anyway -- means
        // the header is decoration and a map that pins a version still breaks
        // when the engine moves.
        if (const int need = statementMinVersion(kw); m_scriptVersion < need) {
            addError(scriptName, lineIdx + 1,
                     "'" + kw + "' needs engine version " + std::to_string(need) +
                     "; this script declares " + std::to_string(m_scriptVersion) +
                     " (change the header to #OD/MapEngine/" + std::to_string(need) + ")");
            lineIdx++;
            continue;
        }
        if (kw == "endif" || kw == "next" || kw == "else" || kw == "elseif" || kw == "endwhile") {
            return true; // block ended — caller handles
        }

        // label <name> — a marker. Costs nothing at runtime.
        if (kw == "label") {
            if (tokens.size() >= 2) coverLabel(scriptName, tokens[1]);
            lineIdx++; continue;
        }

        // jump <name> — resume at that label, unwinding whatever is open.
        if (kw == "jump") {
            if (tokens.size() < 2) {
                addError(scriptName, lineIdx + 1, "jump: which label?");
                lineIdx++; continue;
            }
            m_jumpLabel = tokens[1];
            return true;              // unwind; runLines finds the label
        }

        // dialog <name> — play a dialogue the map carries.
        //
        // The same window, markup and cast machinery the tutorial uses, with
        // the script and the portraits coming out of the .odmap instead of
        // data/. A map that has no such dialogue says so rather than failing
        // silently, because a missing call is invisible on screen.
        if (kw == "dialog") {
            if (tokens.size() < 2) {
                addError(scriptName, lineIdx + 1, "dialog: which dialogue?");
                lineIdx++; continue;
            }
            if (!m_game->beginMapDialogue(tokens[1]))
                addError(scriptName, lineIdx + 1,
                         "dialog: no dialog/" + tokens[1] + ".oddlg in this map");
            lineIdx++;
            continue;
        }

        // The campaign statements (6): objective, meter, win, lose, message,
        // peace, truce, cede, pay. See ScriptEngine_Campaign.cpp.
        if (execCampaignStmt(kw, tokens, line, scriptName, lineIdx + 1, localVars)) {
            lineIdx++;
            continue;
        }

        // spawn <label> — start another flow there; this one carries on.
        if (kw == "spawn") {
            if (tokens.size() < 2) {
                addError(scriptName, lineIdx + 1, "spawn: which label?");
                lineIdx++; continue;
            }
            if ((int)(m_pendingTasks.size() + m_suspended.size()) >= MAX_LIVE_TASKS) {
                addError(scriptName, lineIdx + 1,
                         "spawn: too many tasks (limit " + std::to_string(MAX_LIVE_TASKS) + ")");
                lineIdx++; continue;
            }
            // The whole script, not this segment -- see m_scriptLines.
            m_pendingTasks.push_back(
                {scriptName, m_scriptLines ? *m_scriptLines : lines, tokens[1]});
            lineIdx++;
            continue;
        }

        // stop — end the script here, without it being an error.
        // fog reveal <ISO> <pid>
        // fog sight  <ISO> <x> <y> <radius>
        // fog clear  <ISO>
        //
        // ONE keyword with subcommands rather than three. Every word the
        // language takes is a word a mod can never register again
        // (ScriptCommands.h), so the language spends them one at a time.
        //
        // A grant is a WATCHPOST: it is folded into the country's sight every
        // time the fog is recomputed and it is saved with the world, so a
        // scenario can say "this country has watched the straits since 1936"
        // and have it still be true after a reload.
        if (kw == "fog") {
            if (tokens.size() < 3) {
                addError(scriptName, lineIdx + 1,
                         "fog: expected reveal/sight/clear and a country");
                lineIdx++; continue;
            }
            const std::string sub = tokens[1];
            const std::string iso = evalExpr(tokens[2], localVars).asString();
            int cid = -1;
            for (auto& [id, c] : m_game->m_countries.getAll())
                if (c.isoA3 == iso) { cid = id; break; }
            if (cid < 0) {
                addError(scriptName, lineIdx + 1, "fog: unknown country " + iso);
            } else if (sub == "reveal" && tokens.size() >= 4) {
                m_game->fogRevealProvince(cid,
                    (int)evalExpr(tokens[3], localVars).asInt());
            } else if (sub == "sight" && tokens.size() >= 6) {
                m_game->fogAddSight(cid,
                    (float)evalExpr(tokens[3], localVars).asFloat(),
                    (float)evalExpr(tokens[4], localVars).asFloat(),
                    (float)evalExpr(tokens[5], localVars).asFloat());
            } else if (sub == "clear") {
                m_game->fogClearGrants(cid);
            } else {
                addError(scriptName, lineIdx + 1,
                         "fog: expected 'reveal <ISO> <pid>', "
                         "'sight <ISO> <x> <y> <r>' or 'clear <ISO>'");
            }
            lineIdx++;
            continue;
        }

        // morph <province> svg "<path d>" [within]
        //
        // Reshape a province while the game runs. The shape is an SVG-ish path
        // (M/L/H/V/Z) whose coordinates are DEGREES -- x = longitude, y =
        // latitude -- so it reads the same whatever the map's resolution. Its
        // pixels are claimed for the province; the national border moves with
        // them unless "within" confines the reshape to the province's own
        // country. See Game::morphProvince / rasterizeMapPath.
        if (kw == "morph") {
            if (tokens.size() < 4 || tokens[2] != "svg") {
                addError(scriptName, lineIdx + 1,
                         "morph: expected 'morph <province> svg \"<path>\" [within]'");
                lineIdx++; continue;
            }
            const int pid = (int)evalExpr(tokens[1], localVars).asInt();
            const std::string& pathD = tokens[3];     // literal; tokenize stripped the quotes
            Game::MorphBorders mode = Game::MorphBorders::Allow;
            if (tokens.size() >= 5 && tokens[4] == "within") mode = Game::MorphBorders::Keep;
            std::vector<uint32_t> pix = m_game->rasterizeMapPath(pathD);
            const size_t moved = m_game->morphProvince(pid, pix, mode);
            if (moved == 0)
                addError(scriptName, lineIdx + 1,
                         "morph: nothing changed (empty shape, or unknown province " +
                         std::to_string(pid) + "?)");
            lineIdx++;
            continue;
        }

        // terrain land|sea svg "<path d>"
        //
        // Raise ("land") or sink ("sea") the pixels of an SVG-ish path, in the
        // same lon/lat degrees and through the same rasteriser as morph. Sinking
        // also clears the province there, so drowned ground reads as sea; raised
        // sea is bare land until a morph puts a province on it. See terrainEdit.
        if (kw == "terrain") {
            if (tokens.size() < 4 || tokens[2] != "svg" ||
                (tokens[1] != "land" && tokens[1] != "sea")) {
                addError(scriptName, lineIdx + 1,
                         "terrain: expected 'terrain land|sea svg \"<path>\"'");
                lineIdx++; continue;
            }
            const bool toLand = (tokens[1] == "land");
            std::vector<uint32_t> pix = m_game->rasterizeMapPath(tokens[3]);
            m_game->terrainEdit(pix, toLand);
            lineIdx++;
            continue;
        }

        if (kw == "stop") { m_stopped = true; lineIdx++; return true; }

        // try / catch / endtry
        if (kw == "try") {
            const int bodyStart = lineIdx + 1;
            int catchIdx = -1, endIdx = -1, depth = 1;
            for (int i2 = bodyStart; i2 < (int)lines.size(); ++i2) {
                auto bt = tokenize(lines[i2]);
                if (bt.empty()) continue;
                if (bt[0] == "try") depth++;
                else if (bt[0] == "endtry") { if (--depth == 0) { endIdx = i2; break; } }
                else if (bt[0] == "catch" && depth == 1) catchIdx = i2;
            }
            if (endIdx < 0) { addError(scriptName, lineIdx + 1, "try: missing endtry"); return false; }

            const bool outerCaught = m_errorCaught;
            const std::string outerMsg = m_caughtMsg;
            m_errorCaught = false;
            m_caughtMsg.clear();
            m_tryDepth++;
            int subIdx = bodyStart;
            executeBlock(lines, subIdx, scriptName, localVars);
            m_tryDepth--;

            const bool failed = m_errorCaught;
            const std::string msg = m_caughtMsg;
            m_errorCaught = outerCaught;
            m_caughtMsg = outerMsg;

            if (failed && catchIdx >= 0 && m_jumpLabel.empty() && !m_stopped) {
                // `error` is the message, readable inside the catch only.
                auto lv = localVars;
                lv["error"] = ScriptValue::makeStr(msg);
                int cIdx = catchIdx + 1;
                executeBlock(lines, cIdx, scriptName, lv);
            }
            lineIdx = endIdx + 1;
            if (!m_jumpLabel.empty() || m_stopped || m_loopSignal != LoopSignal::NONE) return true;
            continue;
        }
        if (kw == "catch" || kw == "endtry") return true;   // ends the try body

        // break / continue — consumed by the innermost enclosing loop.
        if (kw == "break" || kw == "continue") {
            m_loopSignal = (kw == "break") ? LoopSignal::BREAK : LoopSignal::CONTINUE;
            lineIdx++;
            return true;   // stop this block; the loop decides what happens next
        }

        // print <expr-or-text> — the only way to see inside a running script.
        if (kw == "print") {
            std::string rest = line.size() > 5 ? line.substr(6) : "";
            size_t rs = rest.find_first_not_of(" \t");
            rest = (rs == std::string::npos) ? "" : rest.substr(rs);
            bool ok = false; std::string perr;
            ScriptValue v = odscript::evaluate(
                rest, [&](const std::string& n) { return resolveRef(n, localVars); }, ok, perr);
            std::string out = ok ? v.asString() : rest;
            // ── {…} in the result is filled in ──
            //
            // `print "turn {map.turn}: {country.USA.treasury}"` instead of five
            // string concatenations. Done after evaluation so it works on
            // anything that ends up a string, and a brace with nothing the
            // engine knows inside it is left exactly as written rather than
            // becoming an error or an empty hole -- printing "{}" should print
            // "{}".
            // A version 1 or 2 file gets its own language here too: a script
            // pinned to 2 that prints a brace prints the brace.
            if (m_scriptVersion >= 3) out = interpolate(out, localVars);
            printf("[SCRIPT] %s: %s\n", scriptName.c_str(), out.c_str());
            lineIdx++;
            continue;
        }

        // if / elseif / else / endif
        //
        // `unless X` is `if not X`, rewritten here rather than duplicated.
        if (kw == "if" || kw == "unless") {
            if (tokens.size() < 2) { addError(scriptName, lineIdx + 1, kw + ": missing condition"); lineIdx++; return false; }
            std::string expr = line.substr(kw.size());
            if (kw == "unless") expr = "not (" + expr + ")";

            // ── FIND THE endif, AND THE else/elseif ARMS SEPARATELY ──
            //
            // The previous version stopped its scan at `else` and then set the
            // resume point to that line + 1 -- the first line of the else body,
            // which therefore ran whatever the condition was, and the trailing
            // `endif` ended the ENCLOSING block early. No shipped map used
            // `else`, so it never surfaced.
            const int blockStart = lineIdx + 1;
            int endIdx = -1;
            int depth = 1;
            std::vector<int> arms;      // the else/elseif lines at this level
            for (int i = blockStart; i < (int)lines.size(); ++i) {
                auto bt = tokenize(lines[i]);
                if (bt.empty()) continue;
                if (opensBlock(bt[0])) {
                    depth++;
                } else if (closesBlock(bt[0])) {
                    if (--depth == 0) { endIdx = i; break; }
                } else if ((bt[0] == "else" || bt[0] == "elseif") && depth == 1) {
                    arms.push_back(i);
                }
            }
            if (endIdx < 0) { addError(scriptName, lineIdx + 1, "if: missing endif"); return false; }

            // Walk the arms in order and run the first whose condition holds.
            int bodyStart = -1;
            if (evalExpr(expr, localVars).asBool()) {
                bodyStart = blockStart;
            } else {
                for (size_t a = 0; a < arms.size(); ++a) {
                    auto bt = tokenize(lines[arms[a]]);
                    if (bt[0] == "else") { bodyStart = arms[a] + 1; break; }
                    // elseif <cond>
                    std::string sub = lines[arms[a]].substr(lines[arms[a]].find("elseif") + 6);
                    if (evalExpr(sub, localVars).asBool()) { bodyStart = arms[a] + 1; break; }
                }
            }
            if (bodyStart >= 0) {
                int subIdx = bodyStart;
                executeBlock(lines, subIdx, scriptName, localVars);
            }
            lineIdx = endIdx + 1;
            if (m_loopSignal != LoopSignal::NONE) return true;   // let the loop see it
            // A `jump` or `stop` in the body ends this block too. Without it
            // the lines after the endif kept running: a jump took effect only
            // when the segment ran out -- after whatever came next, and lost
            // outright if a later jump overwrote it -- and `if done / stop /
            // endif` carried on through the rest of the loop it was meant to end.
            if (!m_jumpLabel.empty() || m_stopped) return true;
            continue;
        }

        // foreach province in country.ISO
        // foreach item in array.NAME / foreach item in list.NAME
        if (kw == "foreach") {
            // Both spellings of neighbour. The engine's own identifiers are
            // British throughout, but a script is written by whoever has the
            // map open, and refusing "neighbor" would be a spelling test.
            const bool isNeighbourLoop =
                (tokens.size() > 1 && (tokens[1] == "neighbour" || tokens[1] == "neighbor"));
            if (tokens.size() < 4 || tokens[2] != "in" ||
                (tokens[1] != "province" && tokens[1] != "item" &&
                 tokens[1] != "country" && tokens[1] != "district" && !isNeighbourLoop)) {
                addError(scriptName, lineIdx + 1,
                         "foreach: expected 'foreach province in country.ISO', "
                         "'foreach province in array.NAME', "
                         "'foreach neighbour in province.ID', "
                         "'foreach district in country.ISO', "
                         "'foreach country in world', or 'foreach item in array/list.NAME'");
                lineIdx++; return false;
            }
            std::string sourceRef = tokens[3];

            // Find matching next
            int blockStart = lineIdx + 1;
            int blockEnd = blockStart;
            int depth = 1;
            while (blockEnd < (int)lines.size() && depth > 0) {
                auto bt = tokenize(lines[blockEnd]);
                if (!bt.empty()) {
                    if (opensBlock(bt[0])) depth++;
                    else if (closesBlock(bt[0])) depth--;
                }
                if (depth == 0) break;
                blockEnd++;
            }
            if (depth != 0) { addError(scriptName, lineIdx + 1, "foreach: missing next"); return false; }

            // ── foreach country in world ──
            //
            // The answer to "a generated map has codes nobody knows": walk
            // them all and decide from what each one IS. Bound the same way
            // the province loop binds its fields -- as literal local keys, so
            // `country.treasury` inside the body is an exact lookup.
            if (tokens[1] == "country") {
                if (sourceRef != "world") {
                    addError(scriptName, lineIdx + 1, "foreach country: expected 'in world'");
                    lineIdx = blockEnd + 1;
                    continue;
                }
                auto& vars = const_cast<std::unordered_map<std::string, ScriptValue>&>(localVars);
                std::vector<int> cids;
                for (const auto& [id, c] : m_game->m_countries.getAll()) {
                    (void)c;
                    if (id > 0 && id < Game::REBEL_CID_MIN) cids.push_back(id);
                }
                std::sort(cids.begin(), cids.end());   // stable, so a map plays the same twice
                for (int cid : cids) {
                    const Country* c = m_game->m_countries.getCountry(cid);
                    if (!c) continue;
                    long long owned = 0;
                    for (int owner : m_game->m_provinceCountryLookup) if (owner == cid) ++owned;
                    vars["country"] = ScriptValue::makeStr(c->isoA3);
                    vars["country.iso"] = ScriptValue::makeStr(c->isoA3);
                    vars["country.name"] = ScriptValue::makeStr(c->name);
                    vars["country.treasury"] = ScriptValue::makeFloat(c->treasury);
                    vars["country.province_count"] = ScriptValue::makeInt(owned);
                    vars["country.is_ai"] = ScriptValue::makeBool(cid != m_game->m_playerCountryId);
                    int subIdx = blockStart;
                    executeBlock(lines, subIdx, scriptName, localVars);
                    if (m_loopSignal == LoopSignal::BREAK) { m_loopSignal = LoopSignal::NONE; break; }
                    if (m_loopSignal == LoopSignal::CONTINUE) m_loopSignal = LoopSignal::NONE;
                    if (!m_jumpLabel.empty() || m_stopped) break;
                }
                for (const char* k : {"country", "country.iso", "country.name", "country.treasury",
                                      "country.province_count", "country.is_ai"})
                    vars.erase(k);
                lineIdx = blockEnd + 1;
                continue;
            }


            auto& vars = const_cast<std::unordered_map<std::string, ScriptValue>&>(localVars);

            // ── foreach district in country.ISO ──
            //
            // Bound the same way the province loop binds its fields, so
            // `district.name` inside the body is an exact local lookup rather
            // than a reference the resolver has to take apart.
            if (tokens[1] == "district") {
                if (m_scriptVersion < 3) {
                    addError(scriptName, lineIdx + 1,
                             "'foreach district' needs engine version 3; this script declares " +
                             std::to_string(m_scriptVersion) +
                             " (change the header to #OD/MapEngine/3)");
                    lineIdx = blockEnd + 1;
                    continue;
                }
                if (sourceRef.rfind("country.", 0) != 0) {
                    addError(scriptName, lineIdx + 1,
                             "foreach district: expected country.ISO, got " + sourceRef);
                    lineIdx = blockEnd + 1;
                    continue;
                }
                const std::string diso = sourceRef.substr(8);
                int dcid = -1;
                for (auto& [id, c] : m_game->m_countries.getAll())
                    if (c.isoA3 == diso) { dcid = id; break; }
                if (dcid < 0) {
                    addError(scriptName, lineIdx + 1, "foreach district: country " + diso + " not found");
                    lineIdx = blockEnd + 1;
                    continue;
                }
                // ── A COUNTRY HAS DISTRICTS THE MOMENT SOMEBODY ASKS ──
                //
                // They are built lazily: the player's when the tab opens, an
                // AI's on its review turn. A script runs at map load, before
                // either, so `foreach district in country.AUH` walked an empty
                // list on turn zero -- including on a map whose own author had
                // drawn the districts. Asking is what creates them, here as
                // everywhere else.
                m_game->ensureDefaultDistrict(dcid);
                auto dIt = m_game->m_districts.find(dcid);
                const size_t dn = (dIt == m_game->m_districts.end()) ? 0 : dIt->second.size();
                for (size_t i = 0; i < dn; ++i) {
                    const District& d = dIt->second[i];
                    vars["district"] = ScriptValue::makeStr(d.name);
                    vars["district.index"] = ScriptValue::makeInt((long long)i);
                    vars["district.name"] = ScriptValue::makeStr(d.name);
                    vars["district.share"] = ScriptValue::makeInt(d.sharePct);
                    vars["district.provinces"] = ScriptValue::makeInt((long long)d.provinces.size());
                    int subIdx = blockStart;
                    executeBlock(lines, subIdx, scriptName, localVars);
                    if (m_loopSignal == LoopSignal::BREAK) { m_loopSignal = LoopSignal::NONE; break; }
                    if (m_loopSignal == LoopSignal::CONTINUE) m_loopSignal = LoopSignal::NONE;
                    if (!m_jumpLabel.empty() || m_stopped) break;
                }
                for (const char* k : {"district", "district.index", "district.name",
                                      "district.share", "district.provinces"})
                    vars.erase(k);
                lineIdx = blockEnd + 1;
                continue;
            }

            // ── foreach item in array.NAME / list.NAME ──
            if (tokens[1] == "item") {
                std::vector<ScriptValue> items;
                if (sourceRef.rfind("array.", 0) == 0) {
                    auto it = m_arrays.find(sourceRef.substr(6));
                    if (it == m_arrays.end()) {
                        addError(scriptName, lineIdx + 1, "foreach: unknown array " + sourceRef);
                        lineIdx = blockEnd + 1;
                        continue;
                    }
                    items = it->second;
                } else if (sourceRef.rfind("list.", 0) == 0) {
                    auto it = m_lists.find(sourceRef.substr(5));
                    if (it == m_lists.end()) {
                        addError(scriptName, lineIdx + 1, "foreach: unknown list " + sourceRef);
                        lineIdx = blockEnd + 1;
                        continue;
                    }
                    items.assign(it->second.begin(), it->second.end());
                } else {
                    addError(scriptName, lineIdx + 1, "foreach item: expected array.NAME or list.NAME");
                    lineIdx = blockEnd + 1;
                    continue;
                }
                for (size_t i = 0; i < items.size(); ++i) {
                    vars["item"] = items[i];
                    vars["item.index"] = ScriptValue::makeInt((long long)i);
                    int subIdx = blockStart;
                    executeBlock(lines, subIdx, scriptName, localVars);
                if (m_loopSignal == LoopSignal::BREAK) { m_loopSignal = LoopSignal::NONE; break; }
                if (m_loopSignal == LoopSignal::CONTINUE) m_loopSignal = LoopSignal::NONE;
                }
                vars.erase("item");
                vars.erase("item.index");
                lineIdx = blockEnd + 1;
                continue;
            }

            // ── foreach neighbour in province.ID ──
            //
            // The adjacency graph the turn logic, the AI and fog all already
            // read (m_provinceNeighbors), finally reachable from a script. It
            // binds `province.*` exactly as the country loop does, so a body
            // written for one works unchanged in the other -- the loop is over
            // the provinces NEXT TO this one, and they are still provinces.
            if (isNeighbourLoop) {
                if (m_scriptVersion < 5) {
                    addError(scriptName, lineIdx + 1,
                             "'foreach neighbour' needs engine version 5; this script declares " +
                             std::to_string(m_scriptVersion) +
                             " (change the header to #OD/MapEngine/5)");
                    lineIdx = blockEnd + 1;
                    continue;
                }
                // Four ways to say which province: `province.42`, an
                // expression (`province.var.here`), and the two names the
                // enclosing province loop binds -- bare `province` and
                // `province.id`, which the docs treat as the same thing
                // everywhere else and so must here.
                int ofPid = 0;
                if (sourceRef == "province" || sourceRef == "province.id") {
                    ofPid = (int)resolveRef(sourceRef, localVars).asInt();
                } else if (sourceRef.rfind("province.", 0) == 0) {
                    ofPid = (int)evalExpr(sourceRef.substr(9), localVars).asInt();
                } else {
                    ofPid = (int)evalExpr(sourceRef, localVars).asInt();
                }
                // ── THE GRAPH DOES NOT EXIST YET WHEN A SCRIPT RUNS ──
                //
                // m_provinceNeighbors is built by computeCountryLabels(), and
                // every loader runs the map's scripts BEFORE that pass:
                // runMapScripts() at Game_Loading.cpp:383, the labels at 475.
                // Nothing had noticed, because until there was a `foreach
                // neighbour` nothing a script could reach needed adjacency --
                // morph and terrain work on pixels.
                //
                // So ask for it, once, through ensureProvinceNeighbors() --
                // which fills the graph only if it is empty, from the same
                // cached raster scan. The labels pass cannot simply be called
                // here: it derives owners from m_provinceCenters, and the
                // centres do not exist yet either, so it filters every scanned
                // pair away and leaves the graph as empty as it found it.
                if (!m_adjacencyAsked) {
                    m_adjacencyAsked = true;
                    m_game->ensureProvinceNeighbors();
                }
                auto nbrs = m_game->m_provinceNeighbors.find(ofPid);
                if (nbrs == m_game->m_provinceNeighbors.end()) {
                    // Not an error. An island province genuinely has no land
                    // neighbours, and a script that walks every province must
                    // not die on the first one.
                    lineIdx = blockEnd + 1;
                    continue;
                }
                // A COPY, and sorted. The body is free to change who owns what,
                // and `set province.owner` can rebuild the adjacency graph
                // underneath an iterator into it; sorting makes a map play the
                // same twice, the way `foreach country in world` does.
                std::vector<int> ids = nbrs->second;
                std::sort(ids.begin(), ids.end());
                for (int nid : ids) {
                    ProvinceLocals scope(vars);
                    bindProvinceLocals(scope, nid);
                    int subIdx = blockStart;
                    executeBlock(lines, subIdx, scriptName, localVars);
                    if (m_loopSignal == LoopSignal::BREAK) { m_loopSignal = LoopSignal::NONE; break; }
                    if (m_loopSignal == LoopSignal::CONTINUE) m_loopSignal = LoopSignal::NONE;
                    if (!m_jumpLabel.empty() || m_stopped) break;
                }
                lineIdx = blockEnd + 1;
                continue;
            }

            // ── foreach province in array.NAME ──
            //
            // Iterating a list of province ids the script collected itself,
            // bound as `province.*` rather than as a bare `item`. This is what
            // makes a spread a spread: scan the frontier into an array, close
            // the scan, then walk the array and change owners. Reading and
            // writing in one pass instead would let a province infected early
            // in the sweep infect its own neighbour later in the SAME sweep,
            // and the front would cross the map in one turn.
            if (sourceRef.rfind("array.", 0) == 0 || sourceRef.rfind("list.", 0) == 0) {
                if (m_scriptVersion < 5) {
                    addError(scriptName, lineIdx + 1,
                             "'foreach province in array.NAME' needs engine version 5; this script declares " +
                             std::to_string(m_scriptVersion) +
                             " (change the header to #OD/MapEngine/5)");
                    lineIdx = blockEnd + 1;
                    continue;
                }
                const bool fromArray = (sourceRef.rfind("array.", 0) == 0);
                const std::string cname = sourceRef.substr(fromArray ? 6 : 5);
                std::vector<ScriptValue> items;
                if (fromArray) {
                    auto ait = m_arrays.find(cname);
                    if (ait == m_arrays.end()) {
                        addError(scriptName, lineIdx + 1, "foreach province: unknown array " + cname);
                        lineIdx = blockEnd + 1;
                        continue;
                    }
                    items = ait->second;
                } else {
                    auto lit = m_lists.find(cname);
                    if (lit == m_lists.end()) {
                        addError(scriptName, lineIdx + 1, "foreach province: unknown list " + cname);
                        lineIdx = blockEnd + 1;
                        continue;
                    }
                    items.assign(lit->second.begin(), lit->second.end());
                }
                for (const ScriptValue& v : items) {
                    const int apid = (int)v.asInt();
                    if (!m_game->m_provinces.getProvinceById(apid)) continue;   // stale id, skip
                    ProvinceLocals scope(vars);
                    bindProvinceLocals(scope, apid);
                    int subIdx = blockStart;
                    executeBlock(lines, subIdx, scriptName, localVars);
                    if (m_loopSignal == LoopSignal::BREAK) { m_loopSignal = LoopSignal::NONE; break; }
                    if (m_loopSignal == LoopSignal::CONTINUE) m_loopSignal = LoopSignal::NONE;
                    if (!m_jumpLabel.empty() || m_stopped) break;
                }
                lineIdx = blockEnd + 1;
                continue;
            }

            // ── foreach province in country.ISO ──
            if (sourceRef.rfind("country.", 0) != 0) {
                addError(scriptName, lineIdx + 1,
                         "foreach: expected country.ISO or array.NAME, got " + sourceRef);
                lineIdx = blockEnd + 1;
                continue;
            }
            std::string iso = sourceRef.substr(8);
            int targetCid = -1;
            for (auto& [cid, c] : m_game->m_countries.getAll())
                if (c.isoA3 == iso) { targetCid = cid; break; }
            if (targetCid < 0) {
                addError(scriptName, lineIdx + 1, "foreach: country " + iso + " not found");
                lineIdx = blockEnd + 1;
                continue;
            }
            // THE IDS FIRST, THEN THE BODY. This used to iterate the province
            // map directly, which was safe only as long as a body could not
            // change who owns a province -- `set province.owner` can, and a
            // reassignment rebuilds the adjacency graph, so the loop was
            // walking a container the body was allowed to disturb. Collecting
            // the ids first also fixes the order: a hash map's order is not the
            // same between runs, and this loop is the one scripts use most.
            std::vector<int> owned;
            for (auto& [pid, prov] : m_game->m_provinces.getAllProvinces())
                if (prov.countryId == targetCid) owned.push_back(pid);
            std::sort(owned.begin(), owned.end());
            for (int pid : owned) {
                // Re-check: an earlier iteration's body may have given this one
                // away, and `foreach province in country.X` should not then
                // hand the body a province X no longer holds.
                const Province* still = m_game->m_provinces.getProvinceById(pid);
                if (!still || still->countryId != targetCid) continue;
                ProvinceLocals scope(vars);
                bindProvinceLocals(scope, pid);
                int subIdx = blockStart;
                executeBlock(lines, subIdx, scriptName, localVars);
                if (m_loopSignal == LoopSignal::BREAK) { m_loopSignal = LoopSignal::NONE; break; }
                if (m_loopSignal == LoopSignal::CONTINUE) m_loopSignal = LoopSignal::NONE;
                if (!m_jumpLabel.empty() || m_stopped) break;
            }
            lineIdx = blockEnd + 1;
            continue;
        }

        // array/list statements
        if (kw == "array" || kw == "list") {
            execCollectionStmt(tokens, scriptName, lineIdx + 1, localVars);
            lineIdx++;
            continue;
        }

        // while loop
        // for <ref> = <from> to <to>   ... next
        // repeat <count>                ... next
        //
        // Both are counting loops, which the language had no way to write: a
        // fixed number of turns of something took a var, a while, and a manual
        // increment, three lines to say "ten times".
        if (kw == "for" || kw == "repeat") {
            std::string loopRef;
            long long from = 1, to = 0;
            bool parsedHead = false;
            if (kw == "repeat" && tokens.size() >= 2) {
                std::string cntExpr = line.substr(6);
                bool ok = false; std::string cerr;
                ScriptValue c = odscript::evaluate(
                    cntExpr, [&](const std::string& n) { return resolveRef(n, localVars); }, ok, cerr);
                if (ok) { from = 1; to = c.asInt(); parsedHead = true; }
                else addError(scriptName, lineIdx + 1, "repeat: " + cerr);
            } else if (kw == "for" && tokens.size() >= 5 && tokens[2] == "=") {
                // for var.i = <expr> to <expr>
                const size_t toPos = line.find(" to ");
                if (toPos != std::string::npos) {
                    const size_t eqPos = line.find('=');
                    std::string fromExpr = line.substr(eqPos + 1, toPos - eqPos - 1);
                    std::string toExpr = line.substr(toPos + 4);
                    bool ok1 = false, ok2 = false; std::string e1, e2;
                    auto res = [&](const std::string& n) { return resolveRef(n, localVars); };
                    ScriptValue a = odscript::evaluate(fromExpr, res, ok1, e1);
                    ScriptValue b = odscript::evaluate(toExpr, res, ok2, e2);
                    if (ok1 && ok2) {
                        loopRef = tokens[1]; from = a.asInt(); to = b.asInt(); parsedHead = true;
                    } else {
                        addError(scriptName, lineIdx + 1, "for: " + (ok1 ? e2 : e1));
                    }
                } else {
                    addError(scriptName, lineIdx + 1, "for: expected 'for <var> = <from> to <to>'");
                }
            } else {
                addError(scriptName, lineIdx + 1, kw + ": malformed loop header");
            }

            const int blockStart = lineIdx + 1;
            int endIdx = -1, depth = 1;
            for (int i = blockStart; i < (int)lines.size(); ++i) {
                auto bt = tokenize(lines[i]);
                if (bt.empty()) continue;
                if (opensBlock(bt[0])) depth++;
                else if (closesBlock(bt[0])) {
                    if (--depth == 0) { endIdx = i; break; }
                }
            }
            if (endIdx < 0) { addError(scriptName, lineIdx + 1, kw + ": missing next"); return false; }

            if (parsedHead) {
                long long guard = 0;
                for (long long v = from; v <= to && guard < 100000; ++v, ++guard) {
                    if (!loopRef.empty()) setRef(loopRef, ScriptValue::makeInt(v), localVars);
                    int subIdx = blockStart;
                    executeBlock(lines, subIdx, scriptName, localVars);
                    if (m_loopSignal == LoopSignal::BREAK) { m_loopSignal = LoopSignal::NONE; break; }
                    if (m_loopSignal == LoopSignal::CONTINUE) m_loopSignal = LoopSignal::NONE;
                }
            }
            lineIdx = endIdx + 1;
            continue;
        }

        if (kw == "while") {
            if (tokens.size() < 2) { addError(scriptName, lineIdx + 1, "while: missing condition"); lineIdx++; return false; }
            std::string expr = line.substr(5);
            int blockStart = lineIdx + 1;
            int blockEnd = blockStart;
            int depth = 1;
            while (blockEnd < (int)lines.size() && depth > 0) {
                auto bt = tokenize(lines[blockEnd]);
                if (!bt.empty()) {
                    if (opensBlock(bt[0])) depth++;
                    else if (closesBlock(bt[0])) depth--;
                }
                if (depth == 0) break;
                blockEnd++;
            }
            if (depth != 0) { addError(scriptName, lineIdx + 1, "while: missing endwhile"); return false; }

            int maxIters = 10000; // safety limit
            while (evalExpr(expr, localVars).asBool() && maxIters-- > 0) {
                int subIdx = blockStart;
                executeBlock(lines, subIdx, scriptName, localVars);
                if (m_loopSignal == LoopSignal::BREAK) { m_loopSignal = LoopSignal::NONE; break; }
                if (m_loopSignal == LoopSignal::CONTINUE) m_loopSignal = LoopSignal::NONE;
            }
            if (maxIters <= 0) addError(scriptName, lineIdx + 1, "while: exceeded 10000 iterations");
            lineIdx = blockEnd + 1;
            continue;
        }

        // set statement
        if (kw == "set") {
            if (tokens.size() < 3) {
                addError(scriptName, lineIdx + 1, "set: requires <ref> <value>");
                lineIdx++; continue;
            }
            std::string ref = tokens[1];
            // Value is everything after the reference token
            std::string valStr;
            int refEnd = line.find(tokens[1]) + tokens[1].size();
            valStr = line.substr(refEnd);
            // Trim
            size_t s = valStr.find_first_not_of(" \t");
            if (s != std::string::npos) valStr = valStr.substr(s);
            // ── `set country.RUS.at_war_with UKR true`, as documented ──
            //
            // The other code arrived as the first word of the VALUE, so the
            // documented form set nothing and failed with "cannot set". Moved
            // into the reference, which is the dotted form that always worked.
            if (ref.rfind("country.", 0) == 0 &&
                std::count(ref.begin(), ref.end(), '.') == 2) {
                const std::string tailProp = ref.substr(ref.rfind('.') + 1);
                const size_t vsp = valStr.find_first_of(" \t");
                if ((tailProp == "at_war_with" || tailProp == "allied_with" ||
                     tailProp == "non_aggression" || tailProp == "guaranteed" ||
                     tailProp == "claims_province") &&
                    vsp != std::string::npos) {
                    // The other country may be a loop variable -- `foreach item
                    // in array.targets` / `set country.USA.at_war_with item
                    // true` is the docs' own example -- so a local is read.
                    std::string other = valStr.substr(0, vsp);
                    if (auto lv = localVars.find(other); lv != localVars.end())
                        other = lv->second.asString();
                    ref += "." + other;
                    const size_t v0 = valStr.find_first_not_of(" \t", vsp);
                    valStr = (v0 == std::string::npos) ? "" : valStr.substr(v0);
                }
            }
            // ── `set x = <expr>` AND `set x += <expr>` ──
            //
            // The `=` is what makes the value an EXPRESSION rather than a
            // literal, and it is required for exactly that reason: `set
            // map.date Modern Day` is legal in shipped maps, so a bare value
            // cannot be parsed as arithmetic without turning every hyphenated
            // name into a subtraction. With the marker there is no ambiguity
            // -- old scripts have no `=` and are untouched.
            // ── `set x to <expr>` reads better than `set x = <expr>` ──
            //
            // Rewritten to the `=` form rather than handled separately, so
            // there is one assignment path. But only when what follows really
            // is an expression: `set map.date to be announced` is a legal
            // literal in a shipped map, and "be announced" does not parse, so
            // it stays the string it always was. The sugar can only ever turn
            // something that was an error into something that works.
            if (m_scriptVersion >= 3 && valStr.compare(0, 3, "to ") == 0) {
                std::string rest = valStr.substr(3);
                const size_t rs0 = rest.find_first_not_of(" \t");
                rest = (rs0 == std::string::npos) ? "" : rest.substr(rs0);
                std::string perr;
                if (!rest.empty() && odscript::parse(rest, perr)) valStr = "= " + rest;
            }

            bool assignHandled = false;
            {
                static const char* kAssign[] = {"+=", "-=", "*=", "/=", "="};
                for (const char* aop : kAssign) {
                    const size_t alen = strlen(aop);
                    if (valStr.compare(0, alen, aop) != 0) continue;
                    std::string rhs = valStr.substr(alen);
                    size_t rs = rhs.find_first_not_of(" \t");
                    rhs = (rs == std::string::npos) ? "" : rhs.substr(rs);

                    bool ok = false;
                    std::string err;
                    ScriptValue rv = odscript::evaluate(
                        rhs, [&](const std::string& n) { return resolveRef(n, localVars); },
                        ok, err);
                    if (!ok) {
                        addError(scriptName, lineIdx + 1, "set: " + err);
                        assignHandled = true;
                        break;
                    }
                    if (alen == 2) {   // compound: fold against what is there
                        const std::string binop(1, aop[0]);
                        auto tree = odscript::parse(ref + " " + binop + " (" + rhs + ")", err);
                        if (!tree) {
                            addError(scriptName, lineIdx + 1, "set: " + err);
                            assignHandled = true;
                            break;
                        }
                        rv = odscript::eval(*tree,
                                            [&](const std::string& n) { return resolveRef(n, localVars); },
                                            err);
                        if (!err.empty()) {
                            addError(scriptName, lineIdx + 1, "set: " + err);
                            assignHandled = true;
                            break;
                        }
                    }
                    if (!setRef(ref, rv, localVars))
                        addError(scriptName, lineIdx + 1, "set: cannot set " + ref);
                    assignHandled = true;
                    break;
                }
            }
            if (assignHandled) { lineIdx++; continue; }

            ScriptValue val;
            // Try to parse as int, float, bool, or string
            if (valStr == "true") val = ScriptValue::makeBool(true);
            else if (valStr == "false") val = ScriptValue::makeBool(false);
            else {
                bool isNumber = true;
                bool hasDot = false;
                for (char c : valStr) {
                    if (c == '.' && !hasDot) { hasDot = true; continue; }
                    if (c < '0' || c > '9') { isNumber = false; break; }
                }
                if (isNumber && !valStr.empty()) {
                    if (hasDot) val = ScriptValue::makeFloat(std::stod(valStr));
                    else val = ScriptValue::makeInt(std::stoll(valStr));
                } else {
                    // Check if it's a reference
                    if (valStr.rfind("country.", 0) == 0 || valStr.rfind("province.", 0) == 0 ||
                        valStr.rfind("map.", 0) == 0 || valStr.rfind("var.", 0) == 0 ||
                        valStr.rfind("array.", 0) == 0 || valStr.rfind("list.", 0) == 0 ||
                        valStr == "item" || valStr.rfind("item.", 0) == 0) {
                        val = resolveRef(valStr, localVars);
                    } else {
                        // Strip quotes if present
                        if (valStr.size() >= 2 && valStr.front() == '"' && valStr.back() == '"')
                            valStr = valStr.substr(1, valStr.size() - 2);
                        val = ScriptValue::makeStr(valStr);
                    }
                }
            }
            if (!setRef(ref, val, localVars)) {
                addError(scriptName, lineIdx + 1, "set: cannot set " + ref);
            }
            lineIdx++;
            continue;
        }

        // ── A command a mod claimed ──
        //
        // Asked LAST, after every built-in, so a mod can extend the language
        // and never shadow it -- ScriptCommands refuses the keywords too, and
        // this ordering means even a name that slipped through that list
        // cannot take a line the engine would have handled itself.
        //
        // The rest of the line goes over verbatim: the command knows its own
        // grammar and this engine does not, so tokenising it here would be
        // guessing at a syntax it has never seen.
        {
            const std::string args = line.size() > kw.size()
                                   ? line.substr(kw.size() + 1) : std::string();
            if (ModManager::get().scriptCommand(kw, args)) {
                lineIdx++;
                continue;
            }
        }

        // Unknown keyword
        addError(scriptName, lineIdx + 1, "Unknown command: " + kw);
        lineIdx++;
    }
    return true;
}

ScriptValue ScriptEngine::parseValueToken(const std::string& tok,
                                          const std::unordered_map<std::string, ScriptValue>& localVars) {
    if (tok == "true") return ScriptValue::makeBool(true);
    if (tok == "false") return ScriptValue::makeBool(false);
    if (!tok.empty() && ((tok[0] >= '0' && tok[0] <= '9') || tok[0] == '-')) {
        bool hasDot = tok.find('.') != std::string::npos;
        try {
            if (hasDot) return ScriptValue::makeFloat(std::stod(tok));
            return ScriptValue::makeInt(std::stoll(tok));
        } catch (...) {}
    }
    if (tok.rfind("country.", 0) == 0 || tok.rfind("province.", 0) == 0 ||
        tok.rfind("map.", 0) == 0 || tok.rfind("var.", 0) == 0 ||
        tok.rfind("array.", 0) == 0 || tok.rfind("list.", 0) == 0 ||
        tok == "item" || tok.rfind("item.", 0) == 0 || localVars.count(tok))
        return resolveRef(tok, localVars);
    return ScriptValue::makeStr(tok); // plain string (quotes already stripped)
}

// array create|push|set|remove NAME …   /   list create|pushfront|pushback|popfront|popback NAME …
void ScriptEngine::execCollectionStmt(const std::vector<std::string>& tokens, const std::string& scriptName,
                                      int lineNum, const std::unordered_map<std::string, ScriptValue>& localVars) {
    const std::string& kind = tokens[0];
    if (tokens.size() < 3) {
        addError(scriptName, lineNum, kind + ": expected '" + kind + " <op> <name> ...'");
        return;
    }
    const std::string& op = tokens[1];
    const std::string& name = tokens[2];

    if (kind == "array") {
        if (op == "create") { m_arrays[name].clear(); m_arrays[name] = {}; return; }
        auto it = m_arrays.find(name);
        if (it == m_arrays.end()) {
            addError(scriptName, lineNum, "array: '" + name + "' does not exist (use 'array create " + name + "')");
            return;
        }
        if (op == "push") {
            if (tokens.size() < 4) { addError(scriptName, lineNum, "array push: missing value"); return; }
            it->second.push_back(parseValueToken(tokens[3], localVars));
            return;
        }
        if (op == "set") {
            if (tokens.size() < 5) { addError(scriptName, lineNum, "array set: expected NAME <index> <value>"); return; }
            long long idx = parseValueToken(tokens[3], localVars).asInt();
            if (idx < 0 || idx >= (long long)it->second.size()) {
                addError(scriptName, lineNum, "array set: index " + std::to_string(idx) + " out of range");
                return;
            }
            it->second[idx] = parseValueToken(tokens[4], localVars);
            return;
        }
        if (op == "remove") {
            if (tokens.size() < 4) { addError(scriptName, lineNum, "array remove: missing index"); return; }
            long long idx = parseValueToken(tokens[3], localVars).asInt();
            if (idx < 0 || idx >= (long long)it->second.size()) {
                addError(scriptName, lineNum, "array remove: index " + std::to_string(idx) + " out of range");
                return;
            }
            it->second.erase(it->second.begin() + idx);
            return;
        }
        addError(scriptName, lineNum, "array: unknown op '" + op + "' (create/push/set/remove)");
        return;
    }

    // list …
    if (op == "create") { m_lists[name].clear(); m_lists[name] = {}; return; }
    auto it = m_lists.find(name);
    if (it == m_lists.end()) {
        addError(scriptName, lineNum, "list: '" + name + "' does not exist (use 'list create " + name + "')");
        return;
    }
    if (op == "pushfront" || op == "pushback") {
        if (tokens.size() < 4) { addError(scriptName, lineNum, "list " + op + ": missing value"); return; }
        ScriptValue v = parseValueToken(tokens[3], localVars);
        if (op == "pushfront") it->second.push_front(v);
        else it->second.push_back(v);
        return;
    }
    if (op == "popfront" || op == "popback") {
        if (it->second.empty()) { addError(scriptName, lineNum, "list " + op + ": '" + name + "' is empty"); return; }
        if (op == "popfront") it->second.pop_front();
        else it->second.pop_back();
        return;
    }
    addError(scriptName, lineNum, "list: unknown op '" + op + "' (create/pushfront/pushback/popfront/popback)");
}


int ScriptEngine::statementMinVersion(const std::string& kw) {
    // i18n-ignore: statement keywords, which are the same word in every language
    static const char* const kV2[] = {"for", "repeat", "break", "continue", "print", "elseif",
                                      "unless", "label", "jump", "spawn", "stop",
                                      "try", "catch", "endtry", "dialog"};
    // i18n-ignore
    static const char* const kV3[] = {"wait"};
    // i18n-ignore -- 1.3.3b: reshaping the map. A 1.3.2b build runs version 3
    // and has neither, so a script using them declares 4 and is refused there
    // with "needs engine version 4" instead of failing on an unknown word.
    static const char* const kV4[] = {"morph", "terrain"};
    // i18n-ignore -- campaigns (docs/design/campaigns-plan.md)
    static const char* const kV6[] = {"objective", "meter", "win", "lose", "message",
                                      "peace", "truce", "cede", "pay", "secede", "puppet",
                                      "neutral", "demilitarize", "aid", "join", "reinforce"};
    for (const char* k : kV6) if (kw == k) return 6;
    for (const char* k : kV4) if (kw == k) return 4;
    for (const char* k : kV3) if (kw == k) return 3;
    for (const char* k : kV2) if (kw == k) return 2;
    return 1;
}

ScriptValue ScriptEngine::evalExpr(const std::string& expr,
                                    const std::unordered_map<std::string, ScriptValue>& localVars) {
    // ── THE REAL PARSER FIRST, THE OLD ONE AS A FALLBACK ──
    //
    // odscript handles precedence, parentheses, arithmetic and and/or; the
    // code below it handles exactly one comparison and cannot be given more.
    // Both are kept because the old one accepts something the new one cannot:
    // an UNQUOTED multi-word value, as in `if map.date == Modern Day`. That is
    // in shipped maps, and a stricter parser would fail them at load with a
    // syntax error, so a parse failure here means "try the old way" rather
    // than "the script is wrong". A parse that SUCCEEDS is always preferred.
    {
        bool ok = false;
        std::string err;
        ScriptValue v = odscript::evaluate(
            expr,
            [&](const std::string& name) { return resolveRef(name, localVars); },
            ok, err);
        if (ok) return v;
    }

    // Parse: <value> <operator> <value>  OR  just <value>
    std::string trimmed = expr;
    size_t s = trimmed.find_first_not_of(" \t");
    if (s != std::string::npos) trimmed = trimmed.substr(s);
    // Trim trailing
    while (!trimmed.empty() && (trimmed.back() == ' ' || trimmed.back() == '\t' || trimmed.back() == '\r'))
        trimmed.pop_back();

    // Find operator (only at top level — no nested expressions)
    // Operators: ==, !=, >, <, >=, <=
    std::string ops[] = {"==", "!=", ">=", "<=", ">", "<"};
    int opIdx = -1, opPos = -1;
    for (int i = 0; i < 6; i++) {
        // Search from the end to handle references with dots
        size_t pos = trimmed.rfind(ops[i]);
        if (pos != std::string::npos) {
            // Make sure it's not inside a quoted string
            opIdx = i;
            opPos = (int)pos;
            break;
        }
    }

    if (opIdx < 0) {
        // Just a value
        return resolveRef(trimmed, localVars);
    }

    std::string lhsStr = trimmed.substr(0, opPos);
    std::string rhsStr = trimmed.substr(opPos + ops[opIdx].size());
    // Trim
    size_t ls = lhsStr.find_first_not_of(" \t");
    if (ls != std::string::npos) lhsStr = lhsStr.substr(ls);
    while (!lhsStr.empty() && (lhsStr.back() == ' ' || lhsStr.back() == '\t')) lhsStr.pop_back();
    size_t rs = rhsStr.find_first_not_of(" \t");
    if (rs != std::string::npos) rhsStr = rhsStr.substr(rs);
    while (!rhsStr.empty() && (rhsStr.back() == ' ' || rhsStr.back() == '\t' || rhsStr.back() == '\r')) rhsStr.pop_back();

    ScriptValue lhs = resolveRef(lhsStr, localVars);
    ScriptValue rhs = resolveRef(rhsStr, localVars);
    return ScriptValue::makeBool(compareValues(lhs, ops[opIdx], rhs));
}

bool ScriptEngine::compareValues(const ScriptValue& lhs, const std::string& op, const ScriptValue& rhs) {
    if (op == "==") {
        if (lhs.type == ScriptValue::STRING || rhs.type == ScriptValue::STRING)
            return lhs.asString() == rhs.asString();
        return lhs.asFloat() == rhs.asFloat();
    }
    if (op == "!=") {
        if (lhs.type == ScriptValue::STRING || rhs.type == ScriptValue::STRING)
            return lhs.asString() != rhs.asString();
        return lhs.asFloat() != rhs.asFloat();
    }
    double l = lhs.asFloat(), r = rhs.asFloat();
    if (op == ">") return l > r;
    if (op == "<") return l < r;
    if (op == ">=") return l >= r;
    if (op == "<=") return l <= r;
    return false;
}

std::string ScriptEngine::interpolate(const std::string& in,
                                      const std::unordered_map<std::string, ScriptValue>& localVars) {
    if (in.find('{') == std::string::npos) return in;
    std::string out;
    out.reserve(in.size() + 16);
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] != '{') { out += in[i]; continue; }
        const size_t close = in.find('}', i + 1);
        if (close == std::string::npos) { out += in.substr(i); break; }
        const std::string inner = in.substr(i + 1, close - i - 1);
        bool ok = false; std::string err;
        ScriptValue v = odscript::evaluate(
            inner, [&](const std::string& n) { return resolveRef(n, localVars); }, ok, err);
        // Left alone when it is not something the engine can answer, braces
        // and all: a script printing JSON is not making a mistake.
        out += ok ? v.asString() : ("{" + inner + "}");
        i = close;
    }
    return out;
}

// Which entry of TROOP_TYPES an id names, or -1 for a name that is not one.
//
// troopTypeFromId() answers TROOP_LINE for anything it does not know, which is
// right for loading a file (a world of unknown types is a world of line
// infantry) and wrong for a script: `country.USA.troops.cavalry` on a map with
// no cavalry would silently report the line infantry instead of saying the
// type does not exist.
static int troopTypeIndexFromId(const std::string& id) {
    for (int i = 0; i < (int)TROOP_TYPE_COUNT; ++i)
        if (id == TROOP_TYPES[i].id) return i;
    return -1;
}

// The goods and raw materials by their save keys ("fuel", "metal"), never by
// display name: a script must mean the same thing in every language.
static int goodIndexFromKey(const std::string& k) {
    for (int g = 0; g < GOOD_COUNT; ++g) if (k == goodKey(g)) return g;
    return -1;
}
static int rawIndexFromKey(const std::string& k) {
    for (int r = 0; r < RAW_COUNT; ++r) if (k == rawKey(r)) return r;
    return -1;
}

// A sector -- one of Game::SPEC_RESOURCES -- named in any case, so a script
// may write `sector_tax.oil` as it writes every other key, lowercase.
// `sectors` is Game::SPEC_RESOURCES, passed in because only the engine itself,
// as Game's friend, may name it.
static int sectorIndexFromName(const std::string& name, const char* const* sectors) {
    for (int i = 0; i < 5; ++i) {
        const char* s = sectors[i];
        if (name.size() != std::strlen(s)) continue;
        bool same = true;
        for (size_t k = 0; k < name.size(); ++k)
            if (std::tolower((unsigned char)name[k]) != std::tolower((unsigned char)s[k])) {
                same = false;
                break;
            }
        if (same) return i;
    }
    return -1;
}

// ── INSIDE A LOOP, `province.X` IS THIS PROVINCE'S X ──
//
// The loops bind a handful of fields as literal locals -- province.population,
// country.treasury -- and nothing else, so a loop body could read five fields
// and set none: `set province.population ...` inside `foreach province`, the
// docs' own example, failed with "cannot set". Rewriting to the id form here
// makes every property readable AND settable in a loop, through the one
// implementation the id form already has, and reads are live rather than a
// snapshot a write inside the same body would leave stale.
//
// Only while the loop variable is bound, and never over an explicit id or a
// real country code: `province.42.x` and `country.USA.x` mean what they say
// inside a loop as well as outside it.
static bool loopRedirect(Game* game, const std::string& ref,
                         const std::unordered_map<std::string, ScriptValue>& lv,
                         std::string& out) {
    const size_t sp = ref.find(' ');
    const std::string head = ref.substr(0, sp);
    const std::string tail = (sp == std::string::npos) ? "" : ref.substr(sp);
    if (head.rfind("province.", 0) == 0) {
        auto it = lv.find("province");
        if (it == lv.end()) return false;
        const std::string rest = head.substr(9);
        if (rest.empty() || rest == "id" || std::isdigit((unsigned char)rest[0])) return false;
        out = "province." + std::to_string(it->second.asInt()) + "." + rest + tail;
        return true;
    }
    if (head.rfind("country.", 0) == 0) {
        auto it = lv.find("country");
        if (it == lv.end()) return false;
        const std::string rest = head.substr(8);
        const std::string first = rest.substr(0, rest.find('.'));
        if (first.empty() || first == "of_province" || first == "largest" || first == "player")
            return false;
        for (const auto& [id, c] : game->m_countries.getAll()) {
            (void)id;
            if (c.isoA3 == first) return false;
        }
        out = "country." + it->second.asString() + "." + rest + tail;
        return true;
    }
    return false;
}


namespace {
// "army", "navy", "air" -> odmil::Branch; -1 for anything else. The keys are
// never translated, like troop type ids, so a script keeps working in every
// language.
int militaryBranchFromKey(const std::string& k) {
    if (k == "army") return odmil::BRANCH_ARMY;
    if (k == "navy") return odmil::BRANCH_NAVY;
    if (k == "air")  return odmil::BRANCH_AIR;
    return -1;
}
}  // namespace

ScriptValue ScriptEngine::resolveRef(const std::string& ref,
                                     const std::unordered_map<std::string, ScriptValue>& localVars) {
    // ── A computed reference: province.{var.target}.owner ──
    //
    // The holes are filled first and the result resolved as if it had been
    // written out. Braces never meant anything inside a reference, so no
    // script that worked before can change meaning.
    if (ref.find('{') != std::string::npos && !(ref.front() == '"' && ref.back() == '"')) {
        const std::string filled = interpolate(ref, localVars);
        if (filled != ref) return resolveRef(filled, localVars);
    }
    {
        std::string redirected;
        if (loopRedirect(m_game, ref, localVars, redirected)) return resolveRef(redirected, localVars);
    }
    // Check local variables first
    auto vit = localVars.find(ref);
    if (vit != localVars.end()) return vit->second;

    // Check if it's a literal
    if (ref == "true") return ScriptValue::makeBool(true);
    if (ref == "false") return ScriptValue::makeBool(false);
    if (!ref.empty() && ref[0] >= '0' && ref[0] <= '9') {
        bool hasDot = ref.find('.') != std::string::npos;
        try {
            if (hasDot) return ScriptValue::makeFloat(std::stod(ref));
            return ScriptValue::makeInt(std::stoll(ref));
        } catch (...) {}
    }
    // Quoted string
    if (ref.size() >= 2 && ref.front() == '"' && ref.back() == '"')
        return ScriptValue::makeStr(ref.substr(1, ref.size() - 2));

    // dialog.*, meter.*, objective.*, truce.*, turn -- ScriptEngine_Campaign.cpp
    {
        ScriptValue cv;
        if (resolveCampaignRef(ref, cv)) return cv;
    }

    // ── random.N and random.A.B ──
    //
    // A REFERENCE RATHER THAN A FUNCTION, deliberately. script/Expr.cpp says
    // in its own header that it does not know what a Game is -- which is what
    // lets it be unit-tested on `2 + 3 * 4` with no world loaded -- and a
    // random() there would have had to be handed a generator to keep that
    // true. The resolver already has the Game, and `if random.100 < 30` reads
    // no worse than the call would have.
    //
    // It draws from m_world.simRng, THE SIMULATION'S OWN STREAM: per-world,
    // saved as full state rather than as a seed (see Game::simRngState), and
    // only ever touched from the turn thread, which is where tick() runs it
    // from inside processTurn(). A second generator here would have been a
    // second thing to save, and a bare rand() would have been the
    // process-global, cross-thread stream that cost this project a
    // one-run-in-four Heisenbug. See the note at the top of Game_TurnLogic.cpp.
    //
    // Modulo, so one draw per call whatever the range: rejection sampling
    // would spend a variable number of draws and two runs of the same script
    // would stop agreeing. The bias that buys is at most one part in 2^30 for
    // any range a map script has reason to ask for.
    if (ref.rfind("random.", 0) == 0) {
        const std::string rest = ref.substr(7);
        const size_t dot = rest.find('.');
        long long lo = 0, hi = 0;
        bool ok = true;
        try {
            if (dot == std::string::npos) {          // random.N  →  0 .. N-1
                hi = std::stoll(rest) - 1;
            } else {                                  // random.A.B →  A .. B
                lo = std::stoll(rest.substr(0, dot));
                hi = std::stoll(rest.substr(dot + 1));
            }
        } catch (...) { ok = false; }
        if (!ok) {
            addError("", 0, "random: expected random.<n> or random.<lo>.<hi>, got " + ref);
            return {};
        }
        if (hi < lo) {
            // random.0 asked for "a number below zero of them". Answer lo and
            // say so, rather than taking a modulo by zero.
            addError("", 0, "random: empty range in " + ref);
            return ScriptValue::makeInt(lo);
        }
        const long long span = hi - lo + 1;
        return ScriptValue::makeInt(lo + (long long)(m_game->simRand() % span));
    }

    // ── mod.<id> and mod.<id>.<field> ──
    //
    // Mod ids are reverse-DNS and full of dots, so where the id stops and a
    // field starts cannot be decided by splitting on '.'. It is decided by
    // matching against the ids that are actually installed, longest first --
    // `mod.com.example.x` is the mod, `mod.com.example.x.version` is its
    // version, and both work even if some other mod is called `com.example`.
    //
    // An id that is not installed resolves to a MOD that is simply false,
    // never an error: asking whether a mod is present is the point, and a
    // script that asks about one the player does not have must still run.
    if (ref.rfind("mod.", 0) == 0) {
        const std::string rest = ref.substr(4);
        std::string bestId;
        bool bestLoaded = false;
        std::string bestField;
        for (const auto& m : ModManager::get().mods()) {
            const std::string& id = m.id;
            if (id.empty() || rest.compare(0, id.size(), id) != 0) continue;
            std::string field;
            if (rest.size() == id.size())            field.clear();
            else if (rest[id.size()] == '.')         field = rest.substr(id.size() + 1);
            else                                    continue;   // a longer id, not this one
            if (id.size() <= bestId.size()) continue;            // keep the longest match
            bestId = id;
            bestField = field;
            bestLoaded = m.enabled && m.state == ModState::Active;
            if (field.empty()) continue;
            // Fields resolve below, once the best id is settled.
        }
        if (bestId.empty()) {
            // Not installed. The reference still answers, as false.
            const size_t dot = rest.find_last_of('.');
            static const char* kFields[] = {"loaded", "enabled", "version", "name"};
            bool looksLikeField = false;
            if (dot != std::string::npos)
                for (const char* f : kFields)
                    if (rest.compare(dot + 1, std::string::npos, f) == 0) looksLikeField = true;
            if (looksLikeField) return ScriptValue::makeStr("");
            return ScriptValue::makeMod(rest, false);
        }
        if (bestField.empty()) return ScriptValue::makeMod(bestId, bestLoaded);
        for (const auto& m : ModManager::get().mods()) {
            if (m.id != bestId) continue;
            if (bestField == "loaded" || bestField == "enabled")
                return ScriptValue::makeBool(bestLoaded);
            if (bestField == "version") return ScriptValue::makeStr(m.manifest.version);
            if (bestField == "name")
                return ScriptValue::makeStr(m.manifest.name.empty() ? m.id : m.manifest.name);
            break;
        }
        addError("", 0, "mod." + bestId + ": unknown field '" + bestField + "'");
        return {};
    }

    // Parse references
    // country.ISO.property
    // province.ID.property
    // map.property
    // country.ISO.at_war_with ISO
    // country.ISO.claims_province ID

    auto parts = tokenize(ref);
    if (parts.empty()) return ScriptValue{};

    std::string root = parts[0];
    std::vector<std::string> dots;
    {
        std::string cur;
        for (char c : root) {
            if (c == '.') { if (!cur.empty()) dots.push_back(cur); cur.clear(); }
            else cur += c;
        }
        if (!cur.empty()) dots.push_back(cur);
    }

    // var.NAME — script-global user variable
    if (dots.size() >= 2 && dots[0] == "var") {
        auto it = m_globals.find(dots[1]);
        return it != m_globals.end() ? it->second : ScriptValue{};
    }

    // array.NAME.length / array.NAME.<index>
    if (dots.size() >= 3 && dots[0] == "array") {
        auto it = m_arrays.find(dots[1]);
        if (it == m_arrays.end()) return ScriptValue{};
        if (dots[2] == "length") return ScriptValue::makeInt((long long)it->second.size());
        try {
            long long idx = std::stoll(dots[2]);
            if (idx >= 0 && idx < (long long)it->second.size()) return it->second[idx];
        } catch (...) {}
        return ScriptValue{};
    }

    // list.NAME.length / list.NAME.front / list.NAME.back
    if (dots.size() >= 3 && dots[0] == "list") {
        auto it = m_lists.find(dots[1]);
        if (it == m_lists.end()) return ScriptValue{};
        if (dots[2] == "length") return ScriptValue::makeInt((long long)it->second.size());
        if (dots[2] == "front") return it->second.empty() ? ScriptValue{} : it->second.front();
        if (dots[2] == "back") return it->second.empty() ? ScriptValue{} : it->second.back();
        return ScriptValue{};
    }

    if (dots.size() >= 2 && dots[0] == "map") {
        std::string prop = dots[1];
        if (prop == "date") {
            // Live date if the game has one (scripts can change it)
            if (!m_game->m_mapDate.empty()) return ScriptValue::makeStr(m_game->m_mapDate);
            // Fall back to metadata
            auto it = m_game->m_odmJsonData.find("metadata.json");
            if (it != m_game->m_odmJsonData.end()) {
                try {
                    auto j = nlohmann::json::parse(it->second);
                    return ScriptValue::makeStr(j.value("map_date", "Unknown"));
                } catch (...) {}
            }
            return ScriptValue::makeStr("Unknown");
        }
        if (prop == "name") {
            auto it = m_game->m_odmJsonData.find("metadata.json");
            if (it != m_game->m_odmJsonData.end()) {
                try {
                    auto j = nlohmann::json::parse(it->second);
                    return ScriptValue::makeStr(j.value("name", "Unknown"));
                } catch (...) {}
            }
            return ScriptValue::makeStr("Unknown");
        }
        if (prop == "turn") return ScriptValue::makeInt(m_game->m_turnNumber);
        // ── Whether a language model is answering diplomacy ──
        //
        // Asked for by mapmakers: a scenario written around bargaining with a
        // machine correspondent plays quite differently from one where the only
        // diplomacy is the scripted kind, and a script has no other way to tell.
        // False whenever the module is absent, so a map that branches on this
        // still runs -- it simply takes the other branch.
        if (prop == "llm_diplomacy") return ScriptValue::makeBool(m_game->m_llmAvailable);
        // Whether goods are produced and eaten in this world. The goods
        // references read 0 without it, which is true and is not the same
        // thing as a country that has run out.
        if (prop == "goods_economy") return ScriptValue::makeBool(m_game->m_goodsEconomy);
        if (prop == "mail_enabled") return ScriptValue::makeBool(m_game->mailAvailable());
        if (prop == "country_count") {
            long long n = 0;
            for (const auto& [id, c] : m_game->m_countries.getAll()) {
                (void)c;
                if (id > 0 && id < Game::REBEL_CID_MIN) ++n;
            }
            return ScriptValue::makeInt(n);
        }
    }

    // rules.<name> — readable as well as settable
    if (dots.size() == 2 && dots[0] == "rules") {
        if (dots[1] == "rebellions") return ScriptValue::makeBool(!m_game->m_scriptRebellionsOff);
        return {};
    }

    // ── Naming a country without knowing its code ──
    //
    // A generated world hands out codes the mapmaker never sees, so
    // `country.ISO` is unusable there. These name a country by something a
    // script CAN know: who owns a province, who is biggest, who the player
    // is. Each rewrites to the ISO form and falls through to it, so there is
    // one implementation of every country property.
    if (dots.size() >= 3 && dots[0] == "country" &&
        (dots[1] == "of_province" || dots[1] == "largest" || dots[1] == "player")) {
        int cid = -1;
        size_t propAt = 2;
        if (dots[1] == "of_province") {
            if (dots.size() < 4) return {};
            int pid = 0;
            try { pid = std::stoi(dots[2]); } catch (...) { return {}; }
            if (const Province* p = m_game->m_provinces.getProvinceById(pid)) cid = p->countryId;
            propAt = 3;
        } else if (dots[1] == "player") {
            cid = m_game->m_playerCountryId;
        } else {
            long long best = -1;
            for (const auto& [id, c] : m_game->m_countries.getAll()) {
                (void)c;
                if (id <= 0 || id >= Game::REBEL_CID_MIN) continue;
                long long n = 0;
                for (int owner : m_game->m_provinceCountryLookup) if (owner == id) ++n;
                if (n > best) { best = n; cid = id; }
            }
        }
        const Country* c = (cid > 0) ? m_game->m_countries.getCountry(cid) : nullptr;
        if (!c) return {};
        std::string rebuilt = "country." + c->isoA3;
        for (size_t k = propAt; k < dots.size(); ++k) rebuilt += "." + dots[k];
        for (size_t k = 1; k < parts.size(); ++k) rebuilt += " " + parts[k];
        return resolveRef(rebuilt, localVars);
    }

    // country.ISO.property
    if (dots.size() >= 3 && dots[0] == "country") {
        std::string iso = dots[1];
        std::string prop = dots[2];
        int cid = -1;
        for (auto& [id, c] : m_game->m_countries.getAll())
            if (c.isoA3 == iso) { cid = id; break; }
        const Country* c = cid < 0 ? nullptr : m_game->m_countries.getCountry(cid);
        // A country that is gone holds nothing. A secession put down, an
        // empire dissolved: "has it no provinces left" must read true, not
        // empty, or the script asking it never learns the war is over.
        if (!c) return prop == "province_count" ? ScriptValue::makeInt(0) : ScriptValue{};

        // ── `country.USA.at_war_with RUS`, as documented ──
        //
        // The spaced form has been in the docs and the editor's hints since the
        // first version, and never worked: the other code arrives as a second
        // word, not a fourth segment, so the read was always false. Folded into
        // the dotted form, which is the one implementation.
        if (dots.size() == 3 && parts.size() >= 2 &&
            (prop == "at_war_with" || prop == "allied_with" || prop == "claims_province" ||
             prop == "non_aggression" || prop == "guaranteed")) {
            auto lv = localVars.find(parts[1]);
            dots.push_back(lv != localVars.end() ? lv->second.asString() : parts[1]);
        }

        if (prop == "treasury") return ScriptValue::makeFloat(c->treasury);
        if (prop == "name") return ScriptValue::makeStr(c->name);
        if (prop == "iso") return ScriptValue::makeStr(c->isoA3);
        if (prop == "color") return ScriptValue::makeStr("color");

        // ── who governs (ABI 1.3) ──
        //
        // A scenario script's whole job is asking what the world is, and
        // "which party is in power" is the question the party rules exist to
        // make askable. Read-only: a script may branch on a government, and
        // installing one is an election's business, not a condition's.
        //
        // EMPTY WHEN THE RULES ARE OFF, which is the default. A script that
        // tests ruling_party on a world without parties gets "" -- a real
        // answer that a comparison handles -- rather than a fabricated party
        // it would then branch on.
        if (prop == "ruling_party" || prop == "ruling_party_short" ||
            prop == "ruling_party_econ" || prop == "ruling_party_social" ||
            prop == "ruling_party_support" || prop == "ruling_party_historical" ||
            prop == "party_count") {
            if (prop == "party_count")
                return ScriptValue::makeFloat((float)m_game->modCountryPartyCount(cid));
            const odparty::Party* rp = m_game->rulingParty(cid);
            if (!rp) {
                if (prop == "ruling_party" || prop == "ruling_party_short")
                    return ScriptValue::makeStr("");
                if (prop == "ruling_party_historical") return ScriptValue::makeBool(false);
                return ScriptValue::makeFloat(0.0f);
            }
            if (prop == "ruling_party")       return ScriptValue::makeStr(rp->name);
            if (prop == "ruling_party_short") return ScriptValue::makeStr(rp->shortName);
            if (prop == "ruling_party_econ")  return ScriptValue::makeFloat(rp->stance.economic);
            if (prop == "ruling_party_social") return ScriptValue::makeFloat(rp->stance.social);
            if (prop == "ruling_party_support") return ScriptValue::makeFloat(rp->support);
            // Whether the name is a matter of record. A script that prints it
            // should know: on an alt-history map every party is generated, and
            // a script that says "the SPD wins" about a generated party is
            // making the same false claim the data file refuses to make.
            return ScriptValue::makeBool(rp->historical);
        }

        // country.ISO.at_war_with.OTHER / allied_with / non_aggression / guaranteed
        //
        // Through hasRelation, which reads both rows: a scenario's relations
        // file often records a treaty for one side only, and the game treats
        // that as binding both. Reading one row made a script disagree with
        // the game about whether two countries were allied.
        if ((prop == "at_war_with" || prop == "allied_with" ||
             prop == "non_aggression" || prop == "guaranteed") && dots.size() >= 4) {
            bool CountryRelation::*flag =
                prop == "at_war_with" ? &CountryRelation::war
              : prop == "allied_with" ? &CountryRelation::alliance
              : prop == "non_aggression" ? &CountryRelation::nonAggression
              : &CountryRelation::guarantee;
            return ScriptValue::makeBool(m_game->hasRelation(iso, dots[3], flag));
        }
        // country.ISO.claims_province ID
        if (prop == "claims_province" && dots.size() >= 4) {
            int pid = 0;
            try { pid = std::stoi(dots[3]); } catch (...) { return ScriptValue::makeBool(false); }
            auto it = m_game->m_claims.find(iso);
            if (it != m_game->m_claims.end()) {
                return ScriptValue::makeBool(std::find(it->second.begin(), it->second.end(), pid) != it->second.end());
            }
            return ScriptValue::makeBool(false);
        }
        // country.ISO.exiled / country.ISO.exile_standing -- a government in
        // exile (src/Game_Exile.cpp), in a world that has the rule. Standing
        // reads 0 for a country that is not in exile.
        if (prop == "exiled")
            return ScriptValue::makeBool(m_game->m_exiles.count(cid) > 0);
        if (prop == "exile_standing") {
            auto ex = m_game->m_exiles.find(cid);
            return ScriptValue::makeFloat(ex == m_game->m_exiles.end() ? 0.0 : ex->second.standing);
        }
        // country.ISO.province_count
        if (prop == "province_count") {
            int count = 0;
            for (auto& [pid, prov] : m_game->m_provinces.getAllProvinces())
                if (prov.countryId == cid) count++;
            return ScriptValue::makeInt(count);
        }

        // ── The army, by kind ──
        //
        // `country.ISO.troops` is everyone; `country.ISO.troops.militia` is one
        // kind. The type ids are the ones in TROOP_TYPES and never translated,
        // so a script that names `mech` keeps working in every language.
        if (prop == "troops") {
            long long men = 0;
            const int wantType = (dots.size() >= 4) ? troopTypeIndexFromId(dots[3]) : -1;
            if (dots.size() >= 4 && wantType < 0) {
                addError("", 0, "country." + iso + ".troops: no troop type called '" + dots[3] + "'");
                return {};
            }
            for (const auto& [pid, units] : m_game->m_provinceArmies)
                for (const ArmyUnit& u : units) {
                    if (u.countryId != cid) continue;
                    if (wantType >= 0 && (int)u.type != wantType) continue;
                    men += u.count;
                }
            return ScriptValue::makeInt(men);
        }

        // ── The books ──
        //
        // Read from the SAME snapshot the economy screen and the country
        // profile draw, so a script and the screen never disagree about what a
        // country earned. A country with no turn behind it yet reads zero
        // rather than erroring: turn-zero scripts are the common case.
        if (prop == "income" || prop == "expenses" || prop == "national_value" ||
            prop == "population") {
            auto hIt = m_game->m_incomeHistory.find(cid);
            if (prop == "population") return ScriptValue::makeInt(m_game->countryPopulation(cid));
            if (prop == "national_value")
                return ScriptValue::makeFloat(m_game->countryNationalValue(cid));
            if (hIt == m_game->m_incomeHistory.end() || hIt->second.empty())
                return ScriptValue::makeFloat(0.0);
            const auto& now = hIt->second.back();
            return ScriptValue::makeFloat(prop == "income" ? now.total : now.expenses);
        }

        // ── The goods economy ──
        //
        // What it holds, by key: country.ISO.goods.fuel, country.ISO.raw.metal.
        // Zero in a world without goods, which map.goods_economy tells apart.
        if ((prop == "goods" || prop == "raw") && dots.size() >= 4) {
            const bool raw = prop == "raw";
            const int i = raw ? rawIndexFromKey(dots[3]) : goodIndexFromKey(dots[3]);
            if (i < 0) {
                addError("", 0, "country." + iso + "." + prop + ": no " +
                                (raw ? "raw material" : "good") + " called '" + dots[3] + "'");
                return {};
            }
            auto sIt = m_game->m_countryStockpiles.find(cid);
            if (sIt == m_game->m_countryStockpiles.end()) return ScriptValue::makeFloat(0.0);
            return ScriptValue::makeFloat(raw ? sIt->second.raw[i] : sIt->second.goods[i]);
        }
        if (prop == "living_standards")
            return ScriptValue::makeFloat(m_game->m_goodsEconomy ? m_game->livingStandards(cid) : 0.0f);
        if (prop == "directable_factories")
            return ScriptValue::makeInt(m_game->directableFactories(cid));
        if (prop == "directed_factories")
            return ScriptValue::makeInt(m_game->directedFactories(cid));

        // ── Sector taxes, in percent; negative is a subsidy ──
        //
        // sector_tax.oil is the rate IN FORCE, the one being charged;
        // sector_tax_target.oil is where the country has set it, which the rate
        // in force walks toward a couple of points a turn.
        if ((prop == "sector_tax" || prop == "sector_tax_target") && dots.size() >= 4) {
            const int r = sectorIndexFromName(dots[3], Game::SPEC_RESOURCES);
            if (r < 0) {
                addError("", 0, "country." + iso + "." + prop + ": no sector called '" + dots[3] + "'");
                return {};
            }
            return ScriptValue::makeFloat(prop == "sector_tax" ? m_game->specTaxRate(cid, r) * 100.0f
                                                               : m_game->specTaxTargetPct(cid, r));
        }
        if (prop == "sector_tax_room")    return ScriptValue::makeFloat(m_game->specTaxRoom(cid));
        if (prop == "sector_subsidy_room") return ScriptValue::makeFloat(m_game->specSubsidyRoom(cid));

        // ── Nationalised sectors ──
        if (prop == "nationalised" && dots.size() >= 4) {
            const int r = sectorIndexFromName(dots[3], Game::SPEC_RESOURCES);
            if (r < 0) {
                addError("", 0, "country." + iso + ".nationalised: no sector called '" + dots[3] + "'");
                return {};
            }
            auto nIt = m_game->m_nationalised.find(cid);
            if (nIt != m_game->m_nationalised.end())
                for (const auto& h : nIt->second)
                    if (h.resource == Game::SPEC_RESOURCES[r]) return ScriptValue::makeBool(h.held);
            return ScriptValue::makeBool(false);
        }
        if (prop == "nationalisation_cap")
            return ScriptValue::makeInt(m_game->nationalisationCap(cid));

        // ── Monuments, nationally ──
        if (prop == "monument_slots") return ScriptValue::makeInt(m_game->monumentSlotsUsed(cid));
        if (prop == "monument_upkeep") return ScriptValue::makeFloat(m_game->monumentUpkeep(cid));

        // ── The military budget (docs/air-force.md) ──
        //
        // country.ISO.budget.air is the share of the bill being paid, 0.5 to
        // 1.5, and 1 for a country nobody has touched; country.ISO.bill.air is
        // the bill itself, what the branch strictly needs a turn -- the
        // "Required" figure on the Army screen, from the same snapshot.
        if ((prop == "budget" || prop == "bill") && dots.size() >= 4) {
            const int br = militaryBranchFromKey(dots[3]);
            if (br < 0) {
                addError("", 0, "country." + iso + "." + prop + ": no branch called '" + dots[3] +
                                "' (army, navy or air)");
                return {};
            }
            // IN DOUBLES, ON THE STEP. The budget is a float, and 1.2f widened
            // is 1.2000000476..., so `if country.USA.budget.army == 1.2` -- the
            // obvious thing to write -- was false. It is always on a 5% step,
            // so 24/20 here is the very double the literal 1.2 parses to.
            if (prop == "budget")
                return ScriptValue::makeFloat(std::round((double)m_game->militaryFunding(cid, br) * 20.0) / 20.0);
            return ScriptValue::makeFloat(m_game->modCountryMilitaryBill(cid, br));
        }
        // Every aircraft it has, at every airfield; not what is on order.
        if (prop == "aircraft") return ScriptValue::makeInt(m_game->modCountryAircraft(cid));

        // ── Research: country.ISO.researched.<node id> ──
        if (prop == "researched" && dots.size() >= 4)
            return ScriptValue::makeBool(m_game->hasResearched(dots[3], cid));

        // ── Doctrines in force: country.ISO.policy.<id> ──
        if (prop == "policy" && dots.size() >= 4)
            return ScriptValue::makeBool(m_game->modCountryHasPolicy(cid, dots[3]));

        // How many research programmes it can run -- the effective number,
        // including anything a script forced.
        if (prop == "research_groups")
            return ScriptValue::makeInt(m_game->researchGroupsUnlocked(cid));

        if (prop == "district_count") {
            m_game->ensureDefaultDistrict(cid);   // see the note in foreach district
            auto dIt = m_game->m_districts.find(cid);
            return ScriptValue::makeInt(dIt == m_game->m_districts.end()
                                        ? 0 : (long long)dIt->second.size());
        }
        // country.ISO.district.<n>.<field>
        if (prop == "district" && dots.size() >= 5) {
            m_game->ensureDefaultDistrict(cid);
            auto dIt = m_game->m_districts.find(cid);
            if (dIt == m_game->m_districts.end()) return {};
            long long n = -1;
            try { n = std::stoll(dots[3]); } catch (...) { return {}; }
            if (n < 0 || n >= (long long)dIt->second.size()) return {};
            const District& d = dIt->second[(size_t)n];
            if (dots[4] == "name")      return ScriptValue::makeStr(d.name);
            if (dots[4] == "share")     return ScriptValue::makeInt(d.sharePct);
            if (dots[4] == "provinces") return ScriptValue::makeInt((long long)d.provinces.size());
            // country.ISO.district.<n>.law.<id> -- whether that regional law is passed here
            if (dots[4] == "law" && dots.size() >= 6)
                return ScriptValue::makeBool(std::find(d.policies.begin(), d.policies.end(), dots[5]) !=
                                             d.policies.end());
            return {};
        }
    }

    // fog.enabled -- whether this world has fog at all, so a script can be
    // written once and do nothing on a map that was created without it.
    if (dots.size() == 2 && dots[0] == "fog" && dots[1] == "enabled")
        return ScriptValue::makeInt(m_game->fogOn() ? 1 : 0);

    // province.ID.visible_to.ISO, .seen_turn.ISO, .known_owner.ISO
    //
    // FOUR parts, not three, because fog has no answer without a country to
    // answer for: "is this province visible" is not a question, "is it visible
    // to France" is. Everything here reports as if the map were fully visible
    // in a world without fog, which is what the engine's own accessors do.
    if (dots.size() >= 4 && dots[0] == "province" &&
        (dots[2] == "visible_to" || dots[2] == "seen_turn" ||
         dots[2] == "known_owner")) {
        int pid = 0;
        try { pid = std::stoi(dots[1]); } catch (...) { return ScriptValue{}; }
        int cid = -1;
        for (auto& [id, c] : m_game->m_countries.getAll())
            if (c.isoA3 == dots[3]) { cid = id; break; }
        if (cid < 0) return ScriptValue{};
        if (dots[2] == "visible_to")
            return ScriptValue::makeInt(m_game->provinceVisibleTo(cid, pid) ? 1 : 0);
        if (dots[2] == "seen_turn")
            return ScriptValue::makeInt(m_game->modFogProvinceSeenTurn(cid, pid));
        const Country* kc = m_game->m_countries.getCountry(m_game->knownOwner(cid, pid));
        return ScriptValue::makeStr(kc ? kc->isoA3 : "");
    }

    // province.ID.property
    if (dots.size() >= 3 && dots[0] == "province") {
        int pid = 0;
        try { pid = std::stoi(dots[1]); } catch (...) { return ScriptValue{}; }
        std::string prop = dots[2];
        Province* p = m_game->m_provinces.getProvinceById(pid);
        if (!p) return ScriptValue{};

        if (prop == "population") {
            auto it = m_game->m_provincePopulations.find(pid);
            return ScriptValue::makeInt(it != m_game->m_provincePopulations.end() ? it->second : 0);
        }
        if (prop == "owner") {
            const Country* c = m_game->m_countries.getCountry(p->countryId);
            return ScriptValue::makeStr(c ? c->isoA3 : "");
        }
        if (prop == "name") return ScriptValue::makeStr(p->name);
        if (prop == "industry") {
            auto it = m_game->m_provinceIndustry.find(pid);
            return ScriptValue::makeInt(it != m_game->m_provinceIndustry.end() ? it->second.level : 0);
        }
        if (prop == "fortification") {
            auto it = m_game->m_provinceIndustry.find(pid);
            return ScriptValue::makeInt(it != m_game->m_provinceIndustry.end() ? it->second.fortification : 0);
        }
        // ── Monuments ──
        //
        // The KEY, not the number: "university", "missile_silo". A script that
        // compared against 2 would mean a different monument the day the
        // catalogue gains an entry, and the catalogue is designed to be
        // appended to. Empty when the province has none, so
        // `if province.42.monument == ""` is how a script asks.
        if (prop == "monument") {
            const int k = m_game->monumentKindAt(pid);
            return ScriptValue::makeStr(k < 0 ? "" : odmon::kindKey((odmon::Kind)k));
        }
        if (prop == "monument_level")
            return ScriptValue::makeInt(m_game->monumentLevelAt(pid));
        if (prop == "monument_active")
            return ScriptValue::makeBool(m_game->monumentActiveAt(pid));
        // ── The air structure: "airfield", "aa", or "" for none ──
        if (prop == "air_structure") {
            const odair::Structure* st = m_game->airStructureAt(pid);
            return ScriptValue::makeStr(!st ? "" : st->kind == odair::AIRFIELD ? "airfield" : "aa");
        }
        if (prop == "air_level") {
            const odair::Structure* st = m_game->airStructureAt(pid);
            return ScriptValue::makeInt(st ? st->level : 0);
        }
        if (prop == "air_damage") {
            const odair::Structure* st = m_game->airStructureAt(pid);
            // Stored as a float; read back to four places in double, so a
            // script that set 0.3 finds `== 0.3` true (see budget above).
            return ScriptValue::makeFloat(st ? std::round((double)st->damage * 10000.0) / 10000.0 : 0.0);
        }
        // Aircraft parked here, of every design and owner.
        if (prop == "aircraft") return ScriptValue::makeInt(m_game->aircraftBasedAt(pid));
        // What its factories are directed to make, by good key; "" when the
        // economy decides. Only a goods world directs anything.
        if (prop == "output") {
            auto it = m_game->m_provinceIndustry.find(pid);
            const int g = (it != m_game->m_provinceIndustry.end() && it->second.directed)
                              ? it->second.output : -1;
            return ScriptValue::makeStr(g >= 0 && g < GOOD_COUNT ? goodKey(g) : "");
        }
        // Whether a battle is being fought over it this turn.
        if (prop == "contested") return ScriptValue::makeBool(m_game->anyBattleAt(pid) != nullptr);
        // province.ID.troops[.TYPE] -- everyone standing here, or one kind.
        if (prop == "troops") {
            const int wantType = (dots.size() >= 4) ? troopTypeIndexFromId(dots[3]) : -1;
            if (dots.size() >= 4 && wantType < 0) {
                addError("", 0, "province." + dots[1] + ".troops: no troop type called '" +
                                dots[3] + "'");
                return {};
            }
            long long men = 0;
            auto aIt = m_game->m_provinceArmies.find(pid);
            if (aIt != m_game->m_provinceArmies.end())
                for (const ArmyUnit& u : aIt->second) {
                    if (wantType >= 0 && (int)u.type != wantType) continue;
                    men += u.count;
                }
            return ScriptValue::makeInt(men);
        }
        // Which district governs it, by name. Empty for an undivided country.
        if (prop == "district") {
            if (p->countryId > 0) m_game->ensureDefaultDistrict(p->countryId);
            auto dIt = m_game->m_districts.find(p->countryId);
            if (dIt == m_game->m_districts.end()) return ScriptValue::makeStr("");
            for (const District& d : dIt->second)
                if (std::find(d.provinces.begin(), d.provinces.end(), pid) != d.provinces.end())
                    return ScriptValue::makeStr(d.name);
            return ScriptValue::makeStr("");
        }
        // The resolver's own figure, not a re-derived one -- and measured
        // against the province's OWN government. The one-argument overload
        // answers for m_playerCountryId, so a script asking about a province
        // anywhere else was given its distance from the player's compass.
        if (prop == "rebellion_chance") {
            const Province* pr = m_game->m_provinces.getProvinceById(pid);
            return ScriptValue::makeFloat(
                m_game->getProvinceRebellionChance(pid, pr ? pr->countryId : 0));
        }
    }

    return ScriptValue::makeStr(ref); // unknown ref — return as string
}

bool ScriptEngine::setRef(const std::string& ref, const ScriptValue& val,
                           const std::unordered_map<std::string, ScriptValue>& localVars) {
    if (ref.find('{') != std::string::npos) {
        const std::string filled = interpolate(ref, localVars);
        if (filled != ref) return setRef(filled, val, localVars);
    }
    {
        std::string redirected;
        if (loopRedirect(m_game, ref, localVars, redirected)) return setRef(redirected, val, localVars);
    }
    auto parts = tokenize(ref);
    if (parts.empty()) return false;
    std::string root = parts[0];
    std::vector<std::string> dots;
    {
        std::string cur;
        for (char c : root) {
            if (c == '.') { if (!cur.empty()) dots.push_back(cur); cur.clear(); }
            else cur += c;
        }
        if (!cur.empty()) dots.push_back(cur);
    }

    // ── rules.<name> — simulation switches a map can throw ──
    if (dots.size() == 2 && dots[0] == "rules") {
        const std::string& which = dots[1];
        if (which == "rebellions") { m_game->m_scriptRebellionsOff = !val.asBool(); return true; }
        addError("", 0, "rules: no switch called '" + which + "'");
        return false;
    }

    if (dots.empty()) return false;

    // set country.ISO.treasury value
    if (dots.size() >= 3 && dots[0] == "country") {
        std::string iso = dots[1];
        std::string prop = dots[2];
        int cid = -1;
        for (auto& [id, c] : m_game->m_countries.getAll())
            if (c.isoA3 == iso) { cid = id; break; }
        if (cid < 0) return false;

        // Through the same guard a mod's write has: NaN or infinity would poison
        // every later sum, so they are refused rather than stored.
        if (prop == "treasury") {
            if (m_game->modSetCountryTreasury(cid, val.asFloat())) return true;
            addError("", 0, "treasury: not a usable number");
            return false;
        }

        // set country.ISO.budget.air 1.2 -- the Army screen's slider. Out of
        // range is an ERROR, not a clamp: a scenario that asks for 300% has a
        // typo, and quietly running it at 150% would hide it. Between steps
        // snaps to the slider's 5%.
        if (prop == "budget" && dots.size() >= 4) {
            const int br = militaryBranchFromKey(dots[3]);
            if (br < 0) {
                addError("", 0, "budget: no branch called '" + dots[3] + "' (army, navy or air)");
                return false;
            }
            const double f = val.asFloat();
            if (!(f >= odmil::kFundingMin && f <= odmil::kFundingMax)) {
                addError("", 0, "budget: expected a number from 0.5 to 1.5");
                return false;
            }
            m_game->setMilitaryFunding(cid, br, (float)f);
            return true;
        }

        // set country.ISO.goods.fuel 500 / country.ISO.raw.metal 40
        if ((prop == "goods" || prop == "raw") && dots.size() >= 4) {
            const bool raw = prop == "raw";
            const int i = raw ? rawIndexFromKey(dots[3]) : goodIndexFromKey(dots[3]);
            if (i < 0) {
                addError("", 0, prop + ": no " + (raw ? "raw material" : "good") +
                                " called '" + dots[3] + "'");
                return false;
            }
            if (!m_game->m_goodsEconomy) {
                addError("", 0, prop + ": this world has no goods economy (see map.goods_economy)");
                return false;
            }
            if (m_game->setStockpile(cid, raw, i, val.asFloat())) return true;
            addError("", 0, prop + ": expected a number from 0 to 1000000000");
            return false;
        }

        // set country.ISO.sector_tax.oil 20 -- in force at once, for a starting
        // state; set country.ISO.sector_tax_target.oil 20 -- the country's own
        // decision, which the rate walks toward as it would after a click.
        if ((prop == "sector_tax" || prop == "sector_tax_target") && dots.size() >= 4) {
            const int r = sectorIndexFromName(dots[3], Game::SPEC_RESOURCES);
            if (r < 0) {
                addError("", 0, prop + ": no sector called '" + dots[3] + "'");
                return false;
            }
            const double pct = val.asFloat();
            if (!std::isfinite(pct)) return false;
            if (prop == "sector_tax") m_game->setSpecTaxInForce(cid, r, (float)pct);
            else                      m_game->setSpecTaxPct(cid, r, (float)pct);
            return true;
        }

        // set country.ISO.nationalised.oil true -- through the rule, so the cap
        // the economic compass sets still binds.
        if (prop == "nationalised" && dots.size() >= 4) {
            const int r = sectorIndexFromName(dots[3], Game::SPEC_RESOURCES);
            if (r < 0) {
                addError("", 0, "nationalised: no sector called '" + dots[3] + "'");
                return false;
            }
            const std::string res = Game::SPEC_RESOURCES[r];
            if (val.asBool()) {
                if (m_game->nationalise(cid, res)) return true;
                auto nIt = m_game->m_nationalised.find(cid);
                if (nIt != m_game->m_nationalised.end())
                    for (const auto& h : nIt->second)
                        if (h.resource == res && h.held) return true;   // already held
                addError("", 0, "nationalised: refused -- over this country's cap (" +
                                std::to_string(m_game->nationalisationCap(cid)) + ")");
                return false;
            }
            m_game->releaseNationalised(cid, res);
            return true;
        }

        // set country.ISO.policy.<id> true -- enacted the way the player's
        // own click enacts it, cost and prerequisites included, so a scenario
        // cannot hand out a doctrine the country could never have afforded.
        if (prop == "policy" && dots.size() >= 4) {
            if (m_game->modSetCountryPolicy(cid, dots[3], val.asBool())) return true;
            addError("", 0, "policy." + dots[3] + ": refused (unknown, or the country cannot enact it now)");
            return false;
        }

        // set country.ISO.district.<n>.share 40 / .law.<id> true
        if (prop == "district" && dots.size() >= 5) {
            m_game->ensureDefaultDistrict(cid);
            long long n = -1;
            try { n = std::stoll(dots[3]); } catch (...) { return false; }
            if (dots[4] == "share")
                return m_game->modSetCountryDistrictShare(cid, (int)n, (int)val.asInt());
            if (dots[4] == "law" && dots.size() >= 6) {
                if (m_game->modSetCountryDistrictLaw(cid, (int)n, dots[5], val.asBool())) return true;
                addError("", 0, "district law: no district " + dots[3] + " or no law '" + dots[5] + "'");
                return false;
            }
            return false;
        }
        if (prop == "name") { m_game->m_countries.getAll()[cid].name = val.asString(); return true; }
        // set country.ISO.research_groups N  -- 0 hands the decision back to
        // the economy, which is how a scenario un-forces what it forced.
        if (prop == "research_groups") {
            const long long n = val.asInt();
            if (n < 0 || n > Game::RESEARCH_GROUPS_MAX) {
                addError("", 0, "research_groups: expected 0.." +
                                std::to_string(Game::RESEARCH_GROUPS_MAX));
                return false;
            }
            if (n == 0) m_game->m_scriptResearchGroups.erase(cid);
            else        m_game->m_scriptResearchGroups[cid] = (int)n;
            return true;
        }
        // ── WARS AND TREATIES GO THROUGH THE RULES ──
        //
        // These used to flip the flags, which produced states the game itself
        // never could: a declared war that skipped the guarantee chain and the
        // broken pact's credibility cost, a peace that left both armies
        // standing in each other's provinces for ever, an alliance broken with
        // the other side's troops still garrisoned on your soil. Now a war is
        // DECLARED (guarantors join, as they would), a peace is MADE (armies go
        // home), and a treaty is applied the way an agreed one is.
        if ((prop == "at_war_with" || prop == "allied_with" ||
             prop == "non_aggression" || prop == "guaranteed") && dots.size() >= 4) {
            const std::string& other = dots[3];
            if (other == iso || !m_game->m_countries.getCountryByCode(other)) {
                addError("", 0, prop + ": no other country called '" + other + "'");
                return false;
            }
            const bool on = val.asBool();
            if (prop == "at_war_with") {
                if (on) {
                    // A script outranks a truce it set itself.
                    m_game->m_scriptDeclaring = true;
                    m_game->declareWar(iso, other, true);
                    m_game->m_scriptDeclaring = false;
                } else {
                    m_game->makePeace(iso, other);
                }
                return true;
            }
            if (on && m_game->hasRelation(iso, other, &CountryRelation::war)) {
                addError("", 0, prop + ": " + iso + " and " + other +
                                " are at war; make peace first");
                return false;
            }
            const char* action =
                prop == "allied_with"    ? (on ? "request_alliance"  : "break_alliance")
              : prop == "non_aggression" ? (on ? "request_nap"       : "break_nap")
              :                            (on ? "request_guarantee" : "break_guarantee");
            // A script outranks its own neutrality and puppetry, as it does
            // its own truce.
            m_game->m_scriptDeclaring = true;
            const bool applied = m_game->applyTreatyAction(iso, other, action);
            m_game->m_scriptDeclaring = false;
            return applied;
        }

        // set country.ISO.claims_province.ID true/false -- the game's own grant
        // and revoke, which keep the claim lists and their UI in step.
        if (prop == "claims_province" && dots.size() >= 4) {
            int pid = 0;
            try { pid = std::stoi(dots[3]); } catch (...) { return false; }
            if (!m_game->m_provinces.getProvinceById(pid)) {
                addError("", 0, "claims_province: no province " + dots[3]);
                return false;
            }
            if (val.asBool()) m_game->grantClaim(iso, pid);
            else              m_game->revokeClaim(iso, pid);
            return true;
        }

        // set country.ISO.researched.<node> true -- with everything it depends
        // on, as the game unlocks a country's built infrastructure at load.
        // Research is not taken back: nothing in the game un-learns.
        if (prop == "researched" && dots.size() >= 4) {
            if (!val.asBool()) {
                addError("", 0, "researched: research cannot be taken back");
                return false;
            }
            if (m_game->grantResearch(cid, dots[3])) return true;
            addError("", 0, "researched." + dots[3] +
                            ": no such node, or a rival in its group is already researched");
            return false;
        }
        return false;
    }

    // set province.ID.property value
    if (dots.size() >= 3 && dots[0] == "province") {
        int pid = 0;
        try { pid = std::stoi(dots[1]); } catch (...) { return false; }
        std::string prop = dots[2];
        Province* p = m_game->m_provinces.getProvinceById(pid);
        if (!p) return false;

        if (prop == "population") {
            m_game->m_provincePopulations[pid] = val.asInt();
            if ((size_t)pid < m_game->m_provincePopArray.size())
                m_game->m_provincePopArray[pid] = val.asInt();
            return true;
        }
        if (prop == "owner") {
            std::string iso = val.asString();
            int newCid = -1;
            for (auto& [id, c] : m_game->m_countries.getAll())
                if (c.isoA3 == iso) { newCid = id; break; }
            if (newCid < 0) return false;
            if (newCid == p->countryId) return true;   // already theirs
            // The transfer a ceasefire and a mod use: districts reconciled,
            // claims settled, and the old owner's troops sent off the ground
            // they no longer hold.
            return m_game->modSetProvinceOwner(pid, newCid);
        }
        // Through the mod door's setter, which keeps the province's income in
        // step with its level; writing the level alone left the old income.
        if (prop == "industry") {
            if (m_game->m_provinceIndustry.find(pid) == m_game->m_provinceIndustry.end()) return false;
            return m_game->modSetProvinceIndustryLevel(pid, (int)val.asInt());
        }

        // set province.42.monument university  (or "" to clear it)
        if (prop == "monument") {
            const std::string key = val.asString();
            if (key.empty() || key == "none") { m_game->clearMonument(pid); return true; }
            const int k = odmon::kindFromKey(key);
            if (k < 0) {
                addError("", 0, "monument: no monument called '" + key + "'");
                return false;
            }
            const int level = std::max(1, m_game->monumentLevelAt(pid));
            std::string why;
            if (m_game->placeMonument(pid, k, level, why)) return true;
            addError("", 0, "monument: " + why);
            return false;
        }
        if (prop == "monument_level") {
            const int k = m_game->monumentKindAt(pid);
            if (k < 0) {
                addError("", 0, "monument_level: province " + dots[1] + " has no monument");
                return false;
            }
            std::string why;
            return m_game->placeMonument(pid, k, (int)val.asInt(), why);
        }
        if (prop == "monument_active") {
            if (m_game->monumentKindAt(pid) < 0) return false;
            return m_game->setMonumentActive(p->countryId, pid, val.asBool());
        }

        // set province.42.output machinery (or "" to hand it back) -- through
        // the rule, so the economic system's cap on directed factories binds.
        if (prop == "output") {
            const std::string key = val.asString();
            const int g = (key.empty() || key == "none") ? -1 : goodIndexFromKey(key);
            if (g < 0 && !(key.empty() || key == "none")) {
                addError("", 0, "output: no good called '" + key + "'");
                return false;
            }
            if (!m_game->m_goodsEconomy) {
                addError("", 0, "output: this world has no goods economy (see map.goods_economy)");
                return false;
            }
            if (m_game->setProvinceOutput(pid, g, p->countryId)) return true;
            addError("", 0, "output: refused -- no factory there, or the country directs all it may");
            return false;
        }
        if (prop == "fortification") {
            auto it = m_game->m_provinceIndustry.find(pid);
            if (it != m_game->m_provinceIndustry.end()) {
                it->second.fortification = (int)val.asInt();
                return true;
            }
            return false;
        }

        // ── set province.ID.air_structure airfield / aa / none ──
        //
        // PLACED, not built: like a fortification level, this is how a
        // scenario says what stood there on its start date, so it costs
        // nothing and needs no research. One per province, as the rules have
        // it -- placing an AA site where an airfield stands replaces it, and
        // aircraft parked at a field that is no longer one are lost at the
        // turn, as they would be if it were bombed out. A new structure starts
        // at level 1; set air_level after it.
        if (prop == "air_structure") {
            std::string k = val.asString();
            for (char& ch : k) ch = (char)std::tolower((unsigned char)ch);
            if (k.empty() || k == "none") { m_game->m_provinceAir.erase(pid); return true; }
            const odair::Kind kind = odair::kindFromKey(k);
            if (kind == odair::NONE) {
                addError("", 0, "air_structure: expected airfield, aa or none, not '" + k + "'");
                return false;
            }
            odair::Structure& st = m_game->m_provinceAir[pid];
            if (st.kind != kind) st = odair::Structure{kind, 1, 0.0f};
            return true;
        }
        if (prop == "air_level" || prop == "air_damage") {
            auto it = m_game->m_provinceAir.find(pid);
            if (it == m_game->m_provinceAir.end() || it->second.kind == odair::NONE) {
                addError("", 0, prop + ": no airfield or AA site in province " + std::to_string(pid) +
                                " (set air_structure first)");
                return false;
            }
            if (prop == "air_level") {
                const long long l = val.asInt();
                if (l < 1 || l > odair::kMaxLevel) {
                    addError("", 0, "air_level: expected 1 to 3 (air_structure none removes it)");
                    return false;
                }
                it->second.level = (int)l;
                return true;
            }
            const double d = val.asFloat();
            if (!(d >= 0.0 && d <= 1.0)) {
                addError("", 0, "air_damage: expected a number from 0 to 1");
                return false;
            }
            it->second.damage = (float)d;
            return true;
        }

        // ── set province.ID.troops[.TYPE] N ──
        //
        // The garrison this province holds for its OWNER. Setting a total with
        // no type named puts the difference into line infantry and takes any
        // shortfall off the largest formations first, so `set
        // province.5.troops 0` empties the province rather than leaving an
        // untouched remainder of some other kind.
        if (prop == "troops") {
            const int cid = p->countryId;
            if (cid <= 0) return false;
            const long long want = std::max(0LL, val.asInt());
            auto& units = m_game->m_provinceArmies[pid];

            if (dots.size() >= 4) {
                const int t = troopTypeIndexFromId(dots[3]);
                if (t < 0) {
                    addError("", 0, "province." + dots[1] + ".troops: no troop type called '" +
                                    dots[3] + "'");
                    return false;
                }
                for (ArmyUnit& u : units)
                    if (u.countryId == cid && (int)u.type == t) {
                        u.count = (int)want;
                        units.erase(std::remove_if(units.begin(), units.end(),
                                     [](const ArmyUnit& x) { return x.count <= 0; }), units.end());
                        return true;
                    }
                if (want > 0) m_game->addTroopsTo(pid, cid, (int)want, (TroopType)t);
                return true;
            }

            long long have = 0;
            for (const ArmyUnit& u : units) if (u.countryId == cid) have += u.count;
            if (want > have) {
                m_game->addTroopsTo(pid, cid, (int)(want - have), TROOP_LINE);
                return true;
            }
            long long cut = have - want;
            // Largest first, so a partial cut lands on the mass rather than
            // wiping out a small specialist formation for arithmetic reasons.
            std::sort(units.begin(), units.end(), [](const ArmyUnit& a, const ArmyUnit& b) {
                return a.count > b.count;
            });
            for (ArmyUnit& u : units) {
                if (cut <= 0) break;
                if (u.countryId != cid) continue;
                const long long take = std::min<long long>(cut, u.count);
                u.count -= (int)take;
                cut -= take;
            }
            units.erase(std::remove_if(units.begin(), units.end(),
                         [](const ArmyUnit& x) { return x.count <= 0; }), units.end());
            return true;
        }
    }

    // set var.NAME value — script-global user variable
    if (dots.size() >= 2 && dots[0] == "var") {
        m_globals[dots[1]] = val;
        return true;
    }

    // set map.date "Month Year" — the only writable map property
    if (dots.size() >= 2 && dots[0] == "map") {
        if (dots[1] == "date") {
            m_game->m_mapDate = val.asString();
            return true;
        }
        return false;
    }

    return false;
}