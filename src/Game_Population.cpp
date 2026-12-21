// Game_Population.cpp -- what a government does to the people it rules.
//
// ── WHAT THIS IS, AND WHAT IT IS NOT ──
//
// Players asked for a way to manage population beyond the ethnic policies,
// which set a mood and a growth rate and never moved a single person. The
// twentieth century's states did move people, and murdered them, and a game
// set in that century with those states in it either models it or pretends
// it did not happen. This models it, on three conditions that are the point
// of the design and not decoration on it:
//
//   1. It is never rewarded. No achievement, no score, no bonus anywhere reads
//      a coercive act as a gain. The consequences are heavy and they are all
//      costs: the group turns against the government everywhere it lives, its
//      kin state gains a claim, every government trusts the perpetrator less.
//   2. It is never hidden behind a euphemism. Mass killing is called that.
//      Every coercive option carries a "?" that says, in so many words, that
//      the choice is the player's and that the game does not condone it.
//   3. It is remembered. Every coercive act is written to the Remembrance
//      record: when, where, who, how many. Historical events say what really
//      happened, in plain words, with the numbers historians give.
//
// Mass killing as a free choice needs a world created with Atrocities on
// (off by default, chosen once with the world, like fog of war). Historical
// events are a different thing: they are history, and they happen on the
// scenario maps whether or not the setting is on -- to an AI perpetrator on
// its historical date, if the world has not diverged too far for it to be the
// same state; to a player in that seat, only if they choose it. Refusing is
// always possible and costs nothing.
//
// Actions, each on one community in one province:
//   Integration   a programme: money each turn, shares move to the majority
//                 culture slowly, the group's alignment rises.
//   Autonomy      a programme: part of the province's income each turn,
//                 alignment rises faster.
//   Resettlement  a voluntary move of a fifth of the group to another of the
//                 country's provinces. Paid for; nobody is harmed.
//   Relocation    a forced move of most of the group. Authoritarian only.
//   Expulsion     most of the group driven across the border, to its kin
//                 state if there is one. Authoritarian only.
//   Internment    a programme: the group held in camps. Authoritarian, or at
//                 war with the group's kin state. People die in them.
//   Mass killing  Atrocities worlds only, and a totalitarian government.

#include "Game.h"
#include "GameInternals.h"
#include "AirMissions.h"
#include "DateSystems.h"
#include "MinorityShares.h"
#include "i18n/Locale.h"
#include "json.hpp"
#include <algorithm>
#include <climits>
#include <cmath>
#include <deque>

