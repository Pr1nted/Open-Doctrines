// ═══ BREAKING NEWS ═══════════════════════════════════════════════════════════
//
// Now and then, at the start of a turn, a newspaper. Most turns nothing: a
// popup every turn is noise, and noise is what a player learns to click past
// without reading. So a story runs on about one turn in eight when the world
// was quiet and one in three when something happened, never two within four
// turns of each other, and never in the first two.
//
// WHAT IT REPORTS. The difference between the world now and the last time the
// desk looked (NewsLedger): wars begun and ended, countries fallen, governments
// in exile and their return, breakaway states, bankruptcies, a country that
// swallowed a lot of ground at once. On a quiet turn, filler -- a goat elected
// mayor somewhere. Every word is a template written in this file and
// translated like the rest of the interface. Nothing here is generated.
//
// WITH THE AI INTEGRATION ON (Game_Llm.cpp, requestNewsFromLlm) an edition is
// occasionally handed to the language model instead: at most one in three
// stories, and never two within twelve turns, so it stays a surprise rather
// than a feature of every edition. It is given the same facts the template
// would have used and asked for a headline and two sentences. Its story is
// marked as written by AI, like every other piece of text a model writes in
// this game (see AI-PLEDGE.md and mail::botTag). If the model fails or is
// slow, the template story runs instead; nothing waits on it.
//
// IT MOVES NOTHING. Its own random stream, never simRand, so a world with the
// news on is the same world as one with it off. Off entirely in training,
// evaluation, the screenshot tour, a bench and the server -- anywhere nobody is
// reading. Settings > Display > Breaking News turns it off, and so does the
// "Stop the presses" button on the paper itself.
#include "Game.h"
#include "GameInternals.h"
#include "Audio.h"
#include "i18n/Text.h"
#include "Mail.h"

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

