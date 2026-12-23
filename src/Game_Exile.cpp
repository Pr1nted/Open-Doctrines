// Governments in exile.
//
// A country that loses its last province used to be over: its entry stayed in
// m_countries so an amphibious landing could revive it, and that was the whole
// of its afterlife. This gives it a small one, on purpose not a second game.
//
// A dead MAP country (rebels still simply dissolve) becomes a government in
// exile. It keeps three things -- its tag, its HOMELAND (the provinces it held
// when the world began) and its PEOPLE (the largest group living there) -- and
// one resource, STANDING. Standing is earned from the occupier's trouble: unrest
// in the homeland, the people's low loyalty to whoever holds them, the occupier
// being at war or broke. It decays, and it is spent on three actions:
//
//   Stir    raise occupation anger in one homeland province (and so its unrest)
//   Appeal  ask a foreign country to back the cause. A backer gains claims on
//           the homeland; homeland ground it takes is handed to the exile.
//   Rise    where a homeland province is near revolt: the country returns there,
//           same tag, name and flag, at war with the occupier.
//
// It also comes back on its own when it could not have stopped it: a revolt in
// its homeland restores IT rather than founding a new breakaway, and homeland
// ground left unclaimed returns to it. When standing runs out, or the people
// have assimilated, it dissolves.
//
// The occupier's answers already exist -- minority policy and pacification --
// which is what makes this something the AI can play against as well as with.
// AI exiles are played by the exile brain (src/ai/ExileBrain.h), a small
// network of its own beside the main model; until one is trained they follow
// a short fixed rule (exileAiChoose), so nothing here needs a retrain.
//
// A WORLD RULE. m_exileWorld is fixed when a world is created and saved with
// it; a world without it -- every save written before this existed, and the
// bench/trainer unless OD_EXILE is set -- behaves exactly as before.

#include "Game.h"
#include "GameInternals.h"
#include "Audio.h"
#include "SaveManager.h"
#include "ai/AISystem.h"
#include "i18n/Text.h"
#include "Sheet.h"
#include <algorithm>
#include <cmath>
#include <random>
#include <unordered_set>

namespace {
constexpr float EXILE_START_STANDING = 30.0f;
constexpr float EXILE_MAX_STANDING   = 100.0f;
constexpr float EXILE_COST_STIR      = 8.0f;
constexpr float EXILE_COST_APPEAL    = 12.0f;
constexpr float EXILE_COST_RISE      = 25.0f;
// A province's revolt chance (the occupier's own number, 0-100) at which the
// exile can call a rising there.
constexpr float EXILE_RISE_CHANCE    = 25.0f;
constexpr float EXILE_STIR_ANGER     = 12.0f;
constexpr float EXILE_STIR_DRIFT     = -4.0f;
constexpr int   EXILE_APPEAL_COOLDOWN = 6;
// Turns before an empty treasury of standing can end it: a fresh exile with an
// occupier at peace earns little, and should get to see whether that changes.
constexpr int   EXILE_GRACE_TURNS    = 8;
// Below this share of the homeland's people, the cause has nobody left to speak for.
constexpr float EXILE_MIN_PEOPLE_SHARE = 0.05f;
}  // namespace

bool Game::exileActive() const {
    // Multiplayer is out of scope for now: the per-seat order plumbing has no
    // slot for an exile's action, and an unannounced rule in a shared world is
    // worse than none.
    return m_exileWorld && !m_netHost && !m_netSession;
}

void Game::exileSnapshotHomes() {
    m_provinceHomeOwner.clear();
    for (const auto& [pid, p] : m_provinces.getAllProvinces())
        if (p.countryId > 0 && p.countryId < REBEL_CID_MIN &&
            p.countryId != UNC_CID && p.countryId != BLC_CID && p.countryId != SPC_CID)
            m_provinceHomeOwner[pid] = p.countryId;
}

std::vector<int> Game::exileHomeland(int cid) const {
    std::vector<int> out;
    for (const auto& [pid, owner] : m_provinceHomeOwner)
        if (owner == cid) out.push_back(pid);
    std::sort(out.begin(), out.end());
    return out;
}

// The people's share of everybody living in the homeland, 0..1.
float Game::exilePeopleShare(const ExileState& e) const {
    double mine = 0, all = 0;
    for (int pid : e.homeland) {
        auto popIt = m_provincePopulations.find(pid);
        const double pop = popIt != m_provincePopulations.end() ? (double)popIt->second : 0.0;
        if (pop <= 0) continue;
        all += pop;
        auto mit = m_provinceMinorities.find(pid);
        if (mit == m_provinceMinorities.end()) continue;
        for (const auto& mg : mit->second)
            if (mg.name == e.people) mine += pop * mg.pct / 100.0;
    }
    return all > 0 ? (float)(mine / all) : 0.0f;
}

// How ready a homeland province is to rise for its government in exile, in the
// same percent as a revolt chance. The occupier's own revolt chance is most of
// it in principle, but in practice it barely leaves zero: ethnic unrest tops
// out at 5 points against a 6-point loyalty floor, so no occupied homeland
// ever reached the 25% a rising needs, and Stir moved nothing a player or the
// exile brain could see. So the people's anger at the occupation counts here
// directly, weighted by how much of that province they are: a province that is
// mostly the exile's own people, with the occupation fresh or freshly stirred,
// is ready; one where they are a tenth of the population never is.
float Game::exileRiseChance(const ExileState& e, int pid) const {
    const float chance = getProvinceRebellionChance(pid);
    auto cd = m_provinceRebellionCooldown.find(pid);
    if (cd != m_provinceRebellionCooldown.end() && cd->second > 0) return 0.0f;
    const Province* p = m_provinces.getProvinceById(pid);
    if (!p || e.people.empty()) return chance;
    float share = 0.0f;
    auto mit = m_provinceMinorities.find(pid);
    if (mit != m_provinceMinorities.end())
        for (const auto& mg : mit->second)
            if (mg.name == e.people) share += mg.pct * 0.01f;
    const float anger = occupationAngerAt(pid, p->countryId) / MINORITY_DRIFT_LIMIT;
    return std::min(100.0f, chance + 40.0f * std::clamp(anger, 0.0f, 1.0f) * std::clamp(share, 0.0f, 1.0f));
}