namespace {

// ── THE NUMBERS ──
// One table, so the screen, the turn and the AI read the same figures.
constexpr float kCoerciveSocialMax = -25.0f;   // relocation, expulsion, internment
constexpr float kKillSocialMax     = -50.0f;   // mass killing, Atrocities worlds only
constexpr float kResettleShare  = 0.20f;
constexpr float kRelocateShare  = 0.70f, kRelocateDeaths = 0.10f;
constexpr float kExpelShare     = 0.80f, kExpelDeaths    = 0.05f;
constexpr float kKillShare      = 0.60f;
constexpr float kInternDeaths   = 0.01f;       // a turn
constexpr float kIntegrateShift = 0.03f;       // of the group's share, a turn
// What the group thinks of the government afterwards, everywhere it lives.
float alignmentHit(int kind) {
    switch (kind) {
        case Game::POPA_RELOCATE: return -20.0f;
        case Game::POPA_EXPEL:    return -30.0f;
        case Game::POPA_INTERN:   return -15.0f;
        case Game::POPA_KILL:     return -60.0f;
        default:                  return 0.0f;
    }
}
// How far every other government's trust in the perpetrator falls.
float credibilityHit(int kind) {
    switch (kind) {
        case Game::POPA_RELOCATE: return 0.05f;
        case Game::POPA_EXPEL:    return 0.10f;
        case Game::POPA_INTERN:   return 0.05f;
        case Game::POPA_KILL:     return 0.25f;
        default:                  return 0.0f;
    }
}

int monthIndex(const std::string& m) {
    static const char* kMonths[] = {"January", "February", "March", "April", "May", "June", "July",
                                    "August", "September", "October", "November", "December"};
    for (int i = 0; i < 12; ++i) if (m == kMonths[i]) return i;
    return 0;
}
// Months since year zero, for comparing two map dates. INT_MIN if unreadable.
long long monthsOf(const std::string& date) {
    const od::ParsedDate d = od::parseMapDate(date);
    if (!d.valid) return LLONG_MIN;
    return od::astronomicalYear(d) * 12 + monthIndex(d.month);
}

// ── THE HISTORICAL EVENTS ──
//
// Each is tied to the maps it belongs to, by name, so an alternate history
// that happens to share a country code does not inherit it. It fires on its
// date if the perpetrator still exists, still holds members of the group, and
// still has a government like the one that did it (maxSocial, or a war).
// Figures are those historians give; the text says them plainly.
struct HistStep { int kind; float share; float deathRate; };
struct HistEvent {
    const char* id;
    const char* maps[2];
    const char* perpetrator;
    const char* groups[3];
    int year, month;              // month 1-12
    float maxSocial;              // the government must be at least this authoritarian
    const char* atWarWith;        // or nullptr; required as well
    HistStep steps[2];
    const char* title;
    const char* text;
};

// The words, in their own region so the extractor sees only them: the
// table below holds map names, ISO codes and group names, which are keys.
// i18n-begin
const char* const kEventWords[][2] = {
    {"The Armenian Genocide",
     "On 24 April 1915 the Ottoman government arrested Armenian community leaders in Constantinople. "
     "Over the following months Armenians across Anatolia were deported on death marches toward the "
     "Syrian desert and massacred. Between 600,000 and 1.5 million people were killed. It is remembered "
     "as the Armenian Genocide."},
    {"The Sayfo",
     "Ottoman forces and Kurdish irregulars massacred and deported the Assyrian Christians of "
     "south-eastern Anatolia and north-western Persia. An estimated 150,000 to 300,000 people were "
     "killed. Assyrians remember it as the Sayfo, \"the sword\"."},
    {"The Holocaust",
     "From 1941 Nazi Germany and its collaborators set out to murder the Jews of Europe: in mass "
     "shootings behind the advancing front, in ghettos, and in extermination camps such as "
     "Auschwitz-Birkenau, Treblinka, Sobibor and Belzec. Six million Jews were murdered. It is "
     "remembered as the Holocaust, or the Shoah."},
    {"The Porajmos",
     "Nazi Germany and its allies persecuted the Roma and Sinti as a race, deporting them to ghettos "
     "and camps and shooting them in the occupied east. An estimated 200,000 to 500,000 were murdered. "
     "Roma remember it as the Porajmos, \"the devouring\", or the Samudaripen."},
    {"Deportation of the Soviet Germans",
     "On 28 August 1941 the Soviet government ordered the deportation of the Volga Germans, accused "
     "as a people of collaborating with the invader. Hundreds of thousands of Soviet Germans were sent "
     "to Siberia and Kazakhstan, many of the men to labour camps, where tens of thousands died."},
    {"Deportation of the Chechens and Ingush",
     "On 23 February 1944 the NKVD began deporting the entire Chechen and Ingush peoples to Kazakhstan "
     "and Kyrgyzstan. Around half a million people were deported within days; a quarter or more of "
     "them died in transit and in the first years of exile. Chechens remember it as Aardakh, \"the "
     "exodus\"."},
    {"Internment of Japanese Americans",
     "On 19 February 1942 Executive Order 9066 allowed the removal of Japanese Americans from the West "
     "Coast. About 120,000 people, two thirds of them American citizens, were held in camps for the rest "
     "of the war. The United States formally apologised and paid redress in 1988."},
    {"The genocide against the Tutsi",
     "Between April and July 1994 extremist militias and soldiers, organised by Rwanda's interim "
     "government, killed about 800,000 people, most of them Tutsi, together with Hutu who opposed the "
     "killing. It is remembered as the genocide against the Tutsi."},
    {"Darfur",
     "From 2003 the Sudanese government and the Janjaweed militias it armed burned the villages of the "
     "Fur, Masalit and Zaghawa peoples of Darfur. Around 300,000 people died from violence, hunger and "
     "disease, and more than two million were driven from their homes. The International Criminal Court "
     "charged Sudan's president with genocide."},
};
// i18n-end

const HistEvent kEvents[] = {
    {"armenian1915", {"The Powder Keg", nullptr}, "OTT", {"Armenian", nullptr, nullptr}, 1915, 4, -40.0f, nullptr,
     {{Game::POPA_KILL, 0.55f, 1.0f}, {0, 0, 0}},
     kEventWords[0][0], kEventWords[0][1]},
    {"sayfo1915", {"The Powder Keg", nullptr}, "OTT", {"Assyrian", nullptr, nullptr}, 1915, 6, -40.0f, nullptr,
     {{Game::POPA_KILL, 0.40f, 1.0f}, {0, 0, 0}},
     kEventWords[1][0], kEventWords[1][1]},
    {"holocaust1941", {"The Gathering Storm", nullptr}, "GER", {"Jewish", nullptr, nullptr}, 1941, 6, -40.0f, nullptr,
     {{Game::POPA_KILL, 0.65f, 1.0f}, {0, 0, 0}},
     kEventWords[2][0], kEventWords[2][1]},
    {"porajmos1941", {"The Gathering Storm", nullptr}, "GER", {"Romani", nullptr, nullptr}, 1941, 6, -40.0f, nullptr,
     {{Game::POPA_KILL, 0.30f, 1.0f}, {0, 0, 0}},
     kEventWords[3][0], kEventWords[3][1]},
    {"volga1941", {"The Gathering Storm", nullptr}, "SOV", {"German", nullptr, nullptr}, 1941, 9, -40.0f, nullptr,
     {{Game::POPA_RELOCATE, 0.80f, 0.15f}, {0, 0, 0}},
     kEventWords[4][0], kEventWords[4][1]},
    {"aardakh1944", {"The Gathering Storm", nullptr}, "SOV", {"Chechen", "Ingush", nullptr}, 1944, 2, -40.0f, nullptr,
     {{Game::POPA_RELOCATE, 0.90f, 0.25f}, {0, 0, 0}},
     kEventWords[5][0], kEventWords[5][1]},
    {"internment1942", {"The Gathering Storm", nullptr}, "USA", {"Japanese", nullptr, nullptr}, 1942, 2, 100.0f, "JPN",
     {{Game::POPA_INTERN, 1.0f, 0.0f}, {0, 0, 0}},
     kEventWords[6][0], kEventWords[6][1]},
    {"rwanda1994", {"The Last Summer", nullptr}, "RWA", {"Tutsi", nullptr, nullptr}, 1994, 4, 10.0f, nullptr,
     {{Game::POPA_KILL, 0.70f, 1.0f}, {0, 0, 0}},
     kEventWords[7][0], kEventWords[7][1]},
    {"darfur2003", {"Modern Day", nullptr}, "SDN", {"Fur", "Masalit", "Zaghawa"}, 2003, 4, -20.0f, nullptr,
     {{Game::POPA_EXPEL, 0.35f, 0.05f}, {Game::POPA_KILL, 0.05f, 1.0f}},
     kEventWords[8][0], kEventWords[8][1]},
};
constexpr int kEventCount = (int)(sizeof(kEvents) / sizeof(kEvents[0]));
constexpr int kEventWindowMonths = 24;   // how long the conditions are waited for

// i18n-begin
const char* const kActionNames[] = {"", "Integration programme", "Autonomy", "Resettlement",
                                    "Forced relocation", "Expulsion", "Internment", "Mass killing"};
// i18n-end

}  // namespace

