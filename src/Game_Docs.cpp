// ═══ PLEDGES & INFORMATION ═══════════════════════════════════════════════════
//
// The project's own documents, readable from the main menu: the README, the
// code of conduct, the licence, the security policy, the accessibility
// statement, the CLA, the AI pledge and the censorship pledge. A player should
// not need a browser and a GitHub account to find out what they agreed to,
// what the game does with an LLM, which flags it will hide for them and which
// it never will, or how to report a hole in it.
//
// THE FILES. The originals sit at the top of the repository, where readers of
// the source expect them; the game reads byte-for-byte copies in data/docs/,
// which is what ships. tools/sync_docs.py writes the copies, and its --check in
// tests/run_all.sh fails when one has drifted. DOCS below is in the same order
// as that tool's list.
//
// THE MARKDOWN. Enough of it to read comfortably and no more: headings, rules,
// lists, quotes, fenced code, and paragraphs re-flowed (the files are wrapped
// at ~78 columns for a terminal, and a reading pane is wider). Inline marks are
// dropped rather than drawn -- **bold** reads as bold-less text, a link as its
// words and then its address -- because the game's text renderer has one weight.
// HTML in the README is stripped to its text.
//
// TWO LOOKS. New Age's ledger (square, ruled, the sheets' ink) and
// Classic's translucent boxes over the menu background, the same split as the
// world and map browsers. The documents themselves are English; the screen
// says so in any other language rather than pretending.
#include "Game.h"
#include "GameInternals.h"
#include "Audio.h"
#include "Sheet.h"
#include "Theme.h"   // force-included in the client, not the server
#include "i18n/Locale.h"
#include "i18n/Text.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

struct Doc { const char* file; const char* title; };
const Doc DOCS[] = {
    {"README.md", "Read me"},
    {"CODE_OF_CONDUCT.md", "Code of conduct"},
    {"LICENSE", "Licence"},
    {"SECURITY.md", "Reporting a vulnerability"},
    {"ACCESSIBILITY.md", "Accessibility"},
    {"CLA.md", "Contributor licence agreement"},
    {"AI-PLEDGE.md", "AI pledge"},
    {"CENSOR.md", "Censorship pledge"},
};
constexpr int DOC_COUNT = (int)(sizeof(DOCS) / sizeof(DOCS[0]));

// The extractor reads T("...") literals; never called.
[[maybe_unused]] void docsI18nAnchor() {
    (void)T("Read me");
    (void)T("Code of conduct");
    (void)T("Licence");
    (void)T("Reporting a vulnerability");
    (void)T("Accessibility");
    (void)T("Contributor licence agreement");
    (void)T("AI pledge");
    (void)T("Censorship pledge");
}

// ── Markdown, as little as reads well ──

// Inline marks out: **x**, __x__, `x`, [words](url) -> "words (url)",
// ![alt](src) -> alt, <tags> -> nothing, &amp; and friends -> the character.
std::string trim(const std::string& s);

// The ']' that closes the '[' at `open`, counting nested pairs.
size_t matchBracket(const std::string& s, size_t open) {
    int depth = 0;
    for (size_t k = open; k < s.size(); ++k) {
        if (s[k] == '[') ++depth;
        else if (s[k] == ']' && --depth == 0) return k;
    }
    return std::string::npos;
}

