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
#include "Sheet.h"

#include <algorithm>
#include <cstdio>
#include <map>
#include <set>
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

// One province changing hands. Headline: %s province, %s the new owner.
const Template TAKEN[] = {
    {"%s falls to %s",
     "Residents were told to change the flags by Friday. The flag shop has never been busier."},
    {"%s changes hands: %s moves in",
     "The new governor has promised continuity. He has already renamed the main square after himself."},
    {"%s is %s's now",
     "Local maps are being corrected with a pencil, just in case."},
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
    (void)T("%s falls to %s");
    (void)T("Residents were told to change the flags by Friday. The flag shop has never been busier.");
    (void)T("%s changes hands: %s moves in");
    (void)T("The new governor has promised continuity. He has already renamed the main square after himself.");
    (void)T("%s is %s's now");
    (void)T("Local maps are being corrected with a pencil, just in case.");
    (void)T("The two armies face each other across the border at %s.");
    (void)T("They share no border, so the fighting will have to go by sea.");
    (void)T("The front line ran past %s.");
    (void)T("Not a shot was fired across a border they never shared.");
    (void)T("Its last province, %s, fell to %s.");
    (void)T("Its flag flies again over %s.");
    (void)T("The rebels hold %d provinces around %s, taken from %s.");
    (void)T("The rebels hold %d provinces around %s.");
    (void)T("It holds %d provinces and cannot pay for any of them.");
    (void)T("It took %d provinces this month, %s and %s among them, most of them from %s.");
    (void)T("It took %d provinces this month, %s and %s among them.");
    (void)T("It took %d provinces this month.");
    (void)T("%s took %s from %s. %s now holds %d provinces; %s is down to %d.");
    (void)T("%s holds %d provinces and is at war with %d countries.");
    (void)T("%s holds %d provinces and is at peace with everyone.");
    (void)T("Show on map");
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
    if (m_newsForce) return true;
    return m_config.breakingNews && !m_aiTraining && !m_headless && !m_shotTour &&
           m_benchPlayUntilTurn == 0 && !m_netSession && !m_ojhFps && !m_walk && !m_llmLetter;
}