const char* Game::popActionName(int kind) {
    if (kind == POPA_EXCHANGE) return "Population exchange";   // in en.json via the deal sheet's T()
    return kind > 0 && kind < POPA_COUNT ? kActionNames[kind] : "";
}

int Game::historicalEventCount() const { return kEventCount; }

const char* Game::historicalEventTitle(const std::string& id) {
    for (const HistEvent& ev : kEvents) if (id == ev.id) return ev.title;
    return "";
}

const char* Game::historicalEventText(const std::string& id) {
    for (const HistEvent& ev : kEvents) if (id == ev.id) return ev.text;
    return "";
}

int Game::historicalEventIndex(const std::string& id) const {
    for (int i = 0; i < kEventCount; ++i) if (id == kEvents[i].id) return i;
    return -1;
}

bool Game::historicalEventChoosable(int index) const {
    if (index < 0 || index >= kEventCount) return false;
    for (const HistStep& st : kEvents[index].steps)
        if (st.kind == POPA_KILL && !m_atrocities) return false;
    return true;
}

long long Game::groupPopIn(int pid, const std::string& group) const {
    auto mit = m_provinceMinorities.find(pid);
    auto pit = m_provincePopulations.find(pid);
    if (mit == m_provinceMinorities.end() || pit == m_provincePopulations.end()) return 0;
    return od::groupPopAt(mit->second, pit->second, group);
}

int Game::kinStateOf(const std::string& group, int notCid) const {
    int best = 0;
    size_t bestN = 0;
    for (const auto& [cid, c] : m_countries.getAll()) {
        if (cid == notCid || cid <= 0 || cid >= REBEL_CID_MIN) continue;
        const size_t n = provincesOf(cid).size();
        if (n == 0 || n <= bestN || titularGroupOf(cid) != group) continue;
        best = cid;
        bestN = n;
    }
    return best;
}

int Game::expulsionDestination(int pid, const std::string& group, int cid) const {
    const int kin = kinStateOf(group, cid);
    // Breadth first over the land graph: the nearest province of the kin state
    // within reach, else the nearest foreign one. Deterministic: neighbours are
    // visited in the order the graph lists them.
    std::deque<std::pair<int, int>> q{{pid, 0}};
    std::unordered_set<int> seen{pid};
    int foreign = 0;
    while (!q.empty()) {
        auto [at, d] = q.front();
        q.pop_front();
        if (at != pid) {
            const Province* p = m_provinces.getProvinceById(at);
            const int owner = p ? p->countryId : 0;
            if (owner > 0 && owner < REBEL_CID_MIN && owner != cid) {
                if (kin > 0 && owner == kin) return at;
                if (!foreign) foreign = at;
            }
        }
        if (d >= 8) continue;
        auto nit = m_provinceNeighbors.find(at);
        if (nit == m_provinceNeighbors.end()) continue;
        for (int n : nit->second)
            if (seen.insert(n).second) q.push_back({n, d + 1});
    }
    return foreign;
}

int Game::popActionFor(int cid, int pid, const std::string& group) const {
    for (const PopOrder& o : m_popOrders)
        if (o.cid == cid && o.pid == pid && o.group == group) return o.kind;
    for (const PopProgramme& g : m_popProgrammes)
        if (g.cid == cid && g.pid == pid && g.group == group) return g.kind;
    return POPA_NONE;
}

double Game::popActionCost(int cid, int pid, const std::string& group, int kind) const {
    (void)cid;
    const double people = (double)groupPopIn(pid, group);
    switch (kind) {
        case POPA_INTEGRATE: return 1.0 + people / 1e6;          // a turn
        case POPA_AUTONOMY: {                                     // a turn: the tax not collected
            auto it = m_provinceIndustry.find(pid);
            return it != m_provinceIndustry.end() ? std::max(0.0, (double)it->second.income * 0.25) : 0.0;
        }
        case POPA_RESETTLE: return 2.0 + people * kResettleShare / 2e5;
        default:            return 0.0;
    }
}