std::string plainInline(const std::string& s) {
    std::string o;
    o.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        const char c = s[i];
        if (c == '<') {   // an HTML tag: skip to its end
            const size_t e = s.find('>', i);
            if (e != std::string::npos && e - i < 200) { i = e + 1; continue; }
        }
        // An image: dropped whole. The viewer draws text only, and an alt
        // text standing on a line of its own ("The world map") reads as a
        // stray caption to a picture that is not there.
        if (c == '!' && i + 1 < s.size() && s[i + 1] == '[') {
            const size_t close = matchBracket(s, i + 1);
            if (close != std::string::npos && close + 1 < s.size() && s[close + 1] == '(') {
                const size_t end = s.find(')', close);
                if (end != std::string::npos) { i = end + 1; continue; }
            }
            ++i;
            continue;
        }
        if (c == '[') {
            // Matched, not the first ']': a badge is a link around an image.
            const size_t close = matchBracket(s, i);
            if (close != std::string::npos && close + 1 < s.size() && s[close + 1] == '(') {
                const size_t end = s.find(')', close);
                if (end != std::string::npos) {
                    const std::string words = plainInline(s.substr(i + 1, close - i - 1));
                    const std::string url = s.substr(close + 2, end - close - 2);
                    i = end + 1;
                    if (trim(words).empty()) continue;   // a link around an image: a badge
                    o += words;
                    // An address worth reading: not an anchor, not a relative image.
                    if (url.rfind("http", 0) == 0 || url.find(".md") != std::string::npos)
                        if (url != words) o += " (" + url + ")";
                    continue;
                }
            }
        }
        if ((c == '*' || c == '_') && i + 1 < s.size() && s[i + 1] == c) { i += 2; continue; }
        if (c == '`') { ++i; continue; }
        if (c == '&') {
            static const std::pair<const char*, const char*> ents[] = {
                {"&amp;", "&"}, {"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&nbsp;", " "}, {"&#39;", "'"}};
            bool hit = false;
            for (const auto& [from, to] : ents)
                if (s.compare(i, strlen(from), from) == 0) { o += to; i += strlen(from); hit = true; break; }
            if (hit) continue;
        }
        o += c;
        ++i;
    }
    return o;
}

std::string trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t\r");
    if (a == std::string::npos) return "";
    return s.substr(a, s.find_last_not_of(" \t\r") - a + 1);
}

// Greedy wrap at words to `width` pixels; a word wider than the line is cut.
std::vector<std::string> wrap(const std::string& text, int width, int fs) {
    std::vector<std::string> out;
    std::string line, word;
    auto put = [&]() {
        if (word.empty()) return;
        const std::string trial = line.empty() ? word : line + " " + word;
        if (!line.empty() && MeasureText(trial.c_str(), fs) > width) {
            out.push_back(line);
            line = word;
        } else {
            line = trial;
        }
        word.clear();
        while (MeasureText(line.c_str(), fs) > width && line.size() > 8) {   // one long URL
            size_t cut = line.size() - 1;
            while (cut > 4 && MeasureText(line.substr(0, cut).c_str(), fs) > width) --cut;
            out.push_back(line.substr(0, cut));
            line = line.substr(cut);
        }
    };
    for (char c : text) {
        if (c == ' ' || c == '\t') put();
        else word += c;
    }
    put();
    if (!line.empty() || out.empty()) out.push_back(line);
    return out;
}

}  // namespace