void Game::beginExile(int cid) {
    if (std::getenv("OD_EXILE_TRACE"))
        fprintf(stderr, "[EXILE-TRACE] beginExile cid=%d active=%d homes=%zu homeland=%zu\n", cid,
                (int)exileActive(), m_provinceHomeOwner.size(), exileHomeland(cid).size());
    if (!exileActive() || cid <= 0 || cid >= REBEL_CID_MIN) return;
    const Country* c = m_countries.getCountry(cid);
    if (!c) return;
    ExileState e;
    e.cid = cid;
    e.sinceTurn = m_turnNumber;
    e.standing = EXILE_START_STANDING;
    e.homeland = exileHomeland(cid);
    if (e.homeland.empty()) return;   // nothing to return to
    // The people: whoever is most numerous across the homeland, by head count.
    std::unordered_map<std::string, double> heads;
    for (int pid : e.homeland) {
        auto popIt = m_provincePopulations.find(pid);
        const double pop = popIt != m_provincePopulations.end() ? (double)popIt->second : 0.0;
        auto mit = m_provinceMinorities.find(pid);
        if (mit == m_provinceMinorities.end()) continue;
        for (const auto& mg : mit->second) heads[mg.name] += pop * mg.pct / 100.0;
    }
    double best = 0;
    for (const auto& [name, n] : heads)
        if (n > best || (n == best && name < e.people)) { best = n; e.people = name; }
    m_exiles[cid] = e;
    if (m_config.aiDebug || m_aiTraining)
        printf("[EXILE] %s goes into exile: %zu homeland provinces, people '%s'\n",
               c->isoA3.c_str(), e.homeland.size(), e.people.c_str());

    if (cid == m_playerCountryId) {
        pushPopup(PopupType::EXILE, T("Government in Exile"),
                  TextFormat(T("%s has lost its last province.\n\nYou can lead its government in exile: "
                               "stir unrest at home, appeal to foreign powers, and rise when the "
                               "moment comes. Or watch the rest of the world as a spectator."),
                             od::i18n::properName(c->name).c_str()),
                  cid);
    } else {
        addNotification(TextFormat(T("%s fights on as a government in exile"),
                                   od::i18n::properName(c->name).c_str()),
                        Color{200, 190, 150, 255}, 6.0f);
    }
}

// Move one province to `toCid`, the way a revolt does: no treaty, no AI note.
void Game::exileTakeProvince(int pid, int toCid) {
    Province* pp = m_provinces.getProvinceById(pid);
    if (!pp || pp->countryId == toCid) return;
    const int from = pp->countryId;
    pp->countryId = toCid;
    if ((size_t)pid < m_provinceCountryLookup.size()) m_provinceCountryLookup[pid] = toCid;
    reindexProvinceOwner(pid, from, toCid);
    reconcileDistricts(from);
    reconcileDistricts(toCid);
    if (!m_aiTraining) {
        auto ppIt = m_provincePixels.find(pid);
        if (ppIt != m_provincePixels.end() &&
            from >= 0 && from < (int)m_countryPixelCount.size() &&
            toCid >= 0 && toCid < (int)m_countryPixelCount.size()) {
            const size_t n = std::min(m_countryPixelCount[(size_t)from], ppIt->second.size());
            m_countryPixelCount[(size_t)from] -= n;
            m_countryPixelCount[(size_t)toCid] += n;
        }
    }
    if (const Country* to = m_countries.getCountry(toCid)) revokeClaim(to->isoA3, pid);
    m_labelsDirty = true;
}

// The exile returns. `pids` become its own; it is at war with every country
// that held any of them, and allied to its backer. The record of the exile
// ends here -- if it falls again, it starts a new one.
// ── RESTORED BY TREATY ──
//
// A peace or trade deal may hand ground to a third country, and that country
// may be a government in exile -- the point of liberating a neighbour. The
// ground has already moved (applyCeasefireTerms does that, with the treaty's
// own bookkeeping); this is what reviveExile does BESIDES moving ground, minus
// the war: a return by treaty is not a rising, and the side that signed it
// away is not its enemy for having done so.
void Game::restoreExileByTreaty(int cid) {
    auto it = m_exiles.find(cid);
    if (it == m_exiles.end()) return;
    Country* c = m_countries.getCountry(cid);
    if (!c) return;
    const ExileState e = it->second;
    if (e.awaitingCredit && m_ai && !e.homeland.empty()) m_ai->exileCredit(cid, 1.0f, true);
    m_eliminatedCids.erase(cid);
    const Country* backer = e.backerCid > 0 ? m_countries.getCountry(e.backerCid) : nullptr;
    if (backer)
        for (int pid : e.homeland) revokeClaim(backer->isoA3, pid);
    for (int pid : e.homeland) {
        const Province* p = m_provinces.getProvinceById(pid);
        if (p && p->countryId != cid) grantClaim(c->isoA3, pid);
    }
    addNotification(TextFormat(T("%s returns from exile by treaty"), od::i18n::properName(c->name).c_str()),
                    Color{230, 210, 140, 255}, 8.0f);
    if (m_config.aiDebug || m_aiTraining) printf("[EXILE] %s restored by treaty\n", c->isoA3.c_str());
    m_exiles.erase(it);
}

int Game::cessionRecipient(const std::string& iso, int fallbackCid) const {
    if (iso.empty()) return fallbackCid;
    const Country* c = m_countries.getCountryByCode(iso);
    if (!c || c->id <= 0 || c->id >= REBEL_CID_MIN) return fallbackCid;
    return c->id;
}

std::vector<int> Game::cessionCandidates(int a, int b) const {
    std::vector<int> out;
    for (const auto& [cid, c] : m_countries.getAll())
        if (cid > 0 && cid < REBEL_CID_MIN && cid != a && cid != b) out.push_back(cid);
    std::sort(out.begin(), out.end(), [&](int x, int y) {
        const bool ex = m_exiles.count(x) > 0, ey = m_exiles.count(y) > 0;
        if (ex != ey) return ex;
        return od::i18n::properName(m_countries.getCountry(x)->name) <
               od::i18n::properName(m_countries.getCountry(y)->name);
    });
    return out;
}