namespace {

// One headline and its story. Both are T() keys; %s is a country name.
struct Template { const char* headline; const char* body; };

// Translated at the moment a story is written, never at static init (T() would
// freeze English in before a language loads), so these stay plain pointers and
// each is ALSO written once as a literal T() below for the extractor.
const Template WAR[] = {
    {"%s and %s are at war",
     "Diplomats on both sides say the talks went \"about as well as expected\". Bakeries near the border have sold out of everything."},
    {"It's war: %s against %s",
     "Both governments insist the other one started it. Historians have been asked to settle the matter in about two hundred years."},
    {"%s and %s stop being polite",
     "Ambassadors were seen packing in a hurry. One left his umbrella behind, and it has been seized as a spoil of war."},
};
const Template PEACE[] = {
    {"%s and %s lay down their arms",
     "Generals on both sides claimed victory at separate press conferences, held in the same room."},
    {"Peace breaks out between %s and %s",
     "Analysts are baffled. Arms dealers have been offered counselling."},
    {"The guns fall silent between %s and %s",
     "Soldiers are returning home, where their mothers tell them they have got thin."},
};
const Template FALLEN[] = {
    {"%s is no more",
     "Map-makers everywhere reach for their erasers. Stamp collectors report a sudden rise in the value of their albums."},
    {"Map-makers mourn %s",
     "Every atlas printed this year is now officially a collector's item."},
};
const Template EXILED[] = {
    {"%s falls, but its government flees abroad",
     "Ministers were last seen boarding a train with the national archives and most of the good cutlery."},
    {"%s sets up a government in exile",
     "The new offices are said to be cosy. The cabinet meets in what was, until Tuesday, a hat shop."},
};
const Template RETURNED[] = {
    {"%s is back!",
     "The government in exile has come home and says it will \"absolutely not\" be talking about the hat shop."},
    {"The exiles return to %s",
     "Crowds lined the streets. Several people admitted they had not noticed anyone was gone."},
};
const Template REBELS[] = {
    {"Breakaway state %s declares independence",
     "Its founders have a flag, an anthem and a strongly worded letter. A currency is \"in the works\"."},
    {"Rebels proclaim %s",
     "The new state's first act was to design a flag. Its second was to argue about the flag."},
};
const Template BROKE[] = {
    {"%s is broke",
     "The treasury was found to contain three coins, a button and an IOU from the finance minister."},
    {"The treasury of %s runs dry",
     "Civil servants are being paid in compliments. Morale is described as \"cautiously flattered\"."},
};
const Template GREW[] = {
    {"%s keeps growing",
     "Schoolchildren have been told to expect longer geography lessons. Neighbours have started measuring their borders twice a day."},
    {"%s gobbles up another slice of the map",
     "Officials deny having an appetite. They were interviewed over lunch."},
};
const Template FILLER[] = {
    {"%s declares a national nap day",
     "Productivity fell by forty per cent. Happiness rose by about the same. Ministers are calling it a draw."},
    {"Goat elected mayor in rural %s",
     "The goat campaigned on eating its opponents' posters. Turnout broke every record."},
    {"Scientists in %s confirm the sky is still up",
     "The finding ends a decade of nervous funding requests."},
    {"Pigeon delivers %s's secret plans to the wrong embassy",
     "The embassy has politely returned them, unread. \"Mostly unread,\" a spokesman added."},
    {"%s cabinet locked in two-week debate over the national biscuit",
     "A compromise biscuit has been proposed. Nobody likes it, which officials call the mark of good policy."},
    {"Census in %s counts more cows than citizens",
     "Officials insist the cows have not been given the vote. Yet."},
    {"General in %s loses his map, captures his own capital",
     "The capital surrendered at once. Both sides describe relations as \"awkward but warm\"."},
    {"National anthem of %s found to be eleven minutes long",
     "Matches now kick off before the anthem ends, and finish after."},
    {"%s unveils its new tank. It is mostly a tractor",
     "The ministry insists the difference is \"largely one of attitude\"."},
    {"Weather in %s: rain, then more rain",
     "Farmers are delighted. Everybody else has stopped answering the door."},
    {"Parliament of %s passes a law making all laws shorter",
     "The law is four hundred pages long."},
    {"Spies of %s found to be reading each other's mail",
     "An inquiry has been opened. Its findings are already known to everyone involved."},
};

// The extractor reads T("...") literals, one per line; this is never called.
[[maybe_unused]] void newsI18nAnchor() {
    (void)T("%s and %s are at war");
    (void)T("Diplomats on both sides say the talks went \"about as well as expected\". Bakeries near the border have sold out of everything.");
    (void)T("It's war: %s against %s");
    (void)T("Both governments insist the other one started it. Historians have been asked to settle the matter in about two hundred years.");
    (void)T("%s and %s stop being polite");
    (void)T("Ambassadors were seen packing in a hurry. One left his umbrella behind, and it has been seized as a spoil of war.");
    (void)T("%s and %s lay down their arms");
    (void)T("Generals on both sides claimed victory at separate press conferences, held in the same room.");
    (void)T("Peace breaks out between %s and %s");
    (void)T("Analysts are baffled. Arms dealers have been offered counselling.");
    (void)T("The guns fall silent between %s and %s");
    (void)T("Soldiers are returning home, where their mothers tell them they have got thin.");
    (void)T("%s is no more");
    (void)T("Map-makers everywhere reach for their erasers. Stamp collectors report a sudden rise in the value of their albums.");
    (void)T("Map-makers mourn %s");
    (void)T("Every atlas printed this year is now officially a collector's item.");
    (void)T("%s falls, but its government flees abroad");
    (void)T("Ministers were last seen boarding a train with the national archives and most of the good cutlery.");
    (void)T("%s sets up a government in exile");
    (void)T("The new offices are said to be cosy. The cabinet meets in what was, until Tuesday, a hat shop.");
    (void)T("%s is back!");
    (void)T("The government in exile has come home and says it will \"absolutely not\" be talking about the hat shop.");
    (void)T("The exiles return to %s");
    (void)T("Crowds lined the streets. Several people admitted they had not noticed anyone was gone.");
    (void)T("Breakaway state %s declares independence");
    (void)T("Its founders have a flag, an anthem and a strongly worded letter. A currency is \"in the works\".");
    (void)T("Rebels proclaim %s");
    (void)T("The new state's first act was to design a flag. Its second was to argue about the flag.");
    (void)T("%s is broke");
    (void)T("The treasury was found to contain three coins, a button and an IOU from the finance minister.");
    (void)T("The treasury of %s runs dry");
    (void)T("Civil servants are being paid in compliments. Morale is described as \"cautiously flattered\".");
    (void)T("%s keeps growing");
    (void)T("Schoolchildren have been told to expect longer geography lessons. Neighbours have started measuring their borders twice a day.");
    (void)T("%s gobbles up another slice of the map");
    (void)T("Officials deny having an appetite. They were interviewed over lunch.");
    (void)T("%s declares a national nap day");
    (void)T("Productivity fell by forty per cent. Happiness rose by about the same. Ministers are calling it a draw.");
    (void)T("Goat elected mayor in rural %s");
    (void)T("The goat campaigned on eating its opponents' posters. Turnout broke every record.");
    (void)T("Scientists in %s confirm the sky is still up");
    (void)T("The finding ends a decade of nervous funding requests.");
    (void)T("Pigeon delivers %s's secret plans to the wrong embassy");
    (void)T("The embassy has politely returned them, unread. \"Mostly unread,\" a spokesman added.");
    (void)T("%s cabinet locked in two-week debate over the national biscuit");
    (void)T("A compromise biscuit has been proposed. Nobody likes it, which officials call the mark of good policy.");
    (void)T("Census in %s counts more cows than citizens");
    (void)T("Officials insist the cows have not been given the vote. Yet.");
    (void)T("General in %s loses his map, captures his own capital");
    (void)T("The capital surrendered at once. Both sides describe relations as \"awkward but warm\".");
    (void)T("National anthem of %s found to be eleven minutes long");
    (void)T("Matches now kick off before the anthem ends, and finish after.");
    (void)T("%s unveils its new tank. It is mostly a tractor");
    (void)T("The ministry insists the difference is \"largely one of attitude\".");
    (void)T("Weather in %s: rain, then more rain");
    (void)T("Farmers are delighted. Everybody else has stopped answering the door.");
    (void)T("Parliament of %s passes a law making all laws shorter");
    (void)T("The law is four hundred pages long.");
    (void)T("Spies of %s found to be reading each other's mail");
    (void)T("An inquiry has been opened. Its findings are already known to everyone involved.");
    (void)T("The Daily Doctrine");
    (void)T("The Evening Annex");
    (void)T("The Morning Front");
    (void)T("The Weekly Partition");
    (void)T("The Doctrine Herald");
}

const char* const MASTHEADS[] = {"The Daily Doctrine", "The Evening Annex", "The Morning Front",
                                 "The Weekly Partition", "The Doctrine Herald"};

template <size_t N>
const Template& pick(const Template (&list)[N], std::mt19937& rng) {
    return list[std::uniform_int_distribution<size_t>(0, N - 1)(rng)];
}

bool playable(int cid) { return cid > 0 && cid != Game::UNC_CID && cid != Game::BLC_CID && cid != Game::SPC_CID; }

}  // namespace