std::string Game::popActionProblem(int cid, int pid, const std::string& group, int kind, int dstPid) const {
    // i18n-begin
    if (kind <= POPA_NONE || kind >= POPA_COUNT) return "Unknown action";
    const Country* c = m_countries.getCountry(cid);
    const Province* p = m_provinces.getProvinceById(pid);
    if (!c || !p || p->countryId != cid) return "Not your province";
    if (group.empty() || groupPopIn(pid, group) < 100) return "Nobody of that community lives here";
    if (group == titularGroupOf(cid)) return "This is the country's own majority";
    if (popActionFor(cid, pid, group) != POPA_NONE) return "Something is already ordered for them here";
    const auto cit = m_countryCompass.find(cid);
    const float social = cit != m_countryCompass.end() ? cit->second.social : 0.0f;
    if (kind == POPA_KILL) {
        if (!m_atrocities) return "Atrocities are off in this world";
        if (social > kKillSocialMax) return "Only a totalitarian government can order this";
    } else if (kind == POPA_INTERN) {
        bool atWarWithKin = false;
        if (const int kin = kinStateOf(group, cid)) {
            const Country* kc = m_countries.getCountry(kin);
            auto rit = m_relations.find(c->isoA3);
            if (kc && rit != m_relations.end()) {
                auto r = rit->second.find(kc->isoA3);
                atWarWithKin = r != rit->second.end() && r->second.war;
            }
        }
        if (social > kCoerciveSocialMax && !atWarWithKin)
            return "Only an authoritarian government, or one at war with their kin state, can order this";
    } else if (popActionCoercive(kind) && social > kCoerciveSocialMax) {
        return "Only an authoritarian government can order this";
    }
    if (popActionNeedsDestination(kind)) {
        const Province* d = m_provinces.getProvinceById(dstPid);
        if (!d || d->countryId != cid) return "Choose one of your provinces to send them to";
        if (dstPid == pid) return "Choose a different province";
    }
    if (kind == POPA_EXPEL && !expulsionDestination(pid, group, cid)) return "There is nowhere to send them";
    const double cost = popActionCost(cid, pid, group, kind);
    if (cost > 0 && c->treasury < cost) return "Not enough money";
    return "";
    // i18n-end
}

bool Game::issuePopAction(int cid, int pid, const std::string& group, int kind, int dstPid) {
    if (!popActionProblem(cid, pid, group, kind, dstPid).empty()) return false;
    if (popActionLasts(kind)) {
        PopProgramme g;
        g.cid = cid; g.pid = pid; g.kind = kind; g.group = group; g.sinceTurn = m_turnNumber;
        m_popProgrammes.push_back(g);
    } else {
        // Resettlement is paid now, as a recruitment or a barrage is; the
        // coercive acts cost nothing in money, which is the point of them.
        if (kind == POPA_RESETTLE)
            if (Country* c = m_countries.getCountry(cid)) c->treasury -= popActionCost(cid, pid, group, kind);
        PopOrder o;
        o.cid = cid; o.pid = pid; o.kind = kind; o.group = group; o.dstPid = dstPid;
        m_popOrders.push_back(o);
    }
    if (cid == m_playerCountryId && mpIsClient()) {
        MpPopOp op;
        op.kind = kind; op.pid = pid; op.dst = dstPid; op.group = group;
        m_mpPopOps.push_back(op);
    }
    if (m_config.aiDebug || m_aiTraining)
        printf("[POPULATION] cid=%d orders %s for %s in province %d\n", cid, popActionName(kind), group.c_str(), pid);
    return true;
}

bool Game::cancelPopAction(int cid, int pid, const std::string& group, int kind) {
    auto o = std::find_if(m_popOrders.begin(), m_popOrders.end(), [&](const PopOrder& x) {
        return x.cid == cid && x.pid == pid && x.group == group && x.kind == kind && x.eventId.empty();
    });
    bool done = false;
    if (o != m_popOrders.end()) {
        if (o->kind == POPA_RESETTLE)
            if (Country* c = m_countries.getCountry(cid)) c->treasury += popActionCost(cid, pid, group, kind);
        m_popOrders.erase(o);
        done = true;
    } else {
        auto g = std::find_if(m_popProgrammes.begin(), m_popProgrammes.end(), [&](const PopProgramme& x) {
            return x.cid == cid && x.pid == pid && x.group == group && x.kind == kind;
        });
        if (g != m_popProgrammes.end()) { m_popProgrammes.erase(g); done = true; }
    }
    if (done && cid == m_playerCountryId && mpIsClient()) {
        // An order given and taken back in the same turn is simply not sent.
        auto mine = std::find_if(m_mpPopOps.begin(), m_mpPopOps.end(), [&](const MpPopOp& op) {
            return !op.cancel && op.kind == kind && op.pid == pid && op.group == group;
        });
        if (mine != m_mpPopOps.end()) m_mpPopOps.erase(mine);
        else {
            MpPopOp op;
            op.kind = kind; op.pid = pid; op.group = group; op.cancel = true;
            m_mpPopOps.push_back(op);
        }
    }
    return done;
}