void Game::reviveExile(int cid, const std::vector<int>& pids, bool raiseGarrison) {
    auto it = m_exiles.find(cid);
    if (it == m_exiles.end() || pids.empty()) return;
    Country* c = m_countries.getCountry(cid);
    if (!c) return;
    const ExileState e = it->second;
    // The brain's last turn ended in a return: the outcome it is playing for,
    // worth more the more of the homeland came back with it.
    if (e.awaitingCredit && m_ai && !e.homeland.empty())
        m_ai->exileCredit(cid, 1.0f + 2.0f * (float)pids.size() / (float)e.homeland.size(), true);
    std::vector<int> foes;
    for (int pid : pids) {
        const Province* p = m_provinces.getProvinceById(pid);
        if (!p) continue;
        const int owner = p->countryId;
        if (owner != cid && owner != e.backerCid && owner != UNC_CID && owner != BLC_CID &&
            std::find(foes.begin(), foes.end(), owner) == foes.end())
            foes.push_back(owner);
        exileTakeProvince(pid, cid);
        m_provinceRebellionCooldown[pid] = REBELLION_COOLDOWN_TURNS;
        m_provinceOccupationAnger.erase(pid);
        if (raiseGarrison) {
            auto popIt = m_provincePopulations.find(pid);
            const long long pop = popIt != m_provincePopulations.end() ? popIt->second : 0;
            addTroopsTo(pid, cid, (int)std::clamp(pop / 100, 2000LL, 60000LL));
        }
    }
    m_eliminatedCids.erase(cid);
    // A backer who handed the ground back stops pressing for it.
    const Country* backer = e.backerCid > 0 ? m_countries.getCountry(e.backerCid) : nullptr;
    if (backer)
        for (int pid : e.homeland) revokeClaim(backer->isoA3, pid);
    // The rest of the homeland is now this country's grievance again.
    for (int pid : e.homeland) grantClaim(c->isoA3, pid);
    for (int foe : foes) {
        const Country* f = m_countries.getCountry(foe);
        if (!f) continue;
        m_relations[c->isoA3][f->isoA3].war = true;
        m_relations[f->isoA3][c->isoA3].war = true;
        if (foe == m_playerCountryId)
            pushPopup(PopupType::REBELLION, T("The Exiles Return!"),
                      TextFormat(T("%s has returned to its homeland!\nWar: %s vs %s"),
                                 od::i18n::properName(c->name).c_str(),
                                 od::i18n::properName(f->name).c_str(),
                                 od::i18n::properName(c->name).c_str()),
                      cid);
    }
    if (backer && m_countries.getCountry(e.backerCid) && !m_eliminatedCids.count(e.backerCid)) {
        m_relations[c->isoA3][backer->isoA3].war = false;
        m_relations[backer->isoA3][c->isoA3].war = false;
        m_relations[c->isoA3][backer->isoA3].alliance = true;
        m_relations[backer->isoA3][c->isoA3].alliance = true;
    }
    addNotification(TextFormat(T("%s has returned from exile"), od::i18n::properName(c->name).c_str()),
                    Color{230, 210, 140, 255}, 8.0f);
    if (m_config.aiDebug || m_aiTraining)
        printf("[EXILE] %s returns with %zu provinces\n", c->isoA3.c_str(), pids.size());
    m_exiles.erase(it);
}

// processRebellions asks this before founding a new breakaway: a revolt that is
// mostly in an exile's homeland restores that exile instead. 0 if none.
int Game::exileForUprising(const std::vector<int>& faction) const {
    if (!exileActive() || faction.empty()) return 0;
    for (const auto& [cid, e] : m_exiles) {
        int inHome = 0;
        for (int pid : faction)
            if (std::binary_search(e.homeland.begin(), e.homeland.end(), pid)) ++inHome;
        if (inHome * 2 >= (int)faction.size()) return cid;
    }
    return 0;
}

// The homeland provinces somebody else holds, best place to rise first.
std::vector<int> Game::exileHeldHomeland(const ExileState& e) const {
    std::vector<std::pair<float, int>> ranked;
    for (int pid : e.homeland) {
        const Province* p = m_provinces.getProvinceById(pid);
        if (!p || p->countryId == e.cid || p->countryId <= 0 ||
            p->countryId == UNC_CID || p->countryId == BLC_CID) continue;
        ranked.push_back({exileRiseChance(e, pid), pid});
    }
    std::sort(ranked.begin(), ranked.end(), [](auto& a, auto& b) {
        return a.first != b.first ? a.first > b.first : a.second < b.second;
    });
    std::vector<int> out;
    for (auto& [ch, pid] : ranked) out.push_back(pid);
    return out;
}

bool Game::exileCanBack(const ExileState& e, int backerCid) const {
    if (backerCid <= 0 || backerCid == e.cid || backerCid >= REBEL_CID_MIN ||
        backerCid == UNC_CID || backerCid == BLC_CID || backerCid == SPC_CID) return false;
    if (m_eliminatedCids.count(backerCid) || !m_countries.getCountry(backerCid)) return false;
    for (int pid : e.homeland) {
        const Province* p = m_provinces.getProvinceById(pid);
        if (p && p->countryId == backerCid) return false;   // an occupier cannot liberate itself
    }
    return true;
}

// Whether an AI country would back the cause: an enemy of an occupier will, a
// friend of one will not, and a strong neutral sometimes does.
bool Game::exileAiWouldBack(const ExileState& e, int backerCid) const {
    const Country* b = m_countries.getCountry(backerCid);
    if (!b) return false;
    auto row = m_relations.find(b->isoA3);
    bool enemy = false;
    long long occTroops = 0;
    for (int pid : exileHeldHomeland(e)) {
        const Province* p = m_provinces.getProvinceById(pid);
        const Country* occ = p ? m_countries.getCountry(p->countryId) : nullptr;
        if (!occ) continue;
        occTroops = std::max(occTroops, countryTroops(occ->id));
        if (row == m_relations.end()) continue;
        auto r = row->second.find(occ->isoA3);
        if (r == row->second.end()) continue;
        if (r->second.alliance || r->second.nonAggression || r->second.guarantee) return false;
        if (r->second.war) enemy = true;
    }
    return enemy || countryTroops(backerCid) > occTroops * 3 / 2;
}

void Game::acceptExileAppeal(int exileCid, int backerCid) {
    auto it = m_exiles.find(exileCid);
    if (it == m_exiles.end()) return;
    ExileState& e = it->second;
    const Country* b = m_countries.getCountry(backerCid);
    const Country* x = m_countries.getCountry(exileCid);
    if (!b || !x || !exileCanBack(e, backerCid)) return;
    e.backerCid = backerCid;
    for (int pid : exileHeldHomeland(e)) grantClaim(b->isoA3, pid);
    addNotification(TextFormat(T("%s backs the government in exile of %s"),
                               od::i18n::properName(b->name).c_str(),
                               od::i18n::properName(x->name).c_str()),
                    Color{200, 190, 150, 255}, 7.0f);
}

// The fixed rule the AI exiles play by: rise if a rising is possible, else find
// a backer, else stir the province closest to rising. Deterministic -- it draws
// no random numbers, so it cannot shift the world's stream.
void Game::exileAiChoose(ExileState& e) {
    const std::vector<int> held = exileHeldHomeland(e);
    if (held.empty()) return;
    if (e.standing >= EXILE_COST_RISE && exileRiseChance(e, held.front()) >= EXILE_RISE_CHANCE) {
        e.action = EXILE_RISE; e.actionTarget = held.front(); return;
    }
    const bool backerAlive = e.backerCid > 0 && exileCanBack(e, e.backerCid);
    if (!backerAlive && e.appealCooldown == 0 && e.standing >= EXILE_COST_APPEAL) {
        // The strongest country at war with an occupier, else the strongest of all.
        int best = 0; long long bestTroops = -1; bool bestAtWar = false;
        std::vector<std::string> occIsos;
        for (int pid : held)
            if (const Country* o = m_countries.getCountry(m_provinces.getProvinceById(pid)->countryId))
                if (std::find(occIsos.begin(), occIsos.end(), o->isoA3) == occIsos.end())
                    occIsos.push_back(o->isoA3);
        const auto men = troopsByCountry();   // one walk, not one per country
        for (const auto& [cid, c] : m_countries.getAll()) {
            if (!exileCanBack(e, cid)) continue;
            bool atWar = false;
            auto row = m_relations.find(c.isoA3);
            if (row != m_relations.end())
                for (const auto& oi : occIsos) {
                    auto r = row->second.find(oi);
                    if (r != row->second.end() && r->second.war) atWar = true;
                }
            const auto mt = men.find(cid);
            const long long t = mt != men.end() ? mt->second : 0;
            if ((atWar && !bestAtWar) || (atWar == bestAtWar && (t > bestTroops || (t == bestTroops && cid < best)))) {
                best = cid; bestTroops = t; bestAtWar = atWar;
            }
        }
        if (best > 0) { e.action = EXILE_APPEAL; e.actionTarget = best; return; }
    }
    // Keep a reserve toward the rising: stir only out of what is spare.
    if (e.standing >= EXILE_COST_STIR + 10.0f) { e.action = EXILE_STIR; e.actionTarget = held.front(); }
}