// The document laid out as lines for a pane `width` pixels wide.
void Game::layoutDoc(int index, int width) {
    const std::string key = std::to_string(index) + ":" + std::to_string(width) + ":" + od::i18n::current().code;
    if (key == m_docLayoutKey) return;
    m_docLayoutKey = key;
    m_docLines.clear();

    std::ifstream in(m_dataDir + "docs/" + DOCS[index].file, std::ios::binary);
    if (!in) {
        m_docLines.push_back({T("This document is missing from the game's data folder."), 18, DocLine::Body, 0});
        return;
    }
    std::stringstream ss;
    ss << in.rdbuf();
    std::string src = ss.str();

    std::vector<std::string> rows;
    {
        std::string r;
        std::istringstream ls(src);
        while (std::getline(ls, r)) rows.push_back(r);
    }

    std::string para;          // a paragraph being gathered across hard-wrapped lines
    DocLine::Kind paraKind = DocLine::Body;
    int paraIndent = 0;
    auto emit = [&](const std::string& text, int fs, DocLine::Kind kind, int indent) {
        const int lead = indent * 22 + (kind == DocLine::Bullet || kind == DocLine::Quote ? 18 : 0);
        bool first = true;
        for (const auto& l : wrap(text, width - lead, fs)) {
            m_docLines.push_back({l, fs, first ? kind : (kind == DocLine::Bullet ? DocLine::Continued : kind), indent});
            first = false;
        }
    };
    auto flush = [&]() {
        if (para.empty()) return;
        const std::string text = trim(plainInline(para));
        para.clear();
        if (text.empty()) { paraKind = DocLine::Body; return; }   // it was only pictures
        emit(text, 16, paraKind, paraIndent);
        m_docLines.push_back({"", 8, DocLine::Gap, 0});
        paraKind = DocLine::Body;
        paraIndent = 0;
    };
    bool fence = false;
    for (const std::string& raw : rows) {
        std::string row = raw;
        if (!row.empty() && row.back() == '\r') row.pop_back();
        const std::string t = trim(row);
        if (t.rfind("```", 0) == 0) { flush(); fence = !fence; continue; }
        if (fence) { m_docLines.push_back({row, 14, DocLine::Code, 1}); continue; }
        if (t.empty()) { flush(); continue; }
        const size_t lead = row.find_first_not_of(' ');
        const int indent = (int)std::min<size_t>(lead / 2, 4);
        if (t[0] == '#') {
            flush();
            size_t level = t.find_first_not_of('#');
            if (level == std::string::npos) continue;
            const std::string text = plainInline(trim(t.substr(level)));
            const int fs = level == 1 ? 28 : level == 2 ? 22 : 18;
            if (!m_docLines.empty()) m_docLines.push_back({"", level == 1 ? 14 : 8, DocLine::Gap, 0});
            emit(text, fs, level <= 2 ? DocLine::Heading : DocLine::SubHeading, 0);
            if (level <= 2) m_docLines.push_back({"", 6, DocLine::Rule, 0});
            m_docLines.push_back({"", 6, DocLine::Gap, 0});
            continue;
        }
        if (t == "---" || t == "***" || t == "___") { flush(); m_docLines.push_back({"", 12, DocLine::Rule, 0}); continue; }
        if (t[0] == '|') {   // a table row: drawn as written, minus the pipes
            flush();
            if (t.find_first_not_of("|-: ") == std::string::npos) continue;   // its separator
            std::string cells;
            std::stringstream cs(t);
            std::string cell;
            while (std::getline(cs, cell, '|')) {
                cell = trim(cell);
                if (cell.empty()) continue;
                cells += (cells.empty() ? "" : "   ·   ") + plainInline(cell);
            }
            emit(cells, 15, DocLine::Body, 1);
            continue;
        }
        const bool bullet = (t.size() > 1 && (t[0] == '-' || t[0] == '*' || t[0] == '+') && t[1] == ' ');
        size_t digits = 0;
        while (digits < t.size() && isdigit((unsigned char)t[digits])) ++digits;
        const bool numbered = digits > 0 && digits + 1 < t.size() && (t[digits] == '.' || t[digits] == ')') && t[digits + 1] == ' ';
        if (bullet || numbered) {
            flush();
            para = bullet ? t.substr(2) : t;   // a number stays: "3. ..." is the clause's name
            paraKind = DocLine::Bullet;
            paraIndent = indent;
            if (numbered) paraKind = DocLine::Numbered;
            continue;
        }
        if (t[0] == '>') {
            if (paraKind != DocLine::Quote) flush();
            para += (para.empty() ? "" : " ") + trim(t.substr(1));
            paraKind = DocLine::Quote;
            continue;
        }
        para += (para.empty() ? "" : " ") + t;
    }
    flush();
}

void Game::openDocs() {
    m_currentScreen = SCREEN_DOCS;
    m_docScroll = 0;
    m_docLayoutKey.clear();
    Audio::get().playSfx("click_light");
}

namespace {
struct DocsLayout { Rectangle list, pane, back; float rowH; };
DocsLayout docsLayout(int W, int H) {
    DocsLayout L;
    const float listW = std::min(300.0f, W * 0.26f);
    L.list = {32, 96, listW, (float)H - 96 - 80};
    L.pane = {32 + listW + 24, 96, (float)W - (32 + listW + 24) - 32, (float)H - 96 - 40};
    L.back = {20, (float)H - 56, 140, 38};
    L.rowH = 44;
    return L;
}
}  // namespace