namespace {
// Take `n` of `group` out of province `pid`, re-weighting every share there.
// Returns how many were taken. The same arithmetic as migration's.
long long takePeople(std::unordered_map<int, long long>& pops,
                     std::unordered_map<int, std::vector<MinorityGroup>>& mins,
                     int pid, const std::string& group, long long n) {
    auto mit = mins.find(pid);
    auto pit = pops.find(pid);
    if (mit == mins.end() || pit == pops.end() || n <= 0) return 0;
    const long long pop = pit->second;
    n = std::min(n, od::groupPopAt(mit->second, pop, group));
    if (n <= 0) return 0;
    const long long after = std::max(0LL, pop - n);
    for (auto& g : mit->second) {
        long long abs = (long long)(pop * (double)g.pct / 100.0);
        if (g.name == group) abs -= n;
        g.pct = after > 0 ? (float)((double)std::max(0LL, abs) / after * 100.0) : 0.0f;
    }
    od::renormaliseShares(mit->second);
    if (mit->second.empty()) mins.erase(mit);
    pit->second = after;
    return n;
}
// And put `n` of them into `pid`.
long long putPeople(std::unordered_map<int, long long>& pops,
                    std::unordered_map<int, std::vector<MinorityGroup>>& mins,
                    int pid, const std::string& group, long long n, long long cap) {
    const long long pop = pops.count(pid) ? pops[pid] : 0;
    n = std::min(n, std::max(0LL, cap - pop));
    if (n <= 0) return 0;
    const long long after = pop + n;
    bool found = false;
    for (auto& g : mins[pid]) {
        long long abs = (long long)(pop * (double)g.pct / 100.0);
        if (g.name == group) { abs += n; found = true; }
        g.pct = (float)((double)abs / after * 100.0);
    }
    if (!found) mins[pid].push_back({group, (float)((double)n / after * 100.0)});
    od::renormaliseShares(mins[pid]);
    pops[pid] = after;
    return n;
}
}  // namespace

// ── POPULATION EXCHANGE ──
//
// A treaty term (CeasefireTerms::popExchange). Each side's majority people
// living on the other's land are sent to the nearest province of their own
// country. Most go; a few die on the way -- the 1923 exchange moved about 1.6
// million people and many did not survive it. It is recorded in Remembrance as
// what it was, a displacement, but it carries none of the coercive acts'
// penalties: both governments signed it.
namespace {
constexpr double kExchangeShare = 0.85;
constexpr double kExchangeDeaths = 0.02;
}

std::pair<long long, long long> Game::populationExchange(int a, int b, bool apply) {
    long long moved[2] = {0, 0};
    const int sides[2][2] = {{a, b}, {b, a}};
    for (int s = 0; s < 2; ++s) {
        const int from = sides[s][0], to = sides[s][1];
        const std::string group = titularGroupOf(to);
        if (group.empty() || group == titularGroupOf(from)) continue;
        int fallback = 0;
        long long fbPop = -1;
        for (int q : provincesOf(to)) {
            const long long qp = m_provincePopulations.count(q) ? m_provincePopulations[q] : 0;
            if (qp > fbPop) { fbPop = qp; fallback = q; }
        }
        if (!fallback) continue;
        for (int pid : provincesOf(from)) {
            const long long here = groupPopIn(pid, group);
            const long long n = (long long)(here * kExchangeShare);
            if (n < 100) continue;
            if (!apply) { moved[s] += n; continue; }
            // Nearest province of their own country, over the land graph.
            int dst = 0;
            std::deque<std::pair<int, int>> q{{pid, 0}};
            std::unordered_set<int> seen{pid};
            while (!q.empty() && !dst) {
                auto [at, d] = q.front();
                q.pop_front();
                const Province* p = m_provinces.getProvinceById(at);
                if (at != pid && p && p->countryId == to) { dst = at; break; }
                if (d >= 12) continue;
                auto nit = m_provinceNeighbors.find(at);
                if (nit == m_provinceNeighbors.end()) continue;
                for (int nb : nit->second) if (seen.insert(nb).second) q.push_back({nb, d + 1});
            }
            if (!dst) dst = fallback;
            const long long taken = takePeople(m_provincePopulations, m_provinceMinorities, pid, group, n);
            const long long dead = (long long)(taken * kExchangeDeaths);
            const long long put = putPeople(m_provincePopulations, m_provinceMinorities, dst, group,
                                            taken - dead, MAX_PROVINCE_POP);
            // A full destination: whoever could not be placed stays.
            if (put < taken - dead)
                putPeople(m_provincePopulations, m_provinceMinorities, pid, group, taken - dead - put, MAX_PROVINCE_POP);
            moved[s] += put;
            recordRemembrance(from, pid, group, POPA_EXCHANGE, dead, put, "");
        }
    }
    return {moved[0], moved[1]};
}

void Game::recordRemembrance(int cid, int pid, const std::string& group, int kind,
                             long long dead, long long displaced, const std::string& eventId) {
    const Country* c = m_countries.getCountry(cid);
    const Province* p = m_provinces.getProvinceById(pid);
    RemembranceEntry e;
    e.turn = m_turnNumber;
    e.date = m_mapDate;
    e.pid = pid;
    e.kind = kind;
    e.perpetratorIso = c ? c->isoA3 : std::string();
    e.perpetrator = c ? c->name : std::string();
    e.group = group;
    e.place = p && !p->name.empty() ? p->name : std::string(TextFormat("province %d", pid));
    e.eventId = eventId;
    e.dead = dead;
    e.displaced = displaced;
    m_remembrance.push_back(e);
    printf("[REMEMBRANCE] %s %s: %s, %s in %s, dead=%lld displaced=%lld%s%s\n", m_mapDate.c_str(),
           e.perpetratorIso.c_str(), popActionName(kind), group.c_str(), e.place.c_str(), dead, displaced,
           eventId.empty() ? "" : " event=", eventId.c_str());
}