// How well placed the cause is, 0..1: close to a rising, backed, still with
// people to speak for, and a little for standing in hand. The exile brain is
// paid the change in this each turn.
float Game::exilePotential(const ExileState& e) const {
    const std::vector<int> held = exileHeldHomeland(e);
    const float best = held.empty() ? 0.0f : exileRiseChance(e, held.front());
    const bool backed = e.backerCid > 0 && exileCanBack(e, e.backerCid);
    return 0.4f * std::min(1.0f, best / EXILE_RISE_CHANCE) + 0.2f * (backed ? 1.0f : 0.0f) +
           0.2f * std::min(1.0f, exilePeopleShare(e) / 0.5f) + 0.2f * e.standing / EXILE_MAX_STANDING;
}

// The exile's turn as the brain sees it: its own state, and every legal target
// of every action with the game's numbers for it. See ExileBrain.h.
void Game::exileView(const ExileState& e, ExileBrain::View& v) const {
    auto lg = [](double x) { return (float)std::log1p(std::max(0.0, x)); };
    const std::vector<int> held = exileHeldHomeland(e);
    float chanceSum = 0, loyaltySum = 0;
    bool occWar = false, occBroke = false;
    std::vector<int> occs;
    for (int pid : held) {
        const int occ = m_provinces.getProvinceById(pid)->countryId;
        chanceSum += exileRiseChance(e, pid);
        loyaltySum += e.people.empty() ? 50.0f : getMinorityAlignmentIn(pid, occ, e.people);
        if (std::find(occs.begin(), occs.end(), occ) != occs.end()) continue;
        occs.push_back(occ);
        if (const Country* o = m_countries.getCountry(occ)) {
            if (o->treasury < 0) occBroke = true;
            auto row = m_relations.find(o->isoA3);
            if (row != m_relations.end())
                for (const auto& [iso, r] : row->second) if (r.war) { occWar = true; break; }
        }
    }
    const float n = held.empty() ? 1.0f : (float)held.size();
    const bool backed = e.backerCid > 0 && exileCanBack(e, e.backerCid);
    v.state = {
        e.standing / EXILE_MAX_STANDING,
        lg((double)e.homeland.size()) / 5.0f,
        e.homeland.empty() ? 0.0f : (float)held.size() / (float)e.homeland.size(),
        exilePeopleShare(e),
        backed ? 1.0f : 0.0f,
        e.appealCooldown / (float)EXILE_APPEAL_COOLDOWN,
        std::min(1.0f, (m_turnNumber - e.sinceTurn) / 50.0f),
        held.empty() ? 0.0f : exileRiseChance(e, held.front()) / 100.0f,
        chanceSum / n / 100.0f,
        loyaltySum / n / 100.0f,
        std::min(1.0f, occs.size() / 4.0f),
        occWar ? 1.0f : 0.0f,
        occBroke ? 1.0f : 0.0f,
        e.standing >= EXILE_COST_STIR ? 1.0f : 0.0f,
        e.standing >= EXILE_COST_APPEAL ? 1.0f : 0.0f,
        e.standing >= EXILE_COST_RISE ? 1.0f : 0.0f,
    };
    long long maxOccTroops = 1;
    for (int occ : occs) maxOccTroops = std::max(maxOccTroops, countryTroops(occ));

    // Provinces: the same features for stirring and rising; a rising is only
    // offered where it is allowed.
    for (int pid : held) {
        const int occ = m_provinces.getProvinceById(pid)->countryId;
        const float chance = exileRiseChance(e, pid);
        long long troops = 0;
        auto ait = m_provinceArmies.find(pid);
        if (ait != m_provinceArmies.end())
            for (const auto& u : ait->second) if (u.countryId == occ) troops += u.count;
        float share = 0;
        auto mit = m_provinceMinorities.find(pid);
        if (mit != m_provinceMinorities.end())
            for (const auto& mg : mit->second) if (mg.name == e.people) share += mg.pct / 100.0f;
        int sameNear = 0;
        auto nIt = m_provinceNeighbors.find(pid);
        if (nIt != m_provinceNeighbors.end())
            for (int nid : nIt->second) {
                const Province* np = m_provinces.getProvinceById(nid);
                if (np && np->countryId == occ &&
                    std::binary_search(e.homeland.begin(), e.homeland.end(), nid)) ++sameNear;
            }
        auto popIt = m_provincePopulations.find(pid);
        auto cdIt = m_provinceRebellionCooldown.find(pid);
        std::vector<float> c(ExileBrain::CAND, 0.0f);
        c[3] = chance / 100.0f;
        c[4] = chance >= EXILE_RISE_CHANCE ? 1.0f : 0.0f;
        c[5] = occupationAngerAt(pid, occ) / MINORITY_DRIFT_LIMIT;
        c[6] = (e.people.empty() ? 50.0f : getMinorityAlignmentIn(pid, occ, e.people)) / 100.0f;
        c[7] = share;
        c[8] = lg(popIt != m_provincePopulations.end() ? (double)popIt->second : 0.0) / 16.0f;
        c[9] = lg((double)troops) / 12.0f;
        c[10] = std::min(1.0f, sameNear / 6.0f);
        c[11] = cdIt != m_provinceRebellionCooldown.end() && cdIt->second > 0 ? 1.0f : 0.0f;
        std::vector<float> stir = c; stir[0] = 1.0f;
        v.cands[EXILE_STIR].push_back(stir);
        v.ids[EXILE_STIR].push_back(pid);
        if (chance >= EXILE_RISE_CHANCE) {
            std::vector<float> rise = c; rise[2] = 1.0f;
            v.cands[EXILE_RISE].push_back(rise);
            v.ids[EXILE_RISE].push_back(pid);
        }
    }

    // Countries that could back the cause, in id order.
    if (e.appealCooldown == 0 && !backed) {
        std::vector<std::string> occIsos;
        for (int occ : occs) if (const Country* o = m_countries.getCountry(occ)) occIsos.push_back(o->isoA3);
        std::unordered_set<int> borders;
        for (int pid : e.homeland) {
            auto nIt = m_provinceNeighbors.find(pid);
            if (nIt == m_provinceNeighbors.end()) continue;
            for (int nid : nIt->second)
                if (const Province* np = m_provinces.getProvinceById(nid)) borders.insert(np->countryId);
        }
        std::vector<int> ids;
        for (const auto& [cid, c] : m_countries.getAll()) if (exileCanBack(e, cid)) ids.push_back(cid);
        std::sort(ids.begin(), ids.end());
        const auto men = troopsByCountry();   // one walk, not one per candidate
        for (int cid : ids) {
            const Country* b = m_countries.getCountry(cid);
            bool war = false, treaty = false;
            auto row = m_relations.find(b->isoA3);
            if (row != m_relations.end())
                for (const auto& oi : occIsos) {
                    auto r = row->second.find(oi);
                    if (r == row->second.end()) continue;
                    war |= r->second.war;
                    treaty |= r->second.alliance || r->second.nonAggression || r->second.guarantee;
                }
            const auto mt = men.find(cid);
            const long long troops = mt != men.end() ? mt->second : 0;
            std::vector<float> c(ExileBrain::CAND, 0.0f);
            c[1] = 1.0f;
            c[3] = war ? 1.0f : 0.0f;
            c[4] = treaty ? 1.0f : 0.0f;
            c[5] = exileAiWouldBack(e, cid) ? 1.0f : 0.0f;
            c[6] = std::clamp((float)std::log((double)(troops + 1) / (double)maxOccTroops) / 3.0f, -1.0f, 1.0f);
            c[7] = cid == m_playerCountryId ? 1.0f : 0.0f;
            c[8] = lg((double)troops) / 14.0f;
            c[9] = borders.count(cid) ? 1.0f : 0.0f;
            v.cands[EXILE_APPEAL].push_back(c);
            v.ids[EXILE_APPEAL].push_back(cid);
        }
    }
    v.legal[EXILE_NONE] = 1;
    v.legal[EXILE_STIR] = e.standing >= EXILE_COST_STIR && !v.cands[EXILE_STIR].empty();
    v.legal[EXILE_APPEAL] = e.standing >= EXILE_COST_APPEAL && !v.cands[EXILE_APPEAL].empty();
    v.legal[EXILE_RISE] = e.standing >= EXILE_COST_RISE && !v.cands[EXILE_RISE].empty();
}