void Game::newsSnapshot(NewsLedger& out) const {
    out = NewsLedger{};
    out.valid = true;
    for (const auto& [pid, p] : m_provinces.getAllProvinces()) {
        out.owner[pid] = p.countryId;
        if (playable(p.countryId)) out.provinces[p.countryId]++;
    }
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

    // ── The map, read for the paper ──
    const auto& all = m_provinces.getAllProvinces();
    auto provName = [&](int pid) -> std::string {
        auto it = all.find(pid);
        if (it == all.end()) return std::string();
        // Unnamed on a generated map: called what the territory sheet calls it.
        const std::string n = it->second.name.empty() ? std::string() : od::i18n::properName(it->second.name);
        return n.empty() ? std::string(TextFormat(T("province %d"), pid)) : n;
    };
    auto popOf = [&](int pid) -> long long {
        auto it = m_provincePopulations.find(pid);
        return it == m_provincePopulations.end() ? 0 : it->second;
    };
    // Where a country lives: its most populous province.
    auto heartOf = [&](int cid) {
        int best = 0; long long bp = -1;
        for (const auto& [pid, owner] : now.owner)
            if (owner == cid && popOf(pid) > bp) { bp = popOf(pid); best = pid; }
        return best;
    };
    // Where two countries meet: a province of `a` beside one of `b`, the most
    // populous such, since that is the one a reader has heard of.
    auto frontOf = [&](int a, int b) {
        int best = 0; long long bp = -1;
        for (const auto& [pid, owner] : now.owner) {
            if (owner != a) continue;
            auto nb = m_provinceNeighbors.find(pid);
            if (nb == m_provinceNeighbors.end()) continue;
            for (int q : nb->second) {
                auto o = now.owner.find(q);
                if (o != now.owner.end() && o->second == b && popOf(pid) > bp) { bp = popOf(pid); best = pid; break; }
            }
        }
        return best;
    };
    // Every province that changed hands since the last look.
    struct Change { int pid, from, to; };
    std::vector<Change> changes;
    for (const auto& [pid, owner] : now.owner) {
        auto it = before.owner.find(pid);
        if (it != before.owner.end() && it->second != owner && playable(owner)) changes.push_back({pid, it->second, owner});
    }
    auto biggest = [&](auto keep) {   // the most populous change that passes `keep`
        const Change* c = nullptr;
        for (const auto& ch : changes) if (keep(ch) && (!c || popOf(ch.pid) > popOf(c->pid))) c = &ch;
        return c;
    };
    std::set<int> reported;   // provinces some lead already names

    // ── What happened since the last look ──
    struct Lead { int weight = 0; std::string headline, body, fact, facts; int pid = 0; };
    std::vector<Lead> leads;
    const int me = m_playerCountryId;
    auto bonus = [&](int a, int b = 0) { return (a == me || b == me) ? 3 : 1; };
    auto two = [&](const Template& t, int a, int b) {
        const std::string na = newsName(a), nb = newsName(b);
        Lead l; l.headline = TextFormat(T(t.headline), na.c_str(), nb.c_str()); l.body = T(t.body); return l;
    };
    auto one = [&](const Template& t, int a) {
        const std::string na = newsName(a);
        Lead l; l.headline = TextFormat(T(t.headline), na.c_str()); l.body = T(t.body); return l;
    };
    for (const auto& w : now.wars)
        if (!before.wars.count(w)) {
            Lead l = two(pick(WAR, m_newsRng), w.first, w.second);
            l.weight = 6 * bonus(w.first, w.second);
            int at = frontOf(w.first, w.second);
            if (!at) at = frontOf(w.second, w.first);
            if (at) {
                l.pid = at;
                l.fact = TextFormat(T("The two armies face each other across the border at %s."), provName(at).c_str());
            } else {
                l.pid = heartOf(w.first);
                l.fact = T("They share no border, so the fighting will have to go by sea.");
            }
            l.facts = newsName(w.first) + " and " + newsName(w.second) + " have gone to war. " + l.fact;
            leads.push_back(l);
        }
    for (const auto& w : before.wars)
        if (!now.wars.count(w) && now.alive.count(w.first) && now.alive.count(w.second)) {
            Lead l = two(pick(PEACE, m_newsRng), w.first, w.second);
            l.weight = 4 * bonus(w.first, w.second);
            int at = frontOf(w.first, w.second);
            if (!at) at = frontOf(w.second, w.first);
            l.pid = at ? at : heartOf(w.first);
            l.fact = at ? TextFormat(T("The front line ran past %s."), provName(at).c_str())
                        : std::string(T("Not a shot was fired across a border they never shared."));
            l.facts = "The war between " + newsName(w.first) + " and " + newsName(w.second) + " has ended. " + l.fact;
            leads.push_back(l);
        }
    for (int cid : before.alive)
        if (!now.alive.count(cid) && cid < REBEL_CID_MIN) {
            const bool exiled = now.exiles.count(cid) > 0;
            Lead l = one(exiled ? pick(EXILED, m_newsRng) : pick(FALLEN, m_newsRng), cid);
            l.weight = 7 * bonus(cid);
            if (const Change* c = biggest([&](const Change& ch) { return ch.from == cid; })) {
                l.pid = c->pid;
                reported.insert(c->pid);
                l.fact = TextFormat(T("Its last province, %s, fell to %s."), provName(c->pid).c_str(), newsName(c->to).c_str());
            }
            l.facts = newsName(cid) + (exiled ? " has been conquered; its government fled into exile. "
                                              : " has been conquered and wiped off the map. ") + l.fact;
            leads.push_back(l);
        }
    for (int cid : before.exiles)
        if (!now.exiles.count(cid) && now.alive.count(cid)) {
            Lead l = one(pick(RETURNED, m_newsRng), cid);
            l.weight = 7 * bonus(cid);
            const Change* c = biggest([&](const Change& ch) { return ch.to == cid; });
            l.pid = c ? c->pid : heartOf(cid);
            if (l.pid) l.fact = TextFormat(T("Its flag flies again over %s."), provName(l.pid).c_str());
            l.facts = "The government in exile of " + newsName(cid) + " has returned home. " + l.fact;
            leads.push_back(l);
        }
    for (int cid : now.alive)
        if (cid >= REBEL_CID_MIN && !before.alive.count(cid)) {
            Lead l = one(pick(REBELS, m_newsRng), cid);
            l.weight = 5;
            const Change* c = biggest([&](const Change& ch) { return ch.to == cid; });
            l.pid = c ? c->pid : heartOf(cid);
            const int held = now.provinces.count(cid) ? now.provinces.at(cid) : 0;
            if (c && playable(c->from))
                l.fact = TextFormat(T("The rebels hold %d provinces around %s, taken from %s."), held,
                                    provName(c->pid).c_str(), newsName(c->from).c_str());
            else if (l.pid)
                l.fact = TextFormat(T("The rebels hold %d provinces around %s."), held, provName(l.pid).c_str());
            l.facts = "Rebels have founded a breakaway state called " + newsName(cid) + ". " + l.fact;
            leads.push_back(l);
        }
    for (int cid : now.bankrupt)
        if (!before.bankrupt.count(cid) && now.alive.count(cid)) {
            Lead l = one(pick(BROKE, m_newsRng), cid);
            l.weight = 4 * bonus(cid);
            l.pid = heartOf(cid);
            l.fact = TextFormat(T("It holds %d provinces and cannot pay for any of them."), now.provinces.at(cid));
            l.facts = newsName(cid) + " has gone bankrupt. " + l.fact;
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
            // The two best-known provinces it took, and whom it took most from.
            std::vector<const Change*> took;
            std::map<int, int> from;
            for (const auto& ch : changes) if (ch.to == grower) { took.push_back(&ch); from[ch.from]++; }
            std::sort(took.begin(), took.end(), [&](const Change* a, const Change* b) { return popOf(a->pid) > popOf(b->pid); });
            int victim = 0, most = 0;
            for (const auto& [cid, n] : from) if (n > most) { most = n; victim = cid; }
            if (took.size() >= 2) {
                l.pid = took[0]->pid;
                reported.insert(took[0]->pid);
                reported.insert(took[1]->pid);
                l.fact = playable(victim)
                    ? TextFormat(T("It took %d provinces this month, %s and %s among them, most of them from %s."), gained,
                                 provName(took[0]->pid).c_str(), provName(took[1]->pid).c_str(), newsName(victim).c_str())
                    : TextFormat(T("It took %d provinces this month, %s and %s among them."), gained,
                                 provName(took[0]->pid).c_str(), provName(took[1]->pid).c_str());
            } else {
                l.pid = heartOf(grower);
                l.fact = TextFormat(T("It took %d provinces this month."), gained);
            }
            l.facts = newsName(grower) + " has expanded. " + l.fact;
            leads.push_back(l);
        }
    }
    // One province taken from one country by another: the everyday news of a
    // war, and the most common thing to have happened on a turn at all.
    if (const Change* c = biggest([&](const Change& ch) {
            return playable(ch.from) && !reported.count(ch.pid) && now.alive.count(ch.from); })) {
        Lead l;
        const Template& t = pick(TAKEN, m_newsRng);
        const std::string winner = newsName(c->to), loser = newsName(c->from), place = provName(c->pid);
        l.headline = TextFormat(T(t.headline), place.c_str(), winner.c_str());
        l.body = T(t.body);
        l.weight = 2 * bonus(c->to, c->from);
        l.pid = c->pid;
        l.fact = TextFormat(T("%s took %s from %s. %s now holds %d provinces; %s is down to %d."), winner.c_str(),
                            place.c_str(), loser.c_str(), winner.c_str(), now.provinces.at(c->to), loser.c_str(),
                            now.provinces.at(c->from));
        l.facts = l.fact;
        leads.push_back(l);
    }

    // ── Whether there is a paper this turn ──
    std::uniform_real_distribution<float> u(0.0f, 1.0f);
    const float chance = leads.empty() ? 0.12f : 0.35f;
    if (!m_newsForce && (m_turnNumber - m_newsLastTurn < 4 || u(m_newsRng) >= chance)) return;

    if (leads.empty()) {
        // A quiet month: filler, about the player's own country half the time,
        // set in a real place and closed with a true line about that country.
        std::vector<int> pool;
        for (int cid : now.alive) if (cid < REBEL_CID_MIN) pool.push_back(cid);
        if (pool.empty()) return;
        int who = pool[std::uniform_int_distribution<size_t>(0, pool.size() - 1)(m_newsRng)];
        if (now.alive.count(me) && u(m_newsRng) < 0.5f) who = me;
        Lead l = one(pick(FILLER, m_newsRng), who);
        l.weight = 1;
        l.pid = heartOf(who);
        int wars = 0;
        for (const auto& w : now.wars) if (w.first == who || w.second == who) ++wars;
        const int held = now.provinces.at(who);
        l.fact = wars ? TextFormat(T("%s holds %d provinces and is at war with %d countries."), newsName(who).c_str(), held, wars)
                      : TextFormat(T("%s holds %d provinces and is at peace with everyone."), newsName(who).c_str(), held);
        l.facts = "Nothing much happened this month. Invent a harmless, absurd local story set in " +
                  provName(l.pid) + ", " + newsName(who) + ". " + l.fact;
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
    // "province 573 falls...": a headline starts with a capital.
    if (!story.headline.empty() && story.headline[0] >= 'a' && story.headline[0] <= 'z') story.headline[0] -= 32;
    story.body = chosen->body;
    story.fact = chosen->fact;
    story.pid = chosen->pid;
    if (chosen->pid) {
        auto it = all.find(chosen->pid);
        const std::string where = provName(chosen->pid);
        const std::string whose = it != all.end() ? newsName(it->second.countryId) : std::string();
        story.place = (whose.empty() || whose == where) ? where : where + ", " + whose;
    }
    m_newsLastTurn = m_turnNumber;

    // Now and then, the integration writes it instead -- see the top of the file.
    if (!m_newsForce && llmConfigured() && m_turnNumber - m_newsLlmLastTurn >= 12 && u(m_newsRng) < 0.34f) {
        m_newsLlmLastTurn = m_turnNumber;
        requestNewsFromLlm(chosen->facts, story);
        return;
    }
    pushNewsStory(story);
}