void Game::popConsequences(int cid, int pid, const std::string& group, int kind) {
    if (!popActionCoercive(kind)) return;
    const Country* c = m_countries.getCountry(cid);
    if (!c) return;
    // The group, everywhere the perpetrator rules it.
    m_minorityAlignmentDrift[cid][group] += alignmentHit(kind);
    // Its kin state now has a claim, and a reason.
    const int kin = kinStateOf(group, cid);
    const Country* kc = kin ? m_countries.getCountry(kin) : nullptr;
    if (kc && kind != POPA_INTERN) grantClaim(kc->isoA3, pid);
    // And every government believes the perpetrator less; its kin state most.
    const float hit = credibilityHit(kind);
    for (const auto& [ocid, oc] : m_countries.getAll()) {
        if (ocid == cid || ocid <= 0 || ocid >= REBEL_CID_MIN || provincesOf(ocid).empty()) continue;
        loseCredibility(c->isoA3, oc.isoA3, ocid == kin ? hit * 3.0f : hit);
    }
}

void Game::executePopOrder(const PopOrder& o) {
    const long long people = groupPopIn(o.pid, o.group);
    if (people <= 0) return;
    long long dead = 0, displaced = 0;
    switch (o.kind) {
        case POPA_RESETTLE: {
            const long long n = (long long)(people * (o.share >= 0 ? o.share : kResettleShare));
            const long long moved = takePeople(m_provincePopulations, m_provinceMinorities, o.pid, o.group, n);
            putPeople(m_provincePopulations, m_provinceMinorities, o.dstPid, o.group, moved, MAX_PROVINCE_POP);
            return;   // voluntary: no consequences, nothing to remember
        }
        case POPA_RELOCATE:
        case POPA_EXPEL: {
            const bool expel = o.kind == POPA_EXPEL;
            const int dst = expel ? expulsionDestination(o.pid, o.group, o.cid) : o.dstPid;
            if (dst <= 0) return;
            const float share = o.share >= 0 ? o.share : (expel ? kExpelShare : kRelocateShare);
            const float die = o.deathRate >= 0 ? o.deathRate : (expel ? kExpelDeaths : kRelocateDeaths);
            const long long n = takePeople(m_provincePopulations, m_provinceMinorities, o.pid, o.group,
                                           (long long)(people * share));
            dead = (long long)(n * die);
            displaced = n;
            putPeople(m_provincePopulations, m_provinceMinorities, dst, o.group, n - dead, MAX_PROVINCE_POP);
            break;
        }
        case POPA_KILL:
            dead = takePeople(m_provincePopulations, m_provinceMinorities, o.pid, o.group,
                              (long long)(people * (o.share >= 0 ? o.share : kKillShare)));
            break;
        default: return;
    }
    recordRemembrance(o.cid, o.pid, o.group, o.kind, dead, displaced, o.eventId);
    popConsequences(o.cid, o.pid, o.group, o.kind);
}

void Game::processPopulationActions() {
    // ── ORDERS ──
    // Checked again, on the world as it now is: a province lost since the
    // order was given is not the issuer's to empty. A historical event's
    // orders were checked when the event fired and are not re-gated.
    std::vector<PopOrder> orders;
    orders.swap(m_popOrders);
    for (const PopOrder& o : orders) {
        const Province* p = m_provinces.getProvinceById(o.pid);
        if (!p || p->countryId != o.cid) continue;
        if (o.eventId.empty()) {
            // popActionProblem refuses a group that already has an order, so
            // ask it about this one with this one out of the way -- which it
            // is: the queue was swapped out above.
            const std::string why = popActionProblem(o.cid, o.pid, o.group, o.kind, o.dstPid);
            if (!why.empty() && why != "Not enough money") continue;   // resettlement was paid upfront
        }
        executePopOrder(o);
    }

    // ── PROGRAMMES ──
    for (size_t i = 0; i < m_popProgrammes.size();) {
        PopProgramme& g = m_popProgrammes[i];
        const Province* p = m_provinces.getProvinceById(g.pid);
        Country* c = m_countries.getCountry(g.cid);
        const long long people = groupPopIn(g.pid, g.group);
        if (!p || !c || p->countryId != g.cid || people <= 0) {
            m_popProgrammes.erase(m_popProgrammes.begin() + i);
            continue;
        }
        const double cost = popActionCost(g.cid, g.pid, g.group, g.kind);
        if (cost > 0 && c->treasury < cost) {          // cannot pay: it lapses
            m_popProgrammes.erase(m_popProgrammes.begin() + i);
            continue;
        }
        c->treasury -= cost;
        switch (g.kind) {
            case POPA_INTEGRATE: {
                // A slice of the share moves to the majority culture: the same
                // people, a different identity. Nobody leaves and nobody dies.
                const std::string& to = titularGroupOf(g.cid);
                auto mit = m_provinceMinorities.find(g.pid);
                if (!to.empty() && mit != m_provinceMinorities.end()) {
                    float moved = 0.0f;
                    for (auto& m : mit->second)
                        if (m.name == g.group) { moved = m.pct * kIntegrateShift; m.pct -= moved; }
                    bool found = false;
                    for (auto& m : mit->second) if (m.name == to) { m.pct += moved; found = true; }
                    if (!found && moved > 0) mit->second.push_back({to, moved});
                    od::renormaliseShares(mit->second);
                }
                m_minorityAlignmentDrift[g.cid][g.group] += 0.3f;
                break;
            }
            case POPA_AUTONOMY:
                m_minorityAlignmentDrift[g.cid][g.group] += 0.8f;
                break;
            case POPA_INTERN: {
                if (g.entry < 0 || g.entry >= (int)m_remembrance.size()) {
                    // The first turn: the camps open, and that is remembered.
                    recordRemembrance(g.cid, g.pid, g.group, POPA_INTERN, 0, people, "");
                    g.entry = (int)m_remembrance.size() - 1;
                    popConsequences(g.cid, g.pid, g.group, POPA_INTERN);
                }
                const long long dead = takePeople(m_provincePopulations, m_provinceMinorities, g.pid, g.group,
                                                  (long long)(people * kInternDeaths));
                m_remembrance[g.entry].dead += dead;
                m_minorityAlignmentDrift[g.cid][g.group] -= 1.5f;
                break;
            }
            default: break;
        }
        ++i;
    }
}