// Training only: see Game_AITrain's step 2c. Each chosen country is handed whole
// to its largest neighbour with the shock a real conquest leaves, and falls into
// exile at this turn's count with its homeland occupied.
void Game::exileSeedConquests(int want, uint32_t seed) {
    std::vector<int> victims;
    for (auto& [cid, provs] : m_countryProvinces)
        if (cid > 0 && cid < REBEL_CID_MIN && cid != UNC_CID && cid != BLC_CID && provs.size() >= 3)
            victims.push_back(cid);
    std::sort(victims.begin(), victims.end());
    std::mt19937 vr(seed ^ 0xE7111Eu);
    std::shuffle(victims.begin(), victims.end(), vr);
    std::unordered_set<int> touched;
    int seeded = 0;
    for (int victim : victims) {
        if (seeded >= want) break;
        if (touched.count(victim)) continue;
        const std::vector<int> land = provincesOf(victim);
        std::unordered_set<int> nb;
        for (int pid : land) {
            auto nIt = m_provinceNeighbors.find(pid);
            if (nIt == m_provinceNeighbors.end()) continue;
            for (int nid : nIt->second) {
                const Province* np = m_provinces.getProvinceById(nid);
                if (np && np->countryId != victim && np->countryId > 0 && np->countryId < REBEL_CID_MIN &&
                    np->countryId != UNC_CID && np->countryId != BLC_CID && !touched.count(np->countryId))
                    nb.insert(np->countryId);
            }
        }
        int occ = 0; size_t occSize = 0;
        for (int n : nb) {
            const size_t sz = provincesOf(n).size();
            if (sz > occSize || (sz == occSize && n < occ)) { occ = n; occSize = sz; }
        }
        if (occ <= 0) continue;
        for (int pid : land) {
            transferProvinceOwnership(pid, victim, occ);
            m_provinceOccupationAnger[pid] = OCCUPATION_SHOCK;
            m_conqueredProvincePrevOwner[pid] = victim;
            auto ait = m_provinceArmies.find(pid);
            if (ait != m_provinceArmies.end())
                ait->second.erase(std::remove_if(ait->second.begin(), ait->second.end(),
                    [victim](const ArmyUnit& u) { return u.countryId == victim; }), ait->second.end());
        }
        touched.insert(victim);
        touched.insert(occ);
        ++seeded;
    }
    printf("[TRAIN]   exile seed: %d countr(ies) occupied whole (%zu candidates)\n", seeded, victims.size());
}