// ── The desk ────────────────────────────────────────────────────────────────

bool Game::newsWanted() const {
    // Only where somebody is reading: not in training, evaluation, a bench, the
    // screenshot tour or any of the scripted walks, and not on a multiplayer
    // client (the host resolves the turn there; see newsAfterTurn's caller).
    return m_config.breakingNews && !m_aiTraining && !m_headless && !m_shotTour &&
           m_benchPlayUntilTurn == 0 && !m_netSession && !m_ojhFps && !m_walk && !m_llmLetter;
}

void Game::newsSnapshot(NewsLedger& out) const {
    out = NewsLedger{};
    out.valid = true;
    for (const auto& [pid, p] : m_provinces.getAllProvinces())
        if (playable(p.countryId)) out.provinces[p.countryId]++;
    for (const auto& [cid, n] : out.provinces) out.alive.insert(cid);
    for (const auto& [a, row] : m_relations)
        for (const auto& [b, rel] : row) {
            if (!rel.war) continue;
            const int ca = cidForIso(a), cb = cidForIso(b);
            if (!playable(ca) || !playable(cb) || ca == cb) continue;
            out.wars.insert({std::min(ca, cb), std::max(ca, cb)});
        }
    out.bankrupt.insert(m_bankruptCountries.begin(), m_bankruptCountries.end());
    for (const auto& [cid, e] : m_exiles) out.exiles.insert(cid);
}

std::string Game::newsName(int cid) const {
    const Country* c = m_countries.getCountry(cid);
    return c ? od::i18n::properName(c->name) : std::string();
}