void Game::drawDocs() {
    drawMenuBackground();
    odTheme::ChromeScope chromed;   // New Age's colours, when it is the theme
    odTheme::g_chrome.screenArea = (float)m_screenW * (float)m_screenH;
    const bool ledger = odTheme::chromeLedger();
    const DocsLayout L = docsLayout(m_screenW, m_screenH);
    const Color accent = hexToColor(m_config.accent());
    const Vector2 mouse = getMouse();
    const Color ink = ledger ? odSheet::kInk : RAYWHITE;
    const Color dim = ledger ? odSheet::kDim : Color{170, 170, 182, 255};

    if (!ledger) DrawRectangle(0, 0, m_screenW, m_screenH, Color{0, 0, 0, 150});
    else DrawRectangle(0, 0, m_screenW, m_screenH, Color{8, 10, 14, 235});
    DrawText(T("Pledges & Information"), 32, 34, 32, ledger ? odSheet::kInk : accent);
    if (strcmp(od::i18n::current().code, "en") != 0) {
        const char* note = T("These documents are in English.");
        DrawText(note, m_screenW - 32 - MeasureText(note, 15), 46, 15, dim);
    }

    // ── The list ──
    for (int i = 0; i < DOC_COUNT; ++i) {
        const Rectangle r{L.list.x, L.list.y + i * (L.rowH + 6), L.list.width, L.rowH};
        const bool on = i == m_docIndex, hov = CheckCollisionPointRec(mouse, r);
        if (ledger) {
            DrawRectangleRec(r, on ? Color{34, 42, 54, 255} : hov ? Color{27, 33, 43, 255} : odSheet::kBand);
            DrawRectangleLinesEx(r, 1, on ? accent : odSheet::kEdge);
            if (on) DrawRectangleRec({r.x, r.y, 3, r.height}, accent);
        } else {
            DrawRectangleRounded(r, 0.18f, 6, on ? Color{60, 60, 80, 235} : hov ? Color{44, 44, 60, 220} : Color{24, 24, 34, 200});
            DrawRectangleRoundedLines(r, 0.18f, 6, on ? accent : Color{80, 80, 100, 200});
        }
        int fs = 18;
        const std::string t = odText::fitToWidth(T(DOCS[i].title), (int)r.width - 28, fs, 11);
        DrawText(t.c_str(), (int)r.x + 16, (int)(r.y + (r.height - fs) / 2), fs, on ? ink : dim);
    }

    // ── The page ──
    const Rectangle P = L.pane;
    if (ledger) {
        DrawRectangleRec(P, odSheet::kGround);
        DrawRectangleLinesEx(P, 1, odSheet::kEdge);
    } else {
        DrawRectangleRounded(P, 0.02f, 6, Color{16, 16, 24, 225});
        DrawRectangleRoundedLines(P, 0.02f, 6, Color{80, 80, 100, 200});
    }
    const int padX = 28, padY = 22;
    const int textW = (int)P.width - padX * 2 - 14;
    layoutDoc(m_docIndex, textW);
    float total = 0;
    for (const auto& l : m_docLines) total += l.fs + (l.kind == DocLine::Gap || l.kind == DocLine::Rule ? 0 : 6);
    const float viewH = P.height - padY * 2;
    m_docMaxScroll = std::max(0.0f, total - viewH);
    m_docScroll = std::clamp(m_docScroll, 0.0f, m_docMaxScroll);

    BeginScissorMode((int)P.x + 1, (int)P.y + padY / 2, (int)P.width - 2, (int)P.height - padY);
    float y = P.y + padY - m_docScroll;
    const float x0 = P.x + padX;
    for (const auto& l : m_docLines) {
        const float h = l.fs + (l.kind == DocLine::Gap || l.kind == DocLine::Rule ? 0 : 6);
        if (y + h >= P.y && y <= P.y + P.height) {
            const float x = x0 + l.indent * 22;
            switch (l.kind) {
                case DocLine::Heading:
                    DrawText(l.text.c_str(), (int)x, (int)y, l.fs, ledger ? ink : accent);
                    break;
                case DocLine::SubHeading:
                    DrawText(l.text.c_str(), (int)x, (int)y, l.fs, ink);
                    break;
                case DocLine::Rule:
                    DrawRectangleRec({x0, y + l.fs / 2.0f, (float)textW, 1}, ledger ? odSheet::kRule : Color{90, 90, 110, 160});
                    break;
                case DocLine::Bullet:
                    DrawCircle((int)x + 7, (int)(y + l.fs / 2.0f + 1), 2.5f, ledger ? accent : dim);
                    DrawText(l.text.c_str(), (int)x + 18, (int)y, l.fs, ink);
                    break;
                case DocLine::Numbered:
                case DocLine::Continued:
                    DrawText(l.text.c_str(), (int)x + 18, (int)y, l.fs, ink);
                    break;
                case DocLine::Quote:
                    DrawRectangleRec({x + 4, y - 2, 3, (float)l.fs + 6}, ledger ? accent : Color{120, 120, 140, 200});
                    DrawText(l.text.c_str(), (int)x + 18, (int)y, l.fs, dim);
                    break;
                case DocLine::Code:
                    DrawRectangleRec({x - 8, y - 3, (float)textW - l.indent * 22 + 8, (float)l.fs + 6},
                                     ledger ? odSheet::kBand : Color{30, 30, 42, 220});
                    DrawText(l.text.c_str(), (int)x, (int)y, l.fs, dim);
                    break;
                case DocLine::Gap:
                    break;
                case DocLine::Body:
                default:
                    DrawText(l.text.c_str(), (int)x, (int)y, l.fs, ink);
                    break;
            }
        }
        y += h;
    }
    EndScissorMode();
    if (m_docMaxScroll > 0) {   // the scrollbar
        const Rectangle track{P.x + P.width - 12, P.y + 10, 5, P.height - 20};
        DrawRectangleRec(track, ledger ? odSheet::kTrack : Color{40, 40, 54, 200});
        const float hh = std::max(28.0f, track.height * viewH / total);
        const float hy = track.y + (track.height - hh) * (m_docScroll / m_docMaxScroll);
        DrawRectangleRec({track.x, hy, track.width, hh}, ledger ? odSheet::kEdge : accent);
    }

    // The file it came from, for anyone who wants it outside the game.
    const std::string where = std::string("data/docs/") + DOCS[m_docIndex].file;
    DrawText(where.c_str(), (int)P.x, (int)(P.y + P.height + 12), 13, dim);

    // ── Back ──
    if (ledger) {
        menuButton(L.back, T("Back"));
    } else {
        const bool hov = CheckCollisionPointRec(mouse, L.back);
        DrawRectangleRounded(L.back, 0.2f, 6, hov ? Color{60, 60, 80, 255} : Color{40, 40, 60, 220});
        DrawRectangleRoundedLines(L.back, 0.2f, 6, hov ? accent : Color{80, 80, 100, 200});
        const char* b = T("< Back");
        DrawText(b, (int)(L.back.x + (L.back.width - MeasureText(b, 20)) / 2), (int)L.back.y + 9, 20, RAYWHITE);
    }
}