void Game::pushNewsStory(const NewsStory& story) {
    if (!m_config.breakingNews && !m_newsForce) return;
    PopupEntry p;
    p.type = PopupType::NEWS;
    p.title = story.headline;
    p.message = story.body;
    p.masthead = story.masthead;
    p.aiWritten = story.ai;
    p.newsFact = story.fact;
    p.newsPlace = story.place;
    p.newsProvince = story.pid;
    p.countryId = 0;
    p.id = ++m_popupNextId;
    m_popupQueue.push_back(p);   // its sound plays when it reaches the screen (announceFrontPopup)
}

// ── The paper ───────────────────────────────────────────────────────────────
//
// Two layouts, one per family of menu themes, and both drawn in that family's
// own materials rather than as a prop of their own:
//
//   New Doctrine -- a wire dispatch on the sheet ground: a header band with the
//     slug on the left and the paper's name on the right, everything flush
//     left, the true line marked by the accent rule the sheets use for state,
//     square sheet buttons along the bottom.
//   Classic      -- exactly the classic popup (Game_UI.cpp drawPopup): the
//     rounded slate box, the headline as its centred title, the paper and
//     the dateline under it, the same rounded buttons.
//
// Both show where it happened, and "Show on map" flies there.

namespace {
struct NewsLayout { Rectangle paper, show, carryOn, stop; bool hasShow = false; };

NewsLayout newsLayout(bool sheet, int screenW, int screenH, bool hasPlace) {
    NewsLayout L;
    L.hasShow = hasPlace;
    if (sheet) {
        const float w = std::min(600.0f, screenW - 40.0f), h = 350.0f;
        L.paper = {(screenW - w) / 2.0f, (screenH - h) / 2.0f, w, h};
        const float bh = 32, by = L.paper.y + h - bh - 14, gap = 8;
        const float bw = std::min(150.0f, (w - 40 - 2 * gap) / 3);
        L.carryOn = {L.paper.x + w - 20 - bw, by, bw, bh};
        L.stop = {L.carryOn.x - gap - bw, by, bw, bh};
        L.show = {L.paper.x + 20, by, bw, bh};
    } else {
        // The classic popup's own frame and buttons (Game_UI.cpp drawPopup).
        const float w = std::min(540.0f, screenW - 40.0f), h = 360.0f;
        L.paper = {(screenW - w) / 2.0f, (screenH - h) / 2.0f, w, h};
        const int n = hasPlace ? 3 : 2;
        const float gap = 14, bh = 40, by = L.paper.y + h - bh - 20;
        const float bw = std::min(150.0f, (w - 40 - gap * (n - 1)) / n);
        float x = L.paper.x + (w - (bw * n + gap * (n - 1))) / 2;
        if (hasPlace) { L.show = {x, by, bw, bh}; x += bw + gap; }
        L.carryOn = {x, by, bw, bh};
        L.stop = {x + bw + gap, by, bw, bh};
    }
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

// Wrapped at the largest size from `big` down to `small` that fits `lines`.
std::vector<std::string> wrapToFit(const std::string& text, int width, int big, int small, size_t lines, int& fs) {
    fs = big;
    std::vector<std::string> out = wrapWords(text, width, fs);
    while (out.size() > lines && fs > small) out = wrapWords(text, width, --fs);
    return out;
}
}  // namespace

void Game::drawNewsPopup(const PopupEntry& p) {
    const bool sheet = sheetsOn();
    const NewsLayout L = newsLayout(sheet, m_screenW, m_screenH, p.newsProvince > 0);
    DrawRectangle(0, 0, m_screenW, m_screenH, Color{0, 0, 0, 140});
    const Rectangle r = L.paper;
    const std::string date = shownMapDate();
    std::string when = TextFormat(T("Turn %d"), m_turnNumber);
    if (!date.empty()) when += "  \xC2\xB7  " + date;
    const std::string by = p.aiWritten
        ? std::string(T("Written by an AI correspondent")) + "  [" + mail::botTag() + "]"
        : std::string(T("By our own correspondent"));
    const float bottom = L.carryOn.y - 12;   // the story stops above the buttons

    if (sheet) {
        using namespace odSheet;
        const Color accent = hexToColor(m_config.accent());
        DrawRectangleRec(r, kGround);
        DrawRectangleLinesEx(r, 1.0f, kEdge);
        // Header band: the slug, and whose paper it is.
        DrawRectangleRec({r.x + 1, r.y + 1, r.width - 2, 36}, kBand);
        DrawRectangleRec({r.x + 1, r.y + 37, r.width - 2, 1}, kRule);
        DrawRectangleRec({r.x + 20, r.y + 14, 8, 8}, kWarn);
        const char* slug = T("BREAKING NEWS");
        DrawText(slug, (int)r.x + 36, (int)r.y + 11, 15, kWarn);
        const float slugEnd = r.x + 36 + MeasureText(slug, 15) + 20;
        {
            int fs = 15;
            const std::string mast = odText::fitToWidth(p.masthead, (int)(r.x + r.width - 20 - slugEnd), fs, 11);
            right(mast.c_str(), r.x + r.width - 20, r.y + 11, fs, kDim);
        }
        const float x = r.x + 20, w = r.width - 40;
        float y = r.y + 52;
        // Dateline: where, then when.
        const std::string dl = p.newsPlace.empty() ? when : p.newsPlace + "  \xC2\xB7  " + when;
        fitted(dl, x, y, w, 13, kDim, 10);
        y += 24;
        int hs;
        for (const auto& l : wrapToFit(p.title, (int)w, 26, 17, 2, hs)) { DrawText(l.c_str(), (int)x, (int)y, hs, kInk); y += hs + 4; }
        y += 8;
        // What really happened, marked as the sheets mark live state.
        if (!p.newsFact.empty()) {
            int fs;
            const auto fact = wrapToFit(p.newsFact, (int)w - 14, 15, 12, 3, fs);
            const float fh = fact.size() * (fs + 4) - 4;
            DrawRectangleRec({x, y - 2, 3, fh + 4}, accent);
            for (const auto& l : fact) { DrawText(l.c_str(), (int)x + 14, (int)y, fs, kInk); y += fs + 4; }
            y += 10;
        }
        const float room = bottom - 30 - y;
        int bs = 15;
        auto body = wrapWords(p.message, (int)w, bs);
        while (bs > 11 && body.size() * (bs + 5) > room) body = wrapWords(p.message, (int)w, --bs);
        for (const auto& l : body) {
            if (y + bs > bottom - 30) break;
            DrawText(l.c_str(), (int)x, (int)y, bs, kDim);
            y += bs + 5;
        }
        fitted(by, x, bottom - 18, w, 12, p.aiWritten ? kWarn : kDim, 10);
        DrawRectangleRec({r.x + 1, bottom, r.width - 2, 1}, kRule);
        if (L.hasShow) sheetButton(L.show, T("Show on map"), true, false, 14);
        sheetButton(L.stop, T("Stop the presses"), true, false, 14);
        sheetButton(L.carryOn, T("Carry on"), true, true, 14);
        return;
    }

    // ── Classic: the same box, type and buttons as every other classic popup ──
    DrawRectangle(0, 0, m_screenW, m_screenH, Color{0, 0, 0, 60});   // on top of the 140 above: the popups' 180
    DrawRectangleRounded(r, 0.1f, 8, Color{30, 30, 40, 255});
    DrawRectangleRoundedLines(r, 0.1f, 8, Color{80, 80, 100, 255});
    const float x = r.x + 30, w = r.width - 60, cx = r.x + r.width / 2;
    const Color sub{150, 150, 165, 255};
    auto centred = [&](const std::string& s, float yy, int fs, Color c) {
        DrawText(s.c_str(), (int)(cx - MeasureText(s.c_str(), fs) / 2.0f), (int)yy, fs, c);
    };
    float y = r.y + 20;
    int hs;
    for (const auto& l : wrapToFit(p.title, (int)w, 22, 16, 2, hs)) { centred(l, y, hs, WHITE); y += hs + 4; }
    {
        // Which paper, where and when -- the line a popup's subtitle sits on.
        // i18n-ignore: a separator, not a label
        static const char* const kDot = "  \xC2\xB7  ";
        std::string kicker = std::string(T("BREAKING NEWS")) + kDot + p.masthead;
        int fs = 14;
        centred(odText::fitToWidth(kicker, (int)w, fs, 10), y + 4, fs, Color{225, 205, 150, 255});
        y += 24;
        fs = 14;
        const std::string dl = p.newsPlace.empty() ? when : p.newsPlace + "  \xC2\xB7  " + when;
        centred(odText::fitToWidth(dl, (int)w, fs, 10), y, fs, sub);
        y += 22;
    }
    DrawLine((int)x, (int)y, (int)(x + w), (int)y, Color{70, 70, 95, 255});
    y += 12;
    if (!p.newsFact.empty()) {
        int fs;
        for (const auto& l : wrapToFit(p.newsFact, (int)w, 16, 12, 3, fs)) { DrawText(l.c_str(), (int)x, (int)y, fs, WHITE); y += fs + 6; }
        y += 6;
    }
    const float room = bottom - 26 - y;
    int bs = 16;
    auto body = wrapWords(p.message, (int)w, bs);
    while (bs > 12 && body.size() * (bs + 6) > room) body = wrapWords(p.message, (int)w, --bs);
    for (const auto& l : body) {
        if (y + bs > bottom - 26) break;
        DrawText(l.c_str(), (int)x, (int)y, bs, LIGHTGRAY);
        y += bs + 6;
    }
    {
        int fs = 14;
        DrawText(odText::fitToWidth(by, (int)w, fs, 10).c_str(), (int)x, (int)(bottom - 18), fs,
                 p.aiWritten ? Color{225, 205, 150, 255} : sub);
    }
    const Vector2 m = getMouse();
    auto button = [&](Rectangle br, const char* label) {
        const bool hover = CheckCollisionPointRec(m, br);
        DrawRectangleRounded(br, 0.15f, 6, hover ? Color{60, 60, 80, 255} : Color{40, 40, 60, 220});
        DrawRectangleRoundedLines(br, 0.15f, 6, hover ? Color{100, 100, 130, 255} : Color{70, 70, 90, 200});
        int fs = 18;
        const std::string t = odText::fitToWidth(label, (int)br.width - 12, fs, 11);
        DrawText(t.c_str(), (int)(br.x + (br.width - MeasureText(t.c_str(), fs)) / 2),
                 (int)(br.y + (br.height - fs) / 2), fs, WHITE);
    };
    if (L.hasShow) button(L.show, T("Show on map"));
    button(L.carryOn, T("Carry on"));
    button(L.stop, T("Stop the presses"));
}

bool Game::updateNewsPopup() {
    const PopupEntry& p = m_popupQueue.front();
    const NewsLayout L = newsLayout(sheetsOn(), m_screenW, m_screenH, p.newsProvince > 0);
    const Vector2 m = getMouse();
    const bool click = IsMouseButtonReleased(MOUSE_BUTTON_LEFT);
    const bool carryOn = (click && CheckCollisionPointRec(m, L.carryOn)) ||
                         IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_ESCAPE) || IsKeyPressed(KEY_SPACE);
    const bool stop = click && CheckCollisionPointRec(m, L.stop);
    const bool show = L.hasShow && click && CheckCollisionPointRec(m, L.show);
    if (!carryOn && !stop && !show) return false;
    Audio::get().playSfx("click_light");
    const int pid = p.newsProvince;
    m_popupQueue.erase(m_popupQueue.begin());
    if (show && m_renderer) flyToProvince(pid);
    if (stop) {
        m_config.breakingNews = false;
        m_config.save(m_configPath);
        addNotification(T("Breaking news is off. Turn it back on in Settings, Display."),
                        Color{220, 210, 180, 255}, 7.0f);
    }
    return true;
}