void Game::newsAfterTurn() {
    if (!newsWanted()) { m_newsLedger.valid = false; return; }
    NewsLedger now;
    newsSnapshot(now);
    const NewsLedger before = m_newsLedger;
    m_newsLedger = now;
    if (!before.valid || m_turnNumber < 3) return;   // nothing to compare yet

    // ── What happened since the last look ──
    struct Lead { int weight; std::string headline, body, facts; };
    std::vector<Lead> leads;
    const int me = m_playerCountryId;
    auto bonus = [&](int a, int b = 0) { return (a == me || b == me) ? 3 : 1; };
    auto two = [&](const Template& t, int a, int b) {
        const std::string na = newsName(a), nb = newsName(b);
        return Lead{0, TextFormat(T(t.headline), na.c_str(), nb.c_str()), T(t.body), ""};
    };
    auto one = [&](const Template& t, int a) {
        const std::string na = newsName(a);
        return Lead{0, TextFormat(T(t.headline), na.c_str()), T(t.body), ""};
    };
    for (const auto& w : now.wars)
        if (!before.wars.count(w)) {
            Lead l = two(pick(WAR, m_newsRng), w.first, w.second);
            l.weight = 6 * bonus(w.first, w.second);
            l.facts = newsName(w.first) + " and " + newsName(w.second) + " have gone to war.";
            leads.push_back(l);
        }
    for (const auto& w : before.wars)
        if (!now.wars.count(w) && now.alive.count(w.first) && now.alive.count(w.second)) {
            Lead l = two(pick(PEACE, m_newsRng), w.first, w.second);
            l.weight = 4 * bonus(w.first, w.second);
            l.facts = "The war between " + newsName(w.first) + " and " + newsName(w.second) + " has ended.";
            leads.push_back(l);
        }
    for (int cid : before.alive)
        if (!now.alive.count(cid) && cid < REBEL_CID_MIN) {
            const bool exiled = now.exiles.count(cid) > 0;
            Lead l = one(exiled ? pick(EXILED, m_newsRng) : pick(FALLEN, m_newsRng), cid);
            l.weight = 7 * bonus(cid);
            l.facts = newsName(cid) + (exiled ? " has been conquered; its government fled into exile."
                                              : " has been conquered and wiped off the map.");
            leads.push_back(l);
        }
    for (int cid : before.exiles)
        if (!now.exiles.count(cid) && now.alive.count(cid)) {
            Lead l = one(pick(RETURNED, m_newsRng), cid);
            l.weight = 7 * bonus(cid);
            l.facts = "The government in exile of " + newsName(cid) + " has returned home.";
            leads.push_back(l);
        }
    for (int cid : now.alive)
        if (cid >= REBEL_CID_MIN && !before.alive.count(cid)) {
            Lead l = one(pick(REBELS, m_newsRng), cid);
            l.weight = 5;
            l.facts = "Rebels have founded a breakaway state called " + newsName(cid) + ".";
            leads.push_back(l);
        }
    for (int cid : now.bankrupt)
        if (!before.bankrupt.count(cid) && now.alive.count(cid)) {
            Lead l = one(pick(BROKE, m_newsRng), cid);
            l.weight = 4 * bonus(cid);
            l.facts = newsName(cid) + " has gone bankrupt.";
            leads.push_back(l);
        }
    {
        int grower = 0, gained = 0;
        for (const auto& [cid, n] : now.provinces) {
            auto it = before.provinces.find(cid);
            const int g = n - (it == before.provinces.end() ? 0 : it->second);
            if (g > gained || (g == gained && cid < grower)) { grower = cid; gained = g; }
        }
        if (grower > 0 && gained >= 4) {
            Lead l = one(pick(GREW, m_newsRng), grower);
            l.weight = 3 * bonus(grower);
            l.facts = newsName(grower) + " has taken " + std::to_string(gained) + " provinces this month.";
            leads.push_back(l);
        }
    }

    // ── Whether there is a paper this turn ──
    std::uniform_real_distribution<float> u(0.0f, 1.0f);
    const float chance = leads.empty() ? 0.12f : 0.35f;
    if (m_turnNumber - m_newsLastTurn < 4 || u(m_newsRng) >= chance) return;

    if (leads.empty()) {
        // A quiet month: filler, about the player's own country half the time.
        std::vector<int> pool;
        for (int cid : now.alive) if (cid < REBEL_CID_MIN) pool.push_back(cid);
        if (pool.empty()) return;
        int who = pool[std::uniform_int_distribution<size_t>(0, pool.size() - 1)(m_newsRng)];
        if (now.alive.count(me) && u(m_newsRng) < 0.5f) who = me;
        Lead l = one(pick(FILLER, m_newsRng), who);
        l.weight = 1;
        l.facts = "Nothing much happened this month. Invent a harmless, absurd local story about " +
                  newsName(who) + ".";
        leads.push_back(l);
    }
    int total = 0;
    for (const auto& l : leads) total += l.weight;
    int roll = std::uniform_int_distribution<int>(0, std::max(0, total - 1))(m_newsRng);
    const Lead* chosen = &leads.front();
    for (const auto& l : leads) {
        if (roll < l.weight) { chosen = &l; break; }
        roll -= l.weight;
    }

    NewsStory story;
    story.masthead = T(MASTHEADS[std::uniform_int_distribution<size_t>(0, std::size(MASTHEADS) - 1)(m_newsRng)]);
    story.headline = chosen->headline;
    story.body = chosen->body;
    m_newsLastTurn = m_turnNumber;

    // Now and then, the integration writes it instead -- see the top of the file.
    if (llmConfigured() && m_turnNumber - m_newsLlmLastTurn >= 12 && u(m_newsRng) < 0.34f) {
        m_newsLlmLastTurn = m_turnNumber;
        requestNewsFromLlm(chosen->facts, story);
        return;
    }
    pushNewsStory(story);
}