void Game::updateDocs() {
    const DocsLayout L = docsLayout(m_screenW, m_screenH);
    const Vector2 mouse = getMouse();
    if (IsKeyPressed(KEY_ESCAPE) || IsKeyPressed(KEY_BACKSPACE) ||
        (clickReleasedHere() && CheckCollisionPointRec(mouse, L.back))) {
        Audio::get().playSfx("click_light");
        m_currentScreen = SCREEN_MENU;
        return;
    }
    int pick = -1;
    if (IsKeyPressed(KEY_UP) || IsKeyPressed(KEY_LEFT)) pick = std::max(0, m_docIndex - 1);
    if (IsKeyPressed(KEY_DOWN) || IsKeyPressed(KEY_RIGHT) || IsKeyPressed(KEY_TAB))
        pick = (m_docIndex + 1) % DOC_COUNT;
    if (clickReleasedHere())
        for (int i = 0; i < DOC_COUNT; ++i)
            if (CheckCollisionPointRec(mouse, {L.list.x, L.list.y + i * (L.rowH + 6), L.list.width, L.rowH})) pick = i;
    if (pick >= 0 && pick != m_docIndex) {
        m_docIndex = pick;
        m_docScroll = 0;
        Audio::get().playSfx("click_light");
    }
    const float page = L.pane.height - 80;
    m_docScroll -= GetMouseWheelMove() * 60.0f;
    if (IsKeyPressed(KEY_PAGE_DOWN) || IsKeyPressed(KEY_SPACE)) m_docScroll += page;
    if (IsKeyPressed(KEY_PAGE_UP)) m_docScroll -= page;
    if (IsKeyPressed(KEY_HOME)) m_docScroll = 0;
    if (IsKeyPressed(KEY_END)) m_docScroll = m_docMaxScroll;
    if (IsKeyDown(KEY_J)) m_docScroll += 12;
    if (IsKeyDown(KEY_K)) m_docScroll -= 12;
    m_docScroll = std::clamp(m_docScroll, 0.0f, m_docMaxScroll);
}