void Game::processExiles() {
    if (!exileActive()) return;
    if (m_provinceHomeOwner.empty()) exileSnapshotHomes();
    if (std::getenv("OD_EXILE_TRACE"))
        fprintf(stderr, "[EXILE-TRACE] turn %d: %zu provinces with neighbours, %zu homes, seed pending %d\n",
                m_turnNumber, m_provinceNeighbors.size(), m_provinceHomeOwner.size(), m_exileSeedPending);
    // Wait for adjacency: without it nobody has a neighbour to be occupied by.
    if (m_exileSeedPending > 0 && m_provinceNeighbors.size() * 2 > m_provinceHomeOwner.size()) {
        exileSeedConquests(m_exileSeedPending, m_exileSeedRng);
        m_exileSeedPending = 0;
    }
    std::vector<int> cids;
    for (const auto& [cid, e] : m_exiles) cids.push_back(cid);
    for (int cid : cids) {
        auto it = m_exiles.find(cid);
        if (it == m_exiles.end()) continue;
        ExileState& e = it->second;
        const Country* c = m_countries.getCountry(cid);
        // Somebody else brought it back (an amphibious landing): the exile is over.
        bool holds = false;
        for (const auto& [pid, p] : m_provinces.getAllProvinces())
            if (p.countryId == cid) { holds = true; break; }
        if (!c || holds) { m_exiles.erase(it); continue; }

        // ── Standing earned from the occupiers' trouble ──
        const std::vector<int> held = exileHeldHomeland(e);
        std::unordered_map<int, int> byOccupier;
        float chanceSum = 0;
        for (int pid : held) {
            byOccupier[m_provinces.getProvinceById(pid)->countryId]++;
            chanceSum += exileRiseChance(e, pid);
        }
        // The people still there are the cause's standing income: a diaspora
        // and a population that remembers. Without it an exile under a quiet
        // occupier earned nothing and could never act.
        float gain = 0.6f * std::min(1.0f, exilePeopleShare(e) / 0.5f);
        if (!held.empty()) {
            gain += std::min(1.0f, chanceSum / held.size() / 40.0f) * 1.5f;
            for (const auto& [occ, n] : byOccupier) {
                const float share = (float)n / held.size();
                const float loyalty = getMinorityAlignment(occ, e.people);
                gain += std::clamp((50.0f - loyalty) / 50.0f, 0.0f, 1.0f) * 1.2f * share;
                const Country* o = m_countries.getCountry(occ);
                if (!o) continue;
                if (o->treasury < 0) gain += 0.5f * share;
                auto row = m_relations.find(o->isoA3);
                if (row != m_relations.end())
                    for (const auto& [iso, r] : row->second)
                        if (r.war) { gain += 0.4f * share; break; }
            }
        }
        if (e.backerCid > 0 && exileCanBack(e, e.backerCid)) gain += 0.3f;
        else e.backerCid = 0;
        if (std::getenv("OD_EXILE_TRACE") && (m_turnNumber - e.sinceTurn) % 10 == 0)
            fprintf(stderr, "[EXILE-TRACE] %s t+%d standing %.1f gain %.2f share %.2f held %zu best %.1f mean %.1f\n",
                    c->isoA3.c_str(), m_turnNumber - e.sinceTurn, e.standing, gain, exilePeopleShare(e),
                    held.size(), held.empty() ? 0.0f : exileRiseChance(e, held.front()),
                    held.empty() ? 0.0f : chanceSum / held.size());
        e.standing = std::clamp(e.standing + gain - 0.2f - 0.015f * e.standing, 0.0f, EXILE_MAX_STANDING);
        if (e.appealCooldown > 0) --e.appealCooldown;

        // ── Ground that came back without asking ──
        // Unclaimed homeland, and homeland the backer has taken, return to it.
        std::vector<int> restored;
        for (int pid : e.homeland) {
            const Province* p = m_provinces.getProvinceById(pid);
            if (!p) continue;
            if (p->countryId == UNC_CID || (e.backerCid > 0 && p->countryId == e.backerCid))
                restored.push_back(pid);
        }
        if (!restored.empty()) {
            if (e.backerCid > 0 && e.backerCid == m_playerCountryId)
                addNotification(TextFormat(T("As pledged, you hand liberated ground back to %s"),
                                           od::i18n::properName(c->name).c_str()),
                                Color{200, 190, 150, 255}, 8.0f);
            reviveExile(cid, restored, false);
            continue;
        }

        // ── The turn's action ──
        // Last turn's choice is paid for by what it changed: potential-based
        // shaping, so the shaping cannot change which policy is best.
        const float potential = exilePotential(e);
        if (e.awaitingCredit && m_ai) m_ai->exileCredit(cid, potential - e.lastPotential, false);
        e.awaitingCredit = false;
        if (cid != m_playerCountryId) {
            e.action = EXILE_NONE;
            e.actionTarget = 0;
            ExileBrain::View view;
            exileView(e, view);
            int a = 0, t = 0;
            if (m_ai && m_ai->exileDecide(cid, view, a, t)) {
                e.action = a; e.actionTarget = t;
                e.awaitingCredit = true;
                e.lastPotential = potential;
            } else {
                exileAiChoose(e);   // no trained brain: the fixed rule
            }
        }
        const int action = e.action, target = e.actionTarget;
        e.action = EXILE_NONE; e.actionTarget = 0;
        if (action == EXILE_STIR && e.standing >= EXILE_COST_STIR &&
            std::find(held.begin(), held.end(), target) != held.end()) {
            e.standing -= EXILE_COST_STIR;
            const int occ = m_provinces.getProvinceById(target)->countryId;
            float& anger = m_provinceOccupationAnger[target];
            anger = std::min(MINORITY_DRIFT_LIMIT, anger + EXILE_STIR_ANGER);
            if (!e.people.empty()) addMinorityDrift(occ, e.people, EXILE_STIR_DRIFT);
            if (occ == m_playerCountryId)
                addNotification(TextFormat(T("Agents of the %s government in exile stir unrest"),
                                           od::i18n::properName(c->name).c_str()),
                                Color{235, 160, 100, 255}, 6.0f);
        } else if (action == EXILE_APPEAL && e.standing >= EXILE_COST_APPEAL &&
                   e.appealCooldown == 0 && exileCanBack(e, target)) {
            e.standing -= EXILE_COST_APPEAL;
            e.appealCooldown = EXILE_APPEAL_COOLDOWN;
            const Country* b = m_countries.getCountry(target);
            if (target == m_playerCountryId) {
                pushPopup(PopupType::DIPLOMATIC_REQUEST, T("An Appeal from Exile"),
                          TextFormat(T("The government in exile of %s asks you to back its return.\n\n"
                                       "If you agree, you gain claims on its homeland, and any of that "
                                       "ground you take is handed back to it."),
                                     od::i18n::properName(c->name).c_str()),
                          cid, "exile_appeal", c->isoA3, b->isoA3);
            } else if (exileAiWouldBack(e, target)) {
                acceptExileAppeal(cid, target);
            } else if (cid == m_playerCountryId) {
                addNotification(TextFormat(T("%s declines to back your cause"),
                                           od::i18n::properName(b->name).c_str()),
                                Color{235, 130, 90, 255}, 7.0f);
            }
        } else if (action == EXILE_RISE && e.standing >= EXILE_COST_RISE &&
                   std::find(held.begin(), held.end(), target) != held.end() &&
                   exileRiseChance(e, target) >= EXILE_RISE_CHANCE) {
            e.standing -= EXILE_COST_RISE;
            const int occ = m_provinces.getProvinceById(target)->countryId;
            // The rising spreads to neighbouring homeland under the same
            // occupier that is close to the edge itself -- at most three more.
            std::vector<int> rising{target};
            auto nIt = m_provinceNeighbors.find(target);
            if (nIt != m_provinceNeighbors.end())
                for (int nid : nIt->second) {
                    if (rising.size() >= 4) break;
                    const Province* np = m_provinces.getProvinceById(nid);
                    if (np && np->countryId == occ &&
                        std::binary_search(e.homeland.begin(), e.homeland.end(), nid) &&
                        exileRiseChance(e, nid) >= EXILE_RISE_CHANCE * 0.6f)
                        rising.push_back(nid);
                }
            if (m_ai) m_ai->noteRevolt(occ);
            // The occupier's men there fall back to ground it still holds, or are lost.
            for (int pid : rising) {
                auto ait = m_provinceArmies.find(pid);
                if (ait == m_provinceArmies.end()) continue;
                std::vector<ArmyUnit> leaving;
                auto& units = ait->second;
                for (auto u = units.begin(); u != units.end();) {
                    if (u->countryId == occ) { leaving.push_back(*u); u = units.erase(u); }
                    else ++u;
                }
                if (units.empty()) m_provinceArmies.erase(ait);
                int dest = -1;
                auto nb = m_provinceNeighbors.find(pid);
                if (nb != m_provinceNeighbors.end())
                    for (int nid : nb->second)
                        if (std::find(rising.begin(), rising.end(), nid) == rising.end() &&
                            nid >= 0 && nid < (int)m_provinceCountryLookup.size() &&
                            m_provinceCountryLookup[nid] == occ) { dest = nid; break; }
                if (dest >= 0)
                    for (const auto& u : leaving) addTroopsTo(dest, occ, u.count / 2, u.type);
            }
            reviveExile(cid, rising, true);
            continue;
        }

        // ── The end of the cause ──
        const bool spent = e.standing <= 0.0f && m_turnNumber - e.sinceTurn >= EXILE_GRACE_TURNS;
        const bool assimilated = e.people.empty() || exilePeopleShare(e) < EXILE_MIN_PEOPLE_SHARE;
        if (spent || assimilated || held.empty()) {
            if (e.awaitingCredit && m_ai) m_ai->exileCredit(cid, -1.0f, true);
            if (m_config.aiDebug || m_aiTraining)
                printf("[EXILE] %s dissolves (%s)\n", c->isoA3.c_str(),
                       spent ? "no standing" : assimilated ? "people assimilated" : "no homeland");
            if (cid == m_playerCountryId) {
                pushPopup(PopupType::REBELLION, T("The Exile Is Over"),
                          TextFormat(T("The government in exile of %s has dissolved. You now watch as a spectator."),
                                     od::i18n::properName(c->name).c_str()),
                          cid);
                exileBecomeSpectator();
            } else {
                addNotification(TextFormat(T("The government in exile of %s has dissolved"),
                                           od::i18n::properName(c->name).c_str()),
                                Color{170, 170, 180, 255}, 6.0f);
            }
            m_exiles.erase(cid);
        }
    }
}