void Game::pushNewsStory(const NewsStory& story) {
    if (!m_config.breakingNews) return;
    PopupEntry p;
    p.type = PopupType::NEWS;
    p.title = story.headline;
    p.message = story.body;
    p.masthead = story.masthead;
    p.aiWritten = story.ai;
    p.countryId = 0;
    p.id = ++m_popupNextId;
    m_popupQueue.push_back(p);   // its sound plays when it reaches the screen (announceFrontPopup)
}

// ── The paper ───────────────────────────────────────────────────────────────

namespace {
struct NewsLayout { Rectangle paper, carryOn, stop; };
NewsLayout newsLayout(int screenW, int screenH) {
    const float w = std::min(620.0f, screenW - 40.0f), h = 360.0f;
    NewsLayout L;
    L.paper = {(screenW - w) / 2.0f, (screenH - h) / 2.0f, w, h};
    const float bw = 190, bh = 38, by = L.paper.y + h - bh - 18;
    L.carryOn = {L.paper.x + w / 2 - bw - 8, by, bw, bh};
    L.stop = {L.paper.x + w / 2 + 8, by, bw, bh};
    return L;
}
// Greedy word wrap to `width` pixels at `fs`, newlines kept. A word wider
// than the line is broken between characters: Chinese and Japanese have no
// spaces to break at, so to the space-only wrap a whole sentence is one word.
std::vector<std::string> wrapWords(const std::string& text, int width, int fs) {
    std::vector<std::string> out;
    std::string line, word;
    auto u8len = [](unsigned char c) { return c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1; };
    auto flushWord = [&]() {
        if (word.empty()) return;
        const std::string trial = line.empty() ? word : line + " " + word;
        if (MeasureText(trial.c_str(), fs) <= width) { line = trial; word.clear(); return; }
        if (!line.empty()) { out.push_back(line); line.clear(); }
        // The word alone: whole if it fits, else as many characters a line as fit.
        size_t i = 0;
        while (i < word.size()) {
            std::string piece;
            size_t j = i;
            while (j < word.size()) {
                const size_t n = std::min<size_t>(u8len((unsigned char)word[j]), word.size() - j);
                const std::string next = piece + word.substr(j, n);
                if (!piece.empty() && MeasureText(next.c_str(), fs) > width) break;
                piece = next;
                j += n;
            }
            if (j >= word.size()) line = piece; else out.push_back(piece);
            i = j;
        }
        word.clear();
    };
    for (char c : text) {
        if (c == ' ') flushWord();
        else if (c == '\n') { flushWord(); out.push_back(line); line.clear(); }
        else word += c;
    }
    flushWord();
    if (!line.empty()) out.push_back(line);
    return out;
}
}  // namespace