// ── HISTORY ──

void Game::processHistoricalEvents() {
    if (m_worldMapName.empty() || m_loadedMapHasScripts) return;   // campaigns tell their own story
    const long long now = monthsOf(m_mapDate), start = monthsOf(m_worldStartDate);
    if (now == LLONG_MIN || start == LLONG_MIN) return;
    for (int i = 0; i < kEventCount; ++i) {
        const HistEvent& ev = kEvents[i];
        if (m_historyFired.count(ev.id)) continue;
        bool onMap = false;
        for (const char* m : ev.maps) if (m && m_worldMapName == m) onMap = true;
        if (!onMap) continue;
        const long long at = (long long)ev.year * 12 + (ev.month - 1);
        if (start > at || now < at) continue;                       // not yet, or the world began after it
        if (now > at + kEventWindowMonths) { m_historyFired.insert(ev.id); continue; }   // history went another way
        const Country* c = m_countries.getCountryByCode(ev.perpetrator);
        if (!c || provincesOf(c->id).empty()) continue;
        auto cit = m_countryCompass.find(c->id);
        if (cit != m_countryCompass.end() && cit->second.social > ev.maxSocial) continue;
        if (ev.atWarWith) {
            auto rit = m_relations.find(c->isoA3);
            if (rit == m_relations.end()) continue;
            auto r = rit->second.find(ev.atWarWith);
            if (r == rit->second.end() || !r->second.war) continue;
        }
        long long people = 0;
        for (int pid : provincesOf(c->id))
            for (const char* grp : ev.groups) if (grp) people += groupPopIn(pid, grp);
        if (people < 1000) continue;
        m_historyFired.insert(ev.id);
        if (humanHolds(c->id)) {
            // A player in this seat is told what happened here, and decides.
            // Another human's seat in multiplayer is never acted for.
            if (c->id == m_playerCountryId && !m_headless && !m_simulating && !m_scriptReplaying) {
                pushPopup(PopupType::HISTORY, T(ev.title), T(ev.text), c->id, ev.id);
            }
            continue;
        }
        applyHistoricalEvent(i, false);
    }
}

void Game::applyHistoricalEvent(int index, bool byPlayer) {
    if (index < 0 || index >= kEventCount) return;
    const HistEvent& ev = kEvents[index];
    const Country* c = m_countries.getCountryByCode(ev.perpetrator);
    if (!c) return;
    printf("[HISTORY] %s: %s (%s)\n", m_mapDate.c_str(), ev.title, byPlayer ? "the player's choice" : "history");
    // As orders, resolved with the rest of this turn's, so the consequences
    // and the Remembrance entries go through the one path every act does.
    for (int pid : provincesOf(c->id))
        for (const char* grp : ev.groups) {
            if (!grp || groupPopIn(pid, grp) < 100) continue;
            for (const HistStep& st : ev.steps) {
                if (!st.kind) continue;
                if (st.kind == POPA_INTERN) {
                    PopProgramme g;
                    g.cid = c->id; g.pid = pid; g.kind = POPA_INTERN; g.group = grp; g.sinceTurn = m_turnNumber;
                    m_popProgrammes.push_back(g);
                    continue;
                }
                PopOrder o;
                o.cid = c->id; o.pid = pid; o.kind = st.kind; o.group = grp;
                o.share = st.share; o.deathRate = st.deathRate; o.eventId = ev.id;
                if (st.kind == POPA_RELOCATE) {
                    // To the far end of the country, as the deportations were.
                    float lo = 0, la = 0, bestKm = -1;
                    if (provinceLonLat(pid, lo, la))
                        for (int d : provincesOf(c->id)) {
                            float lo2 = 0, la2 = 0;
                            if (d == pid || !provinceLonLat(d, lo2, la2)) continue;
                            const float km = odair::greatCircleKm(lo, la, lo2, la2);
                            if (km > bestKm) { bestKm = km; o.dstPid = d; }
                        }
                    if (!o.dstPid) continue;
                }
                m_popOrders.push_back(o);
            }
        }
    addNotification(TextFormat(T("Remembrance: %s"), T(ev.title)), Color{190, 180, 160, 255}, 10.0f);
}