// ── Save / load ──────────────────────────────────────────────────────────

void Game::writeExileState(nlohmann::json& j) const {
    // Unconditional, so "this world has no exiles" is a recorded fact. A save
    // without the key predates the rule and loads with it off.
    j["exileWorld"] = m_exileWorld;
    if (!m_exileWorld) return;
    nlohmann::json home = nlohmann::json::object();
    for (const auto& [pid, cid] : m_provinceHomeOwner) home[std::to_string(pid)] = cid;
    j["exileHomes"] = home;
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& [cid, e] : m_exiles)
        arr.push_back({{"cid", e.cid}, {"since", e.sinceTurn}, {"standing", e.standing},
                       {"homeland", e.homeland}, {"people", e.people},
                       {"backer", e.backerCid}, {"action", e.action},
                       {"target", e.actionTarget}, {"appealCooldown", e.appealCooldown}});
    j["exiles"] = arr;
}

void Game::readExileState(const nlohmann::json& j) {
    if (j.contains("exileWorld") && j["exileWorld"].is_boolean())
        m_exileWorld = j["exileWorld"].get<bool>();
    if (j.contains("exileHomes") && j["exileHomes"].is_object()) {
        m_provinceHomeOwner.clear();
        for (auto& [k, v] : j["exileHomes"].items())
            if (v.is_number_integer()) m_provinceHomeOwner[std::atoi(k.c_str())] = v.get<int>();
    }
    if (j.contains("exiles") && j["exiles"].is_array()) {
        m_exiles.clear();
        for (const auto& o : j["exiles"]) {
            ExileState e;
            e.cid = o.value("cid", 0);
            if (e.cid <= 0) continue;
            e.sinceTurn = o.value("since", 0);
            e.standing = o.value("standing", 0.0f);
            if (o.contains("homeland") && o["homeland"].is_array())
                e.homeland = o["homeland"].get<std::vector<int>>();
            std::sort(e.homeland.begin(), e.homeland.end());
            e.people = o.value("people", std::string());
            e.backerCid = o.value("backer", 0);
            e.action = o.value("action", 0);
            e.actionTarget = o.value("target", 0);
            e.appealCooldown = o.value("appealCooldown", 0);
            m_exiles[e.cid] = e;
        }
    }
}

// ── The player's exile panel ─────────────────────────────────────────────
//
// A strip at the top of the map while the player leads an exile. The actions
// it queues resolve with the turn, like every other order.

Rectangle Game::exilePanelRect() const {
    const float w = std::min(560.0f, m_screenW - 24.0f), h = 154;
    return {(m_screenW - w) / 2.0f, 64.0f, w, h};
}

namespace {
struct ExileButtons { Rectangle stir, appeal, rise; };
ExileButtons exileButtons(Rectangle r) {
    // Appeal carries a country's name, Rise only a number: widths to match.
    const float free = r.width - 40, by = r.y + r.height - 44;
    const float ws = free * 0.31f, wa = free * 0.45f, wr = free - ws - wa;
    return {{r.x + 10, by, ws, 34}, {r.x + 20 + ws, by, wa, 34}, {r.x + 30 + ws + wa, by, wr, 34}};
}
}  // namespace

// The country an appeal from the panel would go to: the owner of the selected
// province if it can back the cause, else the one the AI rule would pick.
int Game::exilePanelAppealTarget(const ExileState& e) const {
    const int sel = m_renderer ? m_renderer->getSelectedProvinceId() : 0;
    if (const Province* p = sel > 0 ? m_provinces.getProvinceById(sel) : nullptr)
        if (exileCanBack(e, p->countryId)) return p->countryId;
    ExileState probe = e;
    probe.standing = EXILE_MAX_STANDING;
    probe.backerCid = 0;
    probe.appealCooldown = 0;
    probe.action = EXILE_NONE;
    const_cast<Game*>(this)->exileAiChoose(probe);
    return probe.action == EXILE_APPEAL ? probe.actionTarget : 0;
}