void Game::drawNewsPopup(const PopupEntry& p) {
    const NewsLayout L = newsLayout(m_screenW, m_screenH);
    DrawRectangle(0, 0, m_screenW, m_screenH, Color{0, 0, 0, 120});
    // Newsprint: off-white, ink-black, one red banner. The same paper in every
    // menu theme -- it is a prop in the world, not a panel of the interface.
    const Color paper{238, 232, 216, 255}, ink{28, 26, 24, 255}, faded{96, 90, 80, 255};
    const Color red{178, 30, 36, 255};
    DrawRectangleRec({L.paper.x + 6, L.paper.y + 8, L.paper.width, L.paper.height}, Color{0, 0, 0, 90});
    DrawRectangleRec(L.paper, paper);
    const float x = L.paper.x + 24, w = L.paper.width - 48;
    float y = L.paper.y + 16;

    // Masthead, rules above and below, the date on the right.
    int fs = 30;
    const std::string mast = odText::fitToWidth(p.masthead, (int)w, fs, 18);
    DrawText(mast.c_str(), (int)(L.paper.x + (L.paper.width - MeasureText(mast.c_str(), fs)) / 2), (int)y, fs, ink);
    y += fs + 8;
    DrawRectangleRec({x, y, w, 2}, ink);
    const std::string date = shownMapDate();
    if (!date.empty()) DrawText(date.c_str(), (int)(x + w - MeasureText(date.c_str(), 13)), (int)y + 6, 13, faded);
    DrawText(TextFormat(T("Turn %d"), m_turnNumber), (int)x, (int)y + 6, 13, faded);
    y += 24;
    DrawRectangleRec({x, y, w, 1}, ink);
    y += 10;

    // The banner.
    const char* banner = T("BREAKING NEWS");
    const int bw = MeasureText(banner, 16) + 20;
    DrawRectangleRec({x, y, (float)bw, 24}, red);
    DrawText(banner, (int)x + 10, (int)y + 4, 16, Color{255, 246, 235, 255});
    y += 34;

    // Headline, as large as fits on two lines.
    int hs = 28;
    std::vector<std::string> head = wrapWords(p.title, (int)w, hs);
    while (head.size() > 2 && hs > 18) head = wrapWords(p.title, (int)w, --hs);
    for (const auto& l : head) { DrawText(l.c_str(), (int)x, (int)y, hs, ink); y += hs + 4; }
    y += 6;
    // The story, smaller rather than cut short: some languages need half as
    // many words again as English to say the same joke.
    const float room = L.carryOn.y - 34 - y;
    int bs = 16;
    std::vector<std::string> body = wrapWords(p.message, (int)w, bs);
    while (bs > 12 && body.size() * (bs + 5) > room) body = wrapWords(p.message, (int)w, --bs);
    for (const auto& l : body) {
        if (y + bs > L.carryOn.y - 34) break;
        DrawText(l.c_str(), (int)x, (int)y, bs, faded);
        y += bs + 5;
    }

    // Who wrote it. A model's story says so, always (AI-PLEDGE.md).
    const std::string by = p.aiWritten
        ? std::string(T("Written by an AI correspondent")) + "  [" + mail::botTag() + "]"
        : std::string(T("By our own correspondent"));
    DrawText(by.c_str(), (int)x, (int)(L.carryOn.y - 26), 13, p.aiWritten ? red : faded);

    const Vector2 m = getMouse();
    auto button = [&](Rectangle r, const char* label, bool primary) {
        const bool hov = CheckCollisionPointRec(m, r);
        DrawRectangleRec(r, primary ? (hov ? Color{60, 56, 52, 255} : ink) : (hov ? Color{226, 218, 198, 255} : paper));
        DrawRectangleLinesEx(r, 1.5f, ink);
        int lfs = 17;
        const std::string t = odText::fitToWidth(label, (int)r.width - 14, lfs, 11);
        DrawText(t.c_str(), (int)(r.x + (r.width - MeasureText(t.c_str(), lfs)) / 2),
                 (int)(r.y + (r.height - lfs) / 2), lfs, primary ? paper : ink);
    };
    button(L.carryOn, T("Carry on"), true);
    button(L.stop, T("Stop the presses"), false);
}

bool Game::updateNewsPopup() {
    const NewsLayout L = newsLayout(m_screenW, m_screenH);
    const Vector2 m = getMouse();
    const bool click = IsMouseButtonReleased(MOUSE_BUTTON_LEFT);
    const bool carryOn = (click && CheckCollisionPointRec(m, L.carryOn)) ||
                         IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_ESCAPE) || IsKeyPressed(KEY_SPACE);
    const bool stop = click && CheckCollisionPointRec(m, L.stop);
    if (!carryOn && !stop) return false;
    Audio::get().playSfx("click_light");
    m_popupQueue.erase(m_popupQueue.begin());
    if (stop) {
        m_config.breakingNews = false;
        m_config.save(m_configPath);
        addNotification(T("Breaking news is off. Turn it back on in Settings, Display."),
                        Color{220, 210, 180, 255}, 7.0f);
    }
    return true;
}