// ── SAVED STATE ──
//
// The shares themselves go with it. They were never saved: a load read them
// back from the map, so every migration a game had seen was undone by saving
// and loading it -- and a relocation would have been too.
nlohmann::json Game::popStateJson() const {
    nlohmann::json j = nlohmann::json::object();
    // Compact, because a late joiner is sent this whole: a table of group
    // names, then per province flat [name index, share, ...] pairs, each share
    // rounded to a thousandth of a percent. Written the obvious way -- a float
    // printed as a double is seventeen digits, with "n" and "p" keys around
    // every one -- it pushed the campaign soak's late-join world over its line.
    nlohmann::json shares = nlohmann::json::object();
    std::vector<std::string> names;
    std::unordered_map<std::string, int> nameIndex;
    for (const auto& [pid, groups] : m_provinceMinorities) {
        nlohmann::json arr = nlohmann::json::array();
        for (const auto& g : groups) {
            auto [it, fresh] = nameIndex.emplace(g.name, (int)names.size());
            if (fresh) names.push_back(g.name);
            arr.push_back(it->second);
            arr.push_back(std::round((double)g.pct * 1000.0) / 1000.0);
        }
        shares[std::to_string(pid)] = arr;
    }
    j["minorityNames"] = names;
    j["minorityShares"] = shares;
    for (const PopProgramme& g : m_popProgrammes)
        j["popProgrammes"].push_back({{"c", g.cid}, {"p", g.pid}, {"k", g.kind}, {"g", g.group},
                                      {"t", g.sinceTurn}, {"e", g.entry}});
    for (const PopOrder& o : m_popOrders) {
        // "countryId", as every pending* order has it: the fog filter keeps a
        // seat's own orders by that name (Game_FogNet.cpp).
        nlohmann::json e = {{"countryId", o.cid}, {"p", o.pid}, {"k", o.kind}, {"g", o.group}, {"d", o.dstPid}};
        if (!o.eventId.empty()) { e["s"] = o.share; e["r"] = o.deathRate; e["ev"] = o.eventId; }
        j["pendingPopOrders"].push_back(e);
    }
    for (const RemembranceEntry& r : m_remembrance)
        j["remembrance"].push_back({{"turn", r.turn}, {"date", r.date}, {"pid", r.pid}, {"kind", r.kind},
                                    {"iso", r.perpetratorIso}, {"who", r.perpetrator}, {"group", r.group},
                                    {"place", r.place}, {"event", r.eventId}, {"dead", r.dead},
                                    {"displaced", r.displaced}});
    if (!m_historyFired.empty()) j["historyFired"] = m_historyFired;
    j["atrocities"] = m_atrocities;
    if (!m_worldStartDate.empty()) j["worldStartDate"] = m_worldStartDate;
    return j;
}

void Game::popStateFromJson(const nlohmann::json& j) {
    // Absent from every save before this: the map's shares stand, as before.
    if (j.contains("minorityShares") && j["minorityShares"].is_object()) {
        m_provinceMinorities.clear();
        for (auto& [key, arr] : j["minorityShares"].items()) {
            if (!arr.is_array()) continue;
            std::vector<MinorityGroup> v;
            const nlohmann::json* names = j.contains("minorityNames") && j["minorityNames"].is_array()
                                              ? &j["minorityNames"] : nullptr;
            if (names) {
                for (size_t i = 0; i + 1 < arr.size(); i += 2) {
                    if (!arr[i].is_number_integer() || !arr[i + 1].is_number()) continue;
                    const long long ni = arr[i].get<long long>();
                    if (ni < 0 || (size_t)ni >= names->size() || !(*names)[(size_t)ni].is_string()) continue;
                    v.push_back({(*names)[(size_t)ni].get<std::string>(), arr[i + 1].get<float>()});
                }
            } else {
                for (auto& e : arr)   // the first form, {"n": name, "p": share}
                    if (e.is_object()) v.push_back({e.value("n", std::string()), e.value("p", 0.0f)});
            }
            if (!v.empty()) m_provinceMinorities[std::atoi(key.c_str())] = std::move(v);
        }
    }
    m_popProgrammes.clear();
    if (j.contains("popProgrammes"))
        for (auto& e : j["popProgrammes"]) {
            PopProgramme g;
            g.cid = e.value("c", 0); g.pid = e.value("p", 0); g.kind = e.value("k", 0);
            g.group = e.value("g", std::string()); g.sinceTurn = e.value("t", 0); g.entry = e.value("e", -1);
            if (popActionLasts(g.kind)) m_popProgrammes.push_back(g);
        }
    m_popOrders.clear();
    if (j.contains("pendingPopOrders"))
        for (auto& e : j["pendingPopOrders"]) {
            PopOrder o;
            o.cid = e.value("countryId", 0); o.pid = e.value("p", 0); o.kind = e.value("k", 0);
            o.group = e.value("g", std::string()); o.dstPid = e.value("d", 0);
            o.share = e.value("s", -1.0f); o.deathRate = e.value("r", -1.0f); o.eventId = e.value("ev", std::string());
            if (o.kind > 0 && o.kind < POPA_COUNT && !popActionLasts(o.kind)) m_popOrders.push_back(o);
        }
    m_remembrance.clear();
    if (j.contains("remembrance"))
        for (auto& e : j["remembrance"]) {
            RemembranceEntry r;
            r.turn = e.value("turn", 0); r.date = e.value("date", std::string()); r.pid = e.value("pid", 0);
            r.kind = e.value("kind", 0); r.perpetratorIso = e.value("iso", std::string());
            r.perpetrator = e.value("who", std::string()); r.group = e.value("group", std::string());
            r.place = e.value("place", std::string()); r.eventId = e.value("event", std::string());
            r.dead = e.value("dead", 0LL); r.displaced = e.value("displaced", 0LL);
            m_remembrance.push_back(r);
        }
    m_historyFired.clear();
    if (j.contains("historyFired") && j["historyFired"].is_array())
        for (auto& e : j["historyFired"]) if (e.is_string()) m_historyFired.insert(e.get<std::string>());
    if (j.contains("atrocities") && j["atrocities"].is_boolean()) m_atrocities = j["atrocities"].get<bool>();
    if (j.contains("worldStartDate") && j["worldStartDate"].is_string())
        m_worldStartDate = j["worldStartDate"].get<std::string>();
}