void Game::drawExilePanel() {
    if (!exileActive()) return;
    auto it = m_exiles.find(m_playerCountryId);
    if (it == m_exiles.end()) return;
    const ExileState& e = it->second;
    const Country* c = m_countries.getCountry(e.cid);
    if (!c) return;
    const Rectangle r = exilePanelRect();
    // Two looks, as the rest of the HUD: New Age's ledger (solid, square,
    // hairline edges, the sheet's ink) and Classic's translucent gilt box.
    const bool sheet = sheetsOn();
    if (sheet) {
        DrawRectangleRec(r, odSheet::kGround);
        DrawRectangleLinesEx(r, 1.0f, odSheet::kEdge);
    } else {
        DrawRectangleRec(r, Color{22, 22, 30, 235});
        DrawRectangleLinesEx(r, 1.0f, Color{150, 135, 95, 255});
    }
    const Color titleInk = sheet ? odSheet::kInk : Color{235, 220, 175, 255};
    const Color ink = sheet ? odSheet::kInk : RAYWHITE;
    const Color dim = sheet ? odSheet::kDim : Color{200, 200, 210, 255};
    const int x = (int)r.x + 14;
    const float textW = r.width - 28;
    int y = (int)r.y + 10;
    odSheet::fitted(TextFormat(T("%s — government in exile"), od::i18n::properName(c->name).c_str()),
                    (float)x, (float)y, textW, 20, titleInk);
    if (sheet) DrawRectangleRec({r.x + 14, (float)y + 25, textW, 1}, odSheet::kRule);
    y += 30;
    const std::string standing = TextFormat(T("Standing: %d"), (int)std::lround(e.standing));
    DrawText(standing.c_str(), x, y, 16, ink);
    const std::vector<int> held = exileHeldHomeland(e);
    const int homeX = x + std::max(150, MeasureText(standing.c_str(), 16) + 24);
    odSheet::fitted(TextFormat(T("Homeland: %d of %d provinces occupied"), (int)held.size(), (int)e.homeland.size()),
                    (float)homeX, (float)y, r.x + r.width - 14 - homeX, 16, dim);
    y += 22;
    std::string line;
    if (e.backerCid > 0) {
        if (const Country* b = m_countries.getCountry(e.backerCid))
            line = TextFormat(T("Backed by %s"), od::i18n::properName(b->name).c_str());
    } else {
        line = T("No foreign backer");
    }
    if (!held.empty())
        line += std::string("   ") + TextFormat(T("Best chance to rise: %d%%"),
                                                (int)std::lround(exileRiseChance(e, held.front())));
    odSheet::fitted(line, (float)x, (float)y, textW, 14, sheet ? odSheet::kDim : Color{185, 185, 195, 255});

    const int sel = m_renderer ? m_renderer->getSelectedProvinceId() : 0;
    const bool selHeld = std::find(held.begin(), held.end(), sel) != held.end();
    const int stirAt = selHeld ? sel : (held.empty() ? 0 : held.front());
    const int appealTo = exilePanelAppealTarget(e);
    const ExileButtons b = exileButtons(r);
    auto button = [&](Rectangle br, const std::string& label, bool enabled, bool queued) {
        // Drawn only: updateExilePanel takes the click, in both looks.
        if (sheet) { sheetButton(br, label.c_str(), enabled, queued, 14); return; }
        const bool hover = enabled && CheckCollisionPointRec(getMouse(), br);
        DrawRectangleRec(br, queued ? Color{90, 80, 40, 255}
                             : !enabled ? Color{40, 40, 46, 255}
                             : hover ? Color{70, 66, 50, 255} : Color{50, 48, 40, 255});
        DrawRectangleLinesEx(br, 1.0f, queued ? Color{230, 200, 110, 255} : Color{110, 100, 80, 255});
        int fs = 14;   // shrinks to fit a long translation
        const std::string t = odText::fitToWidth(label, (int)br.width - 12, fs, 10);
        const int tw = MeasureText(t.c_str(), fs);
        DrawText(t.c_str(), (int)(br.x + (br.width - tw) / 2), (int)(br.y + (br.height - fs) / 2), fs,
                 enabled ? RAYWHITE : Color{120, 120, 125, 255});
    };
    const Province* sp = stirAt > 0 ? m_provinces.getProvinceById(stirAt) : nullptr;
    const bool named = sp && !sp->name.empty();   // generated maps can leave a province unnamed
    button(b.stir, named ? TextFormat(T("Stir %s (%d)"), sp->name.c_str(), (int)EXILE_COST_STIR)
                      : TextFormat(T("Stir unrest (%d)"), (int)EXILE_COST_STIR),
           sp && e.standing >= EXILE_COST_STIR, e.action == EXILE_STIR);
    const Country* ap = appealTo > 0 ? m_countries.getCountry(appealTo) : nullptr;
    button(b.appeal, ap ? TextFormat(T("Appeal to %s (%d)"), od::i18n::properName(ap->name).c_str(),
                                     (int)EXILE_COST_APPEAL)
                        : TextFormat(T("Appeal (%d)"), (int)EXILE_COST_APPEAL),
           ap && e.standing >= EXILE_COST_APPEAL && e.appealCooldown == 0 && e.backerCid == 0,
           e.action == EXILE_APPEAL);
    const int riseAt = selHeld ? sel : (held.empty() ? 0 : held.front());
    const bool canRise = riseAt > 0 && e.standing >= EXILE_COST_RISE &&
                         exileRiseChance(e, riseAt) >= EXILE_RISE_CHANCE;
    button(b.rise, TextFormat(T("Rise (%d)"), (int)EXILE_COST_RISE), canRise, e.action == EXILE_RISE);
}

bool Game::updateExilePanel() {
    if (!exileActive() || sheetOpen()) return false;
    auto it = m_exiles.find(m_playerCountryId);
    if (it == m_exiles.end()) return false;
    const Rectangle r = exilePanelRect();
    if (!CheckCollisionPointRec(getMouse(), r)) return false;
    // The panel swallows every click on it, so the map underneath is not selected.
    if (!IsMouseButtonReleased(MOUSE_BUTTON_LEFT)) return IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
    ExileState& e = it->second;
    const std::vector<int> held = exileHeldHomeland(e);
    const int sel = m_renderer ? m_renderer->getSelectedProvinceId() : 0;
    const bool selHeld = std::find(held.begin(), held.end(), sel) != held.end();
    const int at = selHeld ? sel : (held.empty() ? 0 : held.front());
    const ExileButtons b = exileButtons(r);
    auto toggle = [&](int action, int target) {
        if (e.action == action) { e.action = EXILE_NONE; e.actionTarget = 0; }
        else { e.action = action; e.actionTarget = target; }
        Audio::get().playSfx("click_light");
    };
    const Vector2 m = getMouse();
    if (CheckCollisionPointRec(m, b.stir) && at > 0 && e.standing >= EXILE_COST_STIR)
        toggle(EXILE_STIR, at);
    else if (CheckCollisionPointRec(m, b.appeal) && e.standing >= EXILE_COST_APPEAL &&
             e.appealCooldown == 0 && e.backerCid == 0) {
        const int to = exilePanelAppealTarget(e);
        if (to > 0) toggle(EXILE_APPEAL, to);
    } else if (CheckCollisionPointRec(m, b.rise) && at > 0 && e.standing >= EXILE_COST_RISE &&
               exileRiseChance(e, at) >= EXILE_RISE_CHANCE)
        toggle(EXILE_RISE, at);
    return true;
}

// The player stops leading the exile; it plays on under the AI's rule.
void Game::exileBecomeSpectator() {
    m_playerCountryId = SPC_CID;
    achWorldStarted(false);
    for (auto& n : m_researchNodes) n.researched = false;
    if (!m_currentSavePath.empty()) SaveManager::updatePlayerCountry(m_currentSavePath, SPC_CID);
}
